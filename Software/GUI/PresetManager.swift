import SwiftUI
import AppKit
import UniformTypeIdentifiers
import CryptoKit
import AVFoundation

// One resolver per batch. Keep Both uses the free slot of the current bank.
enum PresetConflict {
    static func onMain(_ ask: @escaping VirtualSD.ResolveSlot) -> VirtualSD.ResolveSlot {
        { existing, incoming, free in
            if Thread.isMainThread { return ask(existing, incoming, free) }
            return DispatchQueue.main.sync { ask(existing, incoming, free) }
        }
    }

    static func batch(_ ask: @escaping (URL, URL, Int?, inout Bool) -> VirtualSD.SlotChoice) -> VirtualSD.ResolveSlot {
        var saved: VirtualSD.SlotChoice?
        return { existing, incoming, free in
            if let saved, saved != .keepBoth || free != nil { return saved }
            var apply = false
            let choice = ask(existing, incoming, free, &apply)
            if apply && choice != .cancel { saved = choice }
            return choice
        }
    }
}

struct ManagedPreset {
    let url: URL
    let bytes: Data
    let type: String
    let name: String
    let bank: String
    let slot: Int?
    let wav: String?
    var record: LxrComponentPreset
    init(_ url: URL, bank: String) throws {
        self.url = url
        bytes = try SoundBank.safeData(url, limit: Int(LXR_COMPONENT_WIRE_SIZE))
        var p = LxrComponentPreset()
        guard lxr_component_decode(&p, Array(bytes), UInt32(bytes.count)) != 0 else { throw SoundBank.Issue.invalid }
        type = ComponentLibrary.identifier(p)
        guard lxr_component_folder(type) != nil else { throw SoundBank.Issue.invalid }
        name = ComponentLibrary.title(p)
        self.bank = bank
        slot = SDName.slot(url.lastPathComponent, LXR_SD_PRESET)
        if type == "lxr.instrument.av-sample" {
            let count = Int(p.count)
            let length = Int(ASP_ROOT_LENGTH)
            guard count >= length else { throw SoundBank.Issue.invalid }
            let filename = withUnsafeBytes(of: p.values) { String(decoding: $0[(count-length)..<count].prefix(while: { $0 != 0 }), as: UTF8.self) }
            wav = filename.isEmpty ? nil : filename
        } else { wav = nil }
        record = p
    }
    func verify() throws {
        guard url.resolvingSymlinksInPath().path == url.path,
              try SoundBank.safeData(url, limit: Int(LXR_COMPONENT_WIRE_SIZE)) == bytes else { throw SoundBank.Issue.changed }
    }
}

// Audition a single hit through an independent instance of the editor DSP.
struct PresetHit {
    let rate: Double
    var left: [Float]
    var right: [Float]

    static func render(_ item: ManagedPreset, wav: Data?) throws -> PresetHit {
        guard SoundBank.ids.contains(item.type), let engine = SoundBank.engineIndices.first(where: { index in
            guard let id = rack_instrument(UInt32(index))?.pointee.id else { return false }; return String(cString: id) == item.type
        }),
              let instance = lxr_mac_instance_create() else { throw StockKit.Failure("Sound preview is unavailable.") }
        let previous = lxr_mac_instance_bind(instance)
        defer { _ = lxr_mac_instance_bind(previous); lxr_mac_instance_destroy(instance) }
        var preset = item.record
        let defaults = (0..<lxr_mac_kit_count()).map { UInt8(clamping: lxr_mac_default($0)) }
        var empty = defaults
        _ = FxKit_initEmpty(&empty)
        var voice: UInt32?
        var kit = empty
        for base in [empty, defaults] {
            for i: UInt32 in 0..<6 {
                var candidate = base
                if lxr_mac_rack_engine(candidate, i) != Int32(engine) {
                    guard rack_can_assign(candidate, i, UInt32(engine)) != 0 else { continue }
                    lxr_mac_assign(&candidate, i, UInt32(engine))
                }
                guard lxr_component_apply(&candidate, LXR_COMPONENT_SOUND, i, &preset) != 0,
                      rack_kit_allowed(candidate, UInt32(candidate.count)) != 0 else { continue }
                kit = candidate; voice = i; break
            }
            if voice != nil { break }
        }
        guard let voice else { throw StockKit.Failure("This engine is unavailable in the current profile.") }
        lxr_mac_load(kit)
        if let name = item.wav {
            guard let wav else { throw StockKit.Failure("Missing sample: " + name) }
            let file = wav as NSData
            let result = withExtendedLifetime(file) {
                av_sample_load(kit, name, { context, offset, output, count in
                    guard let context, let output else { return 0 }
                    let data = Unmanaged<NSData>.fromOpaque(context).takeUnretainedValue()
                    guard Int(offset) <= data.length, count <= data.length - Int(offset) else { return 0 }
                    data.getBytes(output, range: NSRange(location: Int(offset), length: count))
                    return count
                }, Unmanaged.passUnretained(file).toOpaque())
            }
            guard result == ASP_OK else { throw StockKit.Failure("Cannot preview sample: " + name) }
        }
        let rate = lxr_mac_sample_rate(), frames = Int(rate * 2)
        var left = [Float](repeating: 0, count: frames), right = left
        lxr_mac_trigger(Int32(voice), 0, 110)
        try left.withUnsafeMutableBufferPointer { l in try right.withUnsafeMutableBufferPointer { r in
            for offset in stride(from: 0, to: frames, by: 256) {
                try Task.checkCancellation()
                lxr_mac_render(l.baseAddress! + offset, r.baseAddress! + offset, UInt32(min(256, frames-offset)))
            }
        } }
        return PresetHit(rate: rate, left: left, right: right)
    }
}

struct ShelfNode: Identifiable {
    let id: URL
    var title: String
    var type: String?
    var bank: String?
    var item: ManagedPreset?
    var children: [ShelfNode] = []
    var location = false
    var libraryLink = false
    var isPresetRoot = false
    var leaves: [ManagedPreset] { item.map { [$0] } ?? children.flatMap(\.leaves) }
    func matches(_ text: String) -> Bool {
        text.isEmpty || title.localizedCaseInsensitiveContains(text) || children.contains { $0.matches(text) }
    }
}

struct Shelf {
    var root: URL?
    var archive: URL?
    var volume: ManagerVolume?
    var nodes: [ShelfNode] = []
    // Display the physical container only in External. Operations keep using
    // the original type nodes and the library root above FKPRESET.
    var externalFolder: URL?
    private var displayNodes: [ShelfNode] {
        guard let folder = externalFolder else { return nodes }
        let types = nodes.prefix { $0.type != nil && $0.item == nil }
        let container = ShelfNode(id: folder, title: "FKPRESET", children: Array(types), isPresetRoot: true)
        return [container] + nodes.dropFirst(types.count)
    }
    var selection = Set<URL>()
    var expanded = Set<URL>()
    var query = "" {
        didSet { if oldValue != query { selection = []; anchor = nil; cursor = nil; highlight = nil } }
    }
    var unreadable: [URL] = []
    var revealID: URL?
    var highlight: URL?
    struct Row: Identifiable {
        let node: ShelfNode
        let depth: Int
        let parent: URL?
        var id: URL { node.id }
    }
    var rows: [Row] {
        var result: [Row] = []
        func visit(_ node: ShelfNode, _ depth: Int, _ parent: URL?, _ matched: Bool) {
            guard matched || node.matches(query) else { return }
            result.append(Row(node: node, depth: depth, parent: parent))
            if expanded.contains(node.id) || !query.isEmpty {
                let showAll = matched || node.title.localizedCaseInsensitiveContains(query)
                for child in node.children { visit(child, depth + 1, node.id, showAll) }
            }
        }
        for node in displayNodes { visit(node, 0, nil, query.isEmpty) }
        return result
    }
    var matches: [ShelfNode] { rows.map(\.node).filter { $0.item != nil } }
    func countLabel(for node: ShelfNode) -> String {
        let total = node.leaves.count
        guard !query.isEmpty else { return String(total) }
        let ids = node.isPresetRoot ? Set(node.children.map(\.id)) : [node.id]
        return "\(selected(ids).count) / \(total)"
    }
    mutating func reveal(_ url: URL) {
        func path(_ node: ShelfNode) -> [URL]? {
            if node.id.path == url.path { return [] }
            for child in node.children {
                if let rest = path(child) { return [node.id] + rest }
            }
            return nil
        }
        for node in displayNodes {
            if let parents = path(node) {
                query = ""
                expanded.formUnion(parents)
                revealID = rows.first(where: { $0.id.path == url.path })?.id ?? url
                highlight = revealID
                cursor = revealID
                return
            }
        }
    }
    var shallow = false
    var cursor: URL?
    var anchor: URL?
    var all: [ManagedPreset] { nodes.flatMap(\.leaves) }
    func selected(_ ids: Set<URL>? = nil) -> [ManagedPreset] {
        chosen(ids ?? selection).flatMap(\.leaves)
    }
    func chosen(_ ids: Set<URL>) -> [ShelfNode] {
        guard !ids.isEmpty else { return [] }
        let visible = query.isEmpty ? nil : Set(matches.map(\.id))
        func walk(_ node: ShelfNode, _ inherited: Bool) -> [ShelfNode] {
            let picked = inherited || ids.contains(node.id)
            if picked && visible == nil { return [node] }
            if node.item != nil { return picked && visible?.contains(node.id) == true ? [node] : [] }
            return node.children.flatMap { walk($0, picked) }
        }
        return nodes.flatMap { walk($0, false) }
    }
    var destination: ShelfNode? {
        guard selection.count == 1, let id = selection.first, id != externalFolder else { return nil }
        return rows.first { $0.id == id }?.node
    }
    mutating func collapse(_ node: ShelfNode) {
        expanded.remove(node.id)
        selection.formIntersection(rows.map(\.id))
        anchor = node.id
    }

    mutating func reload(local: Bool) throws {
        guard let root else { nodes = []; externalFolder = nil; return }
        let fm = FileManager.default
        let layout = try ComponentLibrary.bankLayout(at: root)
        let base = root.appendingPathComponent("FKPRESET", isDirectory: true)
        if !local, try SoundBank.directoryExists(base) {
            if externalFolder != base { expanded.insert(base) }
            externalFolder = base
        } else { externalFolder = nil }
        var tree: [ShelfNode] = []
        unreadable = []
        let order = SoundBank.ids
        for type in layout.keys.sorted(by: {
            (order.firstIndex(of: $0) ?? Int.max, $0) < (order.firstIndex(of: $1) ?? Int.max, $1)
        }) {
            let label = String(cString: lxr_component_folder(type))
            let folder = base.appendingPathComponent(label)
            let library = ComponentLibrary(root: root, id: type)
            let branches = try layout[type]!.sorted().map { letter in
                let items = try library.slots(letter).sorted { $0.key < $1.key }.compactMap { slot -> ManagedPreset? in
                    guard let item = try? ManagedPreset(slot.value, bank: letter), item.type == type else {
                        unreadable.append(slot.value)
                        return nil
                    }
                    return item
                }
                return ShelfNode(id: folder.appendingPathComponent(letter), title: letter, type: type, bank: letter,
                          children: items.map { ShelfNode(id: $0.url, title: $0.name, type: type, bank: letter, item: $0) })
            }
            tree.append(ShelfNode(id: folder, title: label, type: type, children: branches))
        }
        if !local && archive == nil {
            func loose(_ directory: URL) throws -> [ShelfNode] {
                var out: [ShelfNode] = []
                for file in try fm.contentsOfDirectory(at: directory, includingPropertiesForKeys: [.isDirectoryKey,.isSymbolicLinkKey,.isPackageKey], options: .skipsHiddenFiles).sorted(by: { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }) {
                    let info = try file.resourceValues(forKeys: [.isDirectoryKey,.isSymbolicLinkKey,.isPackageKey])
                    guard info.isSymbolicLink != true, info.isPackage != true else { continue }
                    if info.isDirectory == true {
                        guard !["FKPRESET","SAMPLES","PROJ00","VIRTUALSD"].contains(file.lastPathComponent.uppercased()) else { continue }
                        // A nested library is navigable, but its slots belong to a separate namespace.
                        let library = fm.fileExists(atPath: file.appendingPathComponent("FKPRESET").path) || VirtualSD.libraryArchive(at: file) != nil
                        if shallow || library {
                            out.append(ShelfNode(id: file, title: file.lastPathComponent, location: true, libraryLink: library))
                            continue
                        }
                        out.append(ShelfNode(id: file, title: file.lastPathComponent, children: try loose(file)))
                    } else if file.pathExtension.lowercased() == "cmp" {
                        let letter = directory.lastPathComponent.uppercased()
                        guard let p = try? ManagedPreset(file, bank: ComponentLibrary.banks.contains(letter) ? letter : "A") else {
                            unreadable.append(file); continue
                        }
                        out.append(ShelfNode(id: file, title: p.name, type: p.type, item: p))
                    }
                }
                return out
            }
            tree += try loose(root)
        }
        nodes = tree
        selection.formIntersection(rows.map(\.id))
    }
}

struct RemovedPreset {
    let url: URL
    let data: Data
    let type: String
    let bank: String
    let stored: URL
}

// Owned by one transfer. Only conflict dialogs and progress updates cross to the main queue.
private final class PresetTransfer {
    var sides: [Shelf]
    var note = ""
    var pendingReveal: [Int:URL] = [:]
    var pendingTypes: [Int:Set<String>] = [:]
    var lastResult: [String:URL] = [:]
    let fm = FileManager.default
    let resolve: VirtualSD.ResolveSlot
    var progress: ((String) -> Void)?
    private var lastUpdate = 0.0

    init(_ sides: [Shelf], resolve: @escaping VirtualSD.ResolveSlot) {
        self.sides = sides
        self.resolve = resolve
    }
    private func report(_ phase: String, _ index: Int, _ total: Int) {
        let now = ProcessInfo.processInfo.systemUptime
        guard index == 1 || index == total || now - lastUpdate > 0.12 else { return }
        lastUpdate = now
        progress?("\(phase) \(index) / \(total)")
    }
    func writable(_ side: Int) throws -> URL {
        guard let root = sides[side].root, sides[side].archive == nil, root.resolvingSymlinksInPath().path == root.path,
              try SoundBank.directoryExists(root), !fm.fileExists(atPath: root.appendingPathComponent(".freakit-bank-export").path) else { throw StockKit.Failure("Choose a writable library outside a backup.") }
        if side == 1, let local = sides[0].root, root.path == "/" || local.path.hasPrefix(root.path + "/") {
            throw StockKit.Failure("Open a library folder before editing.")
        }
        return root
    }
    func locked<T>(_ side: Int, _ body: () throws -> T) throws -> T {
        let root = try writable(side)
        if side == 0 { return try LibraryTransaction.withLock(root: root, body) }
        return try StockSaveDestination.withDirectoryLock(root, body)
    }
    private func sample(_ item: ManagedPreset, root: URL) throws -> (String, Data)? {
        try ManagerSession.readSample(item, root: root)
    }
    func copyNodes(_ nodes: [ShelfNode], from side: Int, to destination: ShelfNode?, move: Bool = false, slot: Int? = nil) throws {
        guard !nodes.isEmpty else { throw StockKit.Failure("Select a preset or folder to copy.") }
        let items = nodes.flatMap(\.leaves)
        let empties = nodes.flatMap { node -> [ShelfNode] in
            if node.type != nil && node.item == nil && node.children.isEmpty { return [node] }
            return node.children.filter { $0.type != nil && $0.bank != nil && $0.item == nil && $0.children.isEmpty }
        }
        guard !items.isEmpty || !empties.isEmpty else { throw StockKit.Failure("This folder contains no preset banks or CMP files.") }
        let target = 1-side
        if let dest = destination, dest.type == nil {
            let root = try writable(target)
            guard target == 1, dest.id.path.hasPrefix(root.path + "/"), dest.id.resolvingSymlinksInPath().path == dest.id.path,
                  try SoundBank.directoryExists(dest.id) else { throw SoundBank.Issue.invalid }
            guard VirtualSD.libraryArchive(at: dest.id) == nil,
                  !["FKPRESET","SAMPLES","PROJ00","VIRTUALSD"].contains(dest.id.lastPathComponent.uppercased()) else {
                throw StockKit.Failure("Choose a writable folder outside a backup.")
            }
            sides[target] = Shelf(root: dest.id, volume: ManagerVolume(dest.id))
            try copyNodes(nodes, from: side, to: nil, move: move, slot: slot)
            return
        }
        let types = Set(items.map(\.type) + empties.compactMap(\.type))
        pendingTypes[target] = types
        if let type = destination?.type, types.contains(where: { $0 != type }) { throw StockKit.Failure("Choose the library root for mixed preset types.") }
        if move { _ = try writable(side) }
        if !empties.isEmpty {
            let root = try writable(target)
            try locked(target) {
                for bank in empties {
                    guard let id = bank.type else { throw SoundBank.Issue.invalid }
                    let library = ComponentLibrary(root: root, id: id)
                    let url: URL
                    if let letter = destination?.bank ?? bank.bank {
                        _ = try library.slots(letter)
                        url = try library.createBank(letter)
                    } else {
                        try library.createTypeFolder()
                        url = library.folder
                    }
                    if items.isEmpty { pendingReveal[target] = url; lastResult[root.path] = url }
                }
            }
            if items.isEmpty { note = "Preset bank folders · " + root.path }
        }
        try transfer(items, from: side, to: destination, move: move, explicitSlot: slot)
        if move && !empties.isEmpty {
            let root = try writable(side)
            try locked(side) {
                for empty in empties {
                    guard let id = empty.type else { throw SoundBank.Issue.invalid }
                    let source = ComponentLibrary(root: root, id: id)
                    let dest = ComponentLibrary(root: try writable(target), id: id)
                    let letter = destination?.bank ?? empty.bank
                    let created = letter.map { dest.folder.appendingPathComponent($0) } ?? dest.folder
                    guard try SoundBank.directoryExists(created) else { throw SoundBank.Issue.changed }
                    try source.removeEmptyFolders(bank: empty.bank)
                }
            }
            if items.isEmpty { note = "Moved \(empties.count) empty folders" }
        }
        if types.count > 1 {
            let root = try writable(target)
            let layout = try ComponentLibrary.bankLayout(at: root)
            guard types.isSubset(of: Set(layout.keys)) else { throw SoundBank.Issue.changed }
            let names = types.map { String(cString: lxr_component_folder($0)) }.sorted()
            note = names.joined(separator: ", ") + " · " + note
        }
    }

    func transfer(_ items: [ManagedPreset], from: Int, to node: ShelfNode?, move: Bool, explicitSlot: Int? = nil) throws {
        let target = 1-from
        let root = try writable(target)
        guard let source = sides[from].root, !items.isEmpty else { return }
        if move { _ = try writable(from) }
        if let type = node?.type, items.contains(where: { $0.type != type }) { throw StockKit.Failure("Choose a matching preset type.") }
        if node?.item != nil && items.count != 1 { throw StockKit.Failure("Choose a bank for multiple presets.") }
        if let slot = explicitSlot, items.count != 1 || !(1...SoundBank.limit).contains(slot) { throw SoundBank.Issue.invalid }
        guard node == nil || node?.type != nil else { throw SoundBank.Issue.invalid }

        // Validate the entire source before making the first change.
        for (index, item) in items.enumerated() {
            report("Checking", index + 1, items.count)
            try item.verify()
            _ = try sample(item, root: source)
        }

        var writtenItems: [(ManagedPreset,URL,Data)] = []
        var skipped = 0, moved = 0
        let reserved = Dictionary(grouping: items, by: { $0.type + "/" + (node?.bank ?? $0.bank) })
            .mapValues { Set($0.compactMap(\.slot)) }
        do {
            for (index, item) in items.enumerated() {
                report("Copying", index + 1, items.count)
                try item.verify()
                let bank = node?.bank ?? item.bank
                let library = ComponentLibrary(root: root, id: item.type)
                let dependency = try sample(item, root: source)
                try locked(target) {
                    let slots = try library.slots(bank)
                    let reservedSlots = reserved[item.type + "/" + bank] ?? []
                    let free = (1...SoundBank.limit).first { slots[$0] == nil && !reservedSlots.contains($0) }
                    var requested = explicitSlot ?? node?.item?.slot ?? item.slot
                    // A loose CMP may have no numeric slot. Repeated drops must still ask.
                    if requested == nil {
                        requested = try slots.keys.sorted().first { index in
                            guard let file = slots[index] else { return false }
                            return try SoundBank.safeData(file, limit: Int(LXR_COMPONENT_WIRE_SIZE)) == item.bytes
                        }
                    }
                    guard var slot = requested ?? free else { throw SoundBank.Issue.full }
                    var old = slots[slot]
                    var previous = try old.map { try SoundBank.safeData($0, limit: Int(LXR_COMPONENT_WIRE_SIZE)) }
                    if let existing = old {
                        switch resolve(existing, item.url, free) {
                        case .skip:
                            if writtenItems.isEmpty { pendingReveal[target] = existing }
                            skipped += 1; return
                        case .cancel: throw StockKit.Failure("Transfer cancelled.")
                        case .replace:
                            if writtenItems.contains(where: { $0.1 == existing }) {
                                throw StockKit.Failure("This slot was written earlier in the transfer. Choose Keep Both or separate banks.")
                            }
                        case .keepBoth:
                            guard let free else { throw SoundBank.Issue.full }
                            slot = free; old = nil; previous = nil
                        }
                    }
                    let plan = SampleTransfer(root, privateLibrary: target == 0)
                    var payload = item.bytes
                    if let (name, data) = dependency {
                        let file = try ManagerSession.sampleURL(name, root: source, item: item)
                        let key = try plan.add(file, preferred: name)
                        guard try SoundBank.safeData(file, limit: SampleLibrary.limit) == data else { throw SoundBank.Issue.changed }
                        payload = try SampleLibrary.component(item.bytes) { _ in key }
                    }
                    let written = try plan.install {
                        try library.put(payload, bank: bank, slot: slot, old: old, previous: previous)
                    }
                    guard try SoundBank.safeData(written, limit: payload.count) == payload else { throw SoundBank.Issue.changed }
                    writtenItems.append((item, written, payload))
                    pendingReveal[target] = written
                    lastResult[root.path] = written
                }
            }
            if move {
                try locked(from) {
                    for (item, url, payload) in writtenItems {
                        try item.verify()
                        guard try SoundBank.safeData(url, limit: payload.count) == payload else { throw SoundBank.Issue.changed }
                        if item.wav != nil {
                            guard try sample(item, root: source)?.1 == sample(ManagedPreset(url, bank: item.bank), root: root)?.1 else { throw SoundBank.Issue.changed }
                        }
                    }
                    for (item, _, _) in writtenItems {
                        report("Moving", moved + 1, writtenItems.count)
                        try item.verify()
                        try fm.removeItem(at: item.url)
                        moved += 1
                    }
                }
            }
        } catch {
            throw StockKit.Failure("\(error.localizedDescription) Written \(writtenItems.count) · Sources removed \(moved) · Skipped \(skipped)")
        }
        let result = pendingReveal[target] ?? root
        let destination = result.pathComponents.suffix(5).joined(separator: "/")
        note = "\(move ? "Moved" : "Copied") \(writtenItems.count) · Skipped \(skipped)  →  \(destination)"
    }
}

@MainActor final class ManagerSession: ObservableObject {
    @Published var sides = [Shelf(), Shelf()]
    @Published var active = 0
    @Published var note = ""
    @Published var busy = false
    @Published var progress = ""
    var asyncUI = false
    var pendingReveal: [Int:URL] = [:]
    private var pendingTypes: [Int:Set<String>] = [:]
    private var lastResult: [String:URL] = [:]
    @Published var rootHover: Int?
    @Published var blankFocus: Int?
    func canWrite(_ side: Int) -> Bool {
        guard let url = try? writable(side) else { return false }
        return fm.isWritableFile(atPath: url.path)
    }
    @Published var autoplay = UserDefaults.standard.bool(forKey: "presetManagerAutoplay") {
        didSet { UserDefaults.standard.set(autoplay, forKey: "presetManagerAutoplay") }
    }
    enum Tab: String { case kits, presets, samples }
    @Published var tab = Tab(rawValue: UserDefaults.standard.string(forKey: "libraryManagerTab") ?? "") ?? .kits {
        didSet { UserDefaults.standard.set(tab.rawValue, forKey: "libraryManagerTab") }
    }
    private var previewTask: Task<Void, Never>?
    private var renderer: Task<PresetHit, Error>?
    private var output: AVAudioEngine?
    private let player = AVAudioPlayerNode()
    private var previewID = UUID()

    func stopAutoplay() {
        previewID = UUID()
        renderer?.cancel(); renderer = nil
        previewTask?.cancel(); previewTask = nil
        if let output { player.stop(); output.stop() }
    }

    func play(_ item: ManagedPreset, side: Int, manual: Bool = false) {
        stopAutoplay()
        guard manual || autoplay, SoundBank.ids.contains(item.type), let root = sides[side].root else { return }
        do {
            try item.verify()
            let wav = try Self.readSample(item, root: root)?.1
            let id = previewID
            let render = Task.detached(priority: .userInitiated) { try PresetHit.render(item, wav: wav) }
            renderer = render
            previewTask = Task { [weak self] in
                do {
                    let hit = try await render.value
                    try Task.checkCancellation()
                    guard let self, let format = AVAudioFormat(standardFormatWithSampleRate: hit.rate, channels: 2),
                          let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(hit.left.count)),
                          let planes = buffer.floatChannelData else { return }
                    buffer.frameLength = buffer.frameCapacity
                    planes[0].update(from: hit.left, count: hit.left.count)
                    planes[1].update(from: hit.right, count: hit.right.count)
                    if output == nil {
                        let engine = AVAudioEngine(); engine.attach(player)
                        engine.connect(player, to: engine.mainMixerNode, format: format)
                        output = engine
                    }
                    try output?.start()
                    player.scheduleBuffer(buffer, completionCallbackType: .dataPlayedBack) { [weak self] _ in
                        Task { @MainActor in
                            if let self, self.previewID == id { self.stopAutoplay() }
                        }
                    }
                    player.play()
                } catch { if !Task.isCancelled { self?.note = error.localizedDescription } }
            }
        } catch { note = error.localizedDescription }
    }

    @Published var drag: [ManagedPreset] = []
    var dragNodes: [ShelfNode] = []
    var clipboardNodes: [ShelfNode] = []
    var clipboardCut = false
    var mouseFlags: NSEvent.ModifierFlags = []
    fileprivate var regions: [ShelfRegion] = []
    let preview = ShelfDragPreview()
    var pointerDrag = false
    var dragCancelled = false
    var clipboardSide = 0
    var clipboardRoot: URL?
    let clipboardToken = UUID().uuidString
    var dragSide = 0
    @Published var hover: URL?
    var token = UUID().uuidString
    @Published var duplicates: [[ManagedPreset]] = []
    @Published var duplicateSelection = Set<URL>()
    @Published var showingDuplicates = false
    @Published var removed: [RemovedPreset] = []
    var batchResolver: ((Bool) -> VirtualSD.ResolveSlot)?
    let resolve: VirtualSD.ResolveSlot
    let changed: () -> Void
    let fm = FileManager.default
    init(root: URL?, resolve: @escaping VirtualSD.ResolveSlot,
         batchResolver: ((Bool) -> VirtualSD.ResolveSlot)? = nil, changed: @escaping () -> Void) {
        self.batchResolver = batchResolver
        self.resolve = resolve
        self.changed = changed
        sides[0].root = root?.standardizedFileURL.resolvingSymlinksInPath()
    }
    func run(_ body: () throws -> Void) {
        guard !busy else { return }
        stopAutoplay()
        note = ""
        do { try body() } catch { note = error.localizedDescription }
        guard !busy else { return } // A background transfer owns its final scan.
        let snapshot = sides
        if asyncUI {
            busy = true
            Task {
                let updated = await Task.detached { Self.scan(snapshot) }.value
                apply(updated)
                busy = false
            }
        } else { apply(Self.scan(snapshot)) }
    }
    nonisolated static func scan(_ shelves: [Shelf]) -> [Result<Shelf,Error>] {
        shelves.enumerated().map { index, shelf in
            Result {
                var copy = shelf
                try copy.reload(local: index == 0)
                return copy
            }
        }
    }
    private func apply(_ updated: [Result<Shelf, Error>]) {
        for (i, result) in updated.enumerated() {
            do {
                var shelf = try result.get()
                if let types = pendingTypes[i], types.count > 1 {
                    for node in shelf.nodes where node.type.map(types.contains) == true {
                        shelf.expanded.insert(node.id)
                    }
                }
                if let id = pendingReveal[i] { shelf.reveal(id) }
                sides[i] = shelf
            } catch {
                sides[i].nodes = []; sides[i].externalFolder = nil; sides[i].selection = []
                note += " " + error.localizedDescription
            }
        }
        pendingReveal = [:]; pendingTypes = [:]
    }
    func choose(_ input: URL, exact: Bool = false, browsingParent: Bool = false) throws {
        guard let local = sides[0].root else { throw SoundBank.Issue.invalid }
        let url = input.standardizedFileURL.resolvingSymlinksInPath()
        let folder = url.pathExtension.lowercased() == "cmp" ? url.deletingLastPathComponent() : url
        let sources = exact || url.pathExtension.lowercased() == "cmp" && !folder.pathComponents.contains("FKPRESET") ? [] : (try? VirtualSD.presetSources(at: folder, local: local)) ?? []
        var chosen = sources.first ?? folder
        if sources.count == 1 && chosen.path.hasPrefix(folder.path + "/") { chosen = folder }
        if sources.count > 1 {
            let picker = NSPopUpButton(frame: NSRect(x: 0,y: 0,width: 420,height: 26), pullsDown: false)
            picker.addItems(withTitles: sources.map(\.path))
            let alert = NSAlert(); alert.messageText = "Choose library"; alert.accessoryView = picker
            alert.addButton(withTitle: "Open"); alert.addButton(withTitle: "Cancel")
            guard alert.runModal() == .alertFirstButtonReturn else { return }
            chosen = sources[picker.indexOfSelectedItem]
        }
        let archive = VirtualSD.libraryArchive(at: chosen)
        let root = archive?.appendingPathComponent("VirtualSD") ?? chosen
        guard (exact || (root.path != "/" && !local.path.hasPrefix(root.path + "/"))), local.path != root.path, !root.path.hasPrefix(local.path + "/"),
              try SoundBank.directoryExists(root) else { throw SoundBank.Issue.invalid }
        var side = Shelf(root: root, archive: archive, volume: ManagerVolume(root))
        side.shallow = browsingParent && archive == nil && !fm.fileExists(atPath: root.appendingPathComponent("FKPRESET").path)
        if !asyncUI { try side.reload(local: false) }
        if let result = lastResult[root.path] {
            pendingReveal[1] = result
            if !asyncUI { side.reveal(result) }
        }
        if url.pathExtension.lowercased() == "cmp" { side.selection = [url]; pendingReveal[1] = url; side.reveal(url) }
        sides[1] = side; active = 1; note = ""
        UserDefaults.standard.set(Array(([chosen.path] + recent.filter { $0 != chosen.path }).prefix(8)), forKey: "presetManagerRecent")
    }
    var parentLocation: URL? {
        guard let current = sides[1].archive ?? sides[1].root, current.path != "/" else { return nil }
        return current.deletingLastPathComponent()
    }
    func up() throws {
        guard let parentLocation, let child = sides[1].archive ?? sides[1].root else { return }
        try choose(parentLocation, exact: true, browsingParent: true)
        pendingReveal[1] = child
        if !asyncUI { sides[1].reveal(child) }
    }
    func restoreLocation() {
        guard sides[1].root == nil, let path = recent.first else { return }
        let url = URL(fileURLWithPath: path, isDirectory: true)
        do {
            try choose(url, exact: true)
            active = 0
        } catch { note = "External location unavailable: " + path }
    }
    var recent: [String] { UserDefaults.standard.stringArray(forKey: "presetManagerRecent") ?? [] }
    func writable(_ side: Int) throws -> URL {
        try PresetTransfer(sides, resolve: resolve).writable(side)
    }
    func locked<T>(_ side: Int, _ body: () throws -> T) throws -> T {
        try PresetTransfer(sides, resolve: resolve).locked(side, body)
    }
    nonisolated static func readSample(_ item: ManagedPreset, root: URL) throws -> (String, Data)? {
        guard let name = item.wav else { return nil }
        return (name, try SoundBank.safeData(sampleURL(name, root: root, item: item), limit: SampleLibrary.limit))
    }
    nonisolated static func sampleURL(_ name: String, root: URL, item: ManagedPreset) throws -> URL {
        let lib = SampleLibrary(root)
        if let file = try lib.local(name) { return file }
        if root.path == (try VirtualSD.userRoot()).path { return try lib.resolve(name, external: true) }
        return try SampleLibrary(item.url.deletingLastPathComponent()).resolve(name)
    }
    enum Action: String {
        case copy = "Copy", paste = "Paste here", slot = "Copy to slot…", move = "Move to other library…"
        case open = "Open folder as library", rename = "Rename…", folder = "New Folder…"
        case delete = "Delete…", finder = "Show in Finder"
    }

    func actions(for node: ShelfNode, side: Int, board: NSPasteboard = .general) -> [Action] {
        if node.isPresetRoot { return [.finder] }
        let shelf = sides[side]
        let nodes = shelf.chosen(shelf.selection.contains(node.id) ? shelf.selection : [node.id])
        let items = nodes.flatMap(\.leaves)
        let single = nodes.count == 1
        let file = single && node.item != nil
        let loose = single && side == 1 && shelf.archive == nil && node.type == nil && node.item == nil
        let canWrite = self.canWrite(side)
        let canWriteOther = self.canWrite(1-side)
        var actions: [Action] = []
        if !items.isEmpty || nodes.contains(where: { $0.type != nil }) { actions.append(.copy) }
        if single, canWrite, clipboardSide != side, clipboardRoot == sides[clipboardSide].root,
           !clipboardNodes.isEmpty, board.string(forType: clipboardType) == clipboardToken {
            let leaves = clipboardNodes.flatMap(\.leaves)
            if (node.type == nil || leaves.allSatisfy({ $0.type == node.type })),
               node.item == nil || leaves.count == 1 { actions.append(.paste) }
        }
        let target = sides[1-side].destination
        if file, canWriteOther, target?.type == nil || target?.type == node.type { actions.append(.slot) }
        if !items.isEmpty || nodes.contains(where: { $0.type != nil }), canWrite, canWriteOther { actions.append(.move) }
        if loose { actions.append(.open) }
        if canWrite, (file || loose && shelf.query.isEmpty), fm.isWritableFile(atPath: node.id.deletingLastPathComponent().path) { actions.append(.rename) }
        if loose, canWrite, fm.isWritableFile(atPath: node.id.path) { actions.append(.folder) }
        if canWrite, !nodes.isEmpty { actions.append(.delete) }
        if fm.fileExists(atPath: node.id.path) { actions.append(.finder) }
        return actions
    }

    private var clipboardType: NSPasteboard.PasteboardType { .init("cz.freaksaver.preset-manager.selection") }
    func copyClipboard(_ side: Int, cut: Bool = false, board: NSPasteboard = .general) {
        let shelf = sides[side]
        let nodes = shelf.chosen(shelf.selection)
        guard !nodes.isEmpty else { note = "Select presets or folders first."; return }
        guard !cut || canWrite(side) else { note = "This library is read-only."; return }
        clipboardCut = cut
        clipboardNodes = nodes; clipboardSide = side; clipboardRoot = shelf.root
        board.clearContents()
        board.setString(clipboardToken, forType: clipboardType)
        let count = nodes.flatMap(\.leaves).count
        note = "\(nodes.count) items · \(count) presets · " + (cut ? "Paste to move" : "Paste to copy")
    }
    func paste(_ side: Int, move: Bool = false, board: NSPasteboard = .general) {
        run {
            guard board.string(forType: clipboardType) == clipboardToken,
                  clipboardSide != side, clipboardRoot == sides[clipboardSide].root else {
                throw StockKit.Failure("Copy a selection in the opposite panel first.")
            }
            let target = sides[side]
            guard target.selection.count <= 1 else { throw StockKit.Failure("Select a single destination.") }
            let destination = target.destination
            let moving = move || clipboardCut
            try copyNodes(clipboardNodes, from: clipboardSide, to: destination, move: moving, pasted: true)
        }
    }
    // A physical folder is a destination for both presets and banks.
    // Over a typed row, keep a dragged folder's own bank layout.
    var draggingFolders: Bool { dragNodes.contains { $0.item == nil } }
    func dropDestination(over row: ShelfNode?) -> ShelfNode? {
        if row?.isPresetRoot == true { return nil }
        return draggingFolders && row?.type != nil ? nil : row
    }

    func transfer(_ items: [ManagedPreset], from: Int, to node: ShelfNode?, move: Bool, explicitSlot: Int? = nil) throws {
        let nodes = items.map { ShelfNode(id: $0.url, title: $0.name, type: $0.type, item: $0) }
        try copyNodes(nodes, from: from, to: node, move: move, slot: explicitSlot)
    }

    func copyNodes(_ nodes: [ShelfNode], from side: Int, to destination: ShelfNode?, move: Bool = false,
                   slot: Int? = nil, pasted: Bool = false) throws {
        let ask = batchResolver?(nodes.flatMap(\.leaves).count > 1) ?? resolve
        let job = PresetTransfer(sides, resolve: PresetConflict.onMain(ask))
        func finish(_ error: Error?) {
            sides = job.sides
            pendingReveal = job.pendingReveal
            pendingTypes = job.pendingTypes
            lastResult.merge(job.lastResult) { _, latest in latest }
            note = error?.localizedDescription ?? job.note
            if error == nil && move && pasted { clipboardNodes = []; clipboardRoot = nil; clipboardCut = false }
            changed()
        }
        if !asyncUI {
            do { try job.copyNodes(nodes, from: side, to: destination, move: move, slot: slot) }
            catch { finish(error); throw error }
            finish(nil)
            return
        }
        busy = true
        progress = "Preparing transfer…"
        job.progress = { [weak self] value in
            DispatchQueue.main.async { self?.progress = value }
        }
        Task {
            let result = await Task.detached(priority: .userInitiated) {
                Result { try job.copyNodes(nodes, from: side, to: destination, move: move, slot: slot) }
            }.value
            switch result {
            case .success: finish(nil)
            case .failure(let error): finish(error)
            }
            await refreshAfterTransfer()
        }
    }

    private func refreshAfterTransfer() async {
        progress = "Refreshing library…"
        let snapshot = sides
        apply(await Task.detached { Self.scan(snapshot) }.value)
        progress = ""
        busy = false
    }

    func runLibrary(_ label: String, operation: @escaping () throws -> Void, completed: @escaping () -> String) {
        guard !busy else { return }
        stopAutoplay()
        busy = true
        progress = label
        Task {
            do {
                try await Task.detached(priority: .userInitiated, operation: operation).value
                note = completed()
            } catch { note = error.localizedDescription }
            await refreshAfterTransfer()
        }
    }

    struct TrashedFolder {
        let original: URL
        let stored: URL
        let presets: [ManagedPreset]
    }
    @Published var trashedFolders: [TrashedFolder] = []

    func deleteSelection(_ nodes: [ShelfNode], side: Int,
                         approve: (String, String) -> Bool,
                         recycle: (URL) throws -> URL = ManagerSession.recycleFolder) throws {
        let folders = nodes.filter { $0.item == nil }
        guard !folders.isEmpty else { try delete(nodes.flatMap(\.leaves), side: side, recycle: recycle, approve: approve); return }
        let root = try writable(side)
        var paths: [URL] = []
        for node in folders {
            if let type = node.type {
                let library = ComponentLibrary(root: root, id: type)
                for parent in [library.folder, library.legacyFolder] {
                    let path = node.bank.map { parent.appendingPathComponent($0) } ?? parent
                    if try SoundBank.directoryExists(path) { paths.append(path) }
                }
            } else { paths.append(node.id) }
        }
        let files = nodes.compactMap(\.item)
        let expected = Set(folders.flatMap(\.leaves).map { $0.url.path })
        func checkFolder(_ directory: URL) throws {
            guard directory.path.hasPrefix(root.path + "/"), directory.resolvingSymlinksInPath().path == directory.path,
                  try SoundBank.directoryExists(directory) else { throw SoundBank.Issue.changed }
            for entry in try fm.contentsOfDirectory(at: directory, includingPropertiesForKeys: [.isDirectoryKey,.isSymbolicLinkKey]) {
                let info = try entry.resourceValues(forKeys: [.isDirectoryKey,.isSymbolicLinkKey])
                guard info.isSymbolicLink != true else { throw SoundBank.Issue.changed }
                if info.isDirectory == true {
                    guard !["SAMPLES","FKPRESET","PROJ00","VirtualSD"].contains(entry.lastPathComponent) else { throw StockKit.Failure("Folder contains another library or samples.") }
                    try checkFolder(entry)
                } else if !expected.contains(entry.path) && ![".DS_Store","TYPE.ID"].contains(entry.lastPathComponent) {
                    throw StockKit.Failure("Folder also contains " + entry.lastPathComponent + ". Review it in Finder.")
                }
            }
        }
        guard !paths.isEmpty else { throw SoundBank.Issue.changed }
        for path in paths { try checkFolder(path) }
        let detail = (paths + files.map(\.url)).map(\.path).joined(separator: "\n")
        guard approve("Move selected folders and presets to Trash?", detail) else { return }
        try locked(side) {
            for path in paths { try checkFolder(path) }
            for item in nodes.flatMap(\.leaves) { try item.verify() }
            let key = try identity(root)
            for (index, path) in paths.enumerated() {
                let stored = try recycle(path)
                if index == 0 {
                    undoSide = side; undoRoot = root; undoIdentity = key
                    removed = []; trashedFolders = []
                }
                trashedFolders.append(TrashedFolder(original: path, stored: stored, presets: folders.flatMap(\.leaves).filter { $0.url.path.hasPrefix(path.path + "/") }))
            }
            for item in files {
                let stored = try recycle(item.url)
                removed.append(RemovedPreset(url: item.url, data: item.bytes, type: item.type, bank: item.bank, stored: stored))
            }
        }
        changed(); note = "Folders deleted · Undo available"
    }

    nonisolated static func recycleFolder(_ url: URL) throws -> URL {
        var result: NSURL?
        try FileManager.default.trashItem(at: url, resultingItemURL: &result)
        guard let result else { throw StockKit.Failure("Item moved to Trash. Restore it in Finder.") }
        return result as URL
    }

    func delete(_ items: [ManagedPreset], side: Int,
                recycle: (URL) throws -> URL = ManagerSession.recycleFolder,
                approve: @MainActor (String, String) -> Bool = { KitConfirmation.ask($0, detail: $1, action: "Move to Trash") }) throws {
        guard !items.isEmpty else { return }
        let root = try writable(side)
        let title = items.count == 1 ? "Move this preset to Trash?" : "Move \(items.count) presets to Trash?"
        let detail = items.prefix(4).map { $0.name + "  ·  " + $0.url.pathComponents.suffix(3).joined(separator: "/") }
        guard approve(title, ([root.path] + detail).joined(separator: "\n")) else { return }
        try locked(side) {
            for item in items { try item.verify() }
            let key = try identity(root)
            for (index, item) in items.enumerated() {
                let stored = try recycle(item.url)
                if index == 0 {
                    undoSide = side; undoRoot = root; undoIdentity = key
                    removed = []; trashedFolders = []
                }
                removed.append(RemovedPreset(url: item.url, data: item.bytes, type: item.type, bank: item.bank, stored: stored))
            }
        }
        changed(); note = "Presets moved to Trash · Undo available"
    }
    var undoSide = 0
    var undoRoot: URL?
    var undoIdentity: [UInt64] = []
    private func identity(_ directory: URL) throws -> [UInt64] {
        let attr = try fm.attributesOfItem(atPath: directory.path)
        guard let volume = attr[.systemNumber] as? NSNumber, let inode = attr[.systemFileNumber] as? NSNumber else { throw SoundBank.Issue.changed }
        return [volume.uint64Value, inode.uint64Value]
    }
    func undo() throws {
        guard let root = undoRoot, try writable(undoSide) == root, try identity(root) == undoIdentity else { throw StockKit.Failure("Reopen the original library to undo.") }
        try locked(undoSide) {
            while let folder = trashedFolders.last {
                guard folder.original.deletingLastPathComponent().resolvingSymlinksInPath().path == folder.original.deletingLastPathComponent().path,
                      !fm.fileExists(atPath: folder.original.path) else { throw SoundBank.Issue.changed }
                for preset in folder.presets where preset.url.path.hasPrefix(root.appendingPathComponent("FKPRESET").path + "/") {
                    if let slot = preset.slot, try ComponentLibrary(root: root, id: preset.type).slots(preset.bank)[slot] != nil { throw SoundBank.Issue.changed }
                }
                try fm.moveItem(at: folder.stored, to: folder.original)
                trashedFolders.removeLast()
            }
            while let file = removed.last {
                let parent = file.url.deletingLastPathComponent()
                guard parent.resolvingSymlinksInPath().path == parent.path else { throw SoundBank.Issue.changed }
                if let slot = SDName.slot(file.url.lastPathComponent, LXR_SD_PRESET) {
                    if file.url.path.hasPrefix(root.appendingPathComponent("FKPRESET").path + "/"),
                       try ComponentLibrary(root: root, id: file.type).slots(file.bank)[slot] != nil { throw SoundBank.Issue.changed }
                    guard try !fm.contentsOfDirectory(atPath: parent.path).contains(where: { SDName.slot($0, LXR_SD_PRESET) == slot }) else { throw SoundBank.Issue.changed }
                }
                guard try SoundBank.safeData(file.stored, limit: file.data.count) == file.data else { throw SoundBank.Issue.changed }
                try fm.moveItem(at: file.stored, to: file.url)
                removed.removeLast()
            }
        }
        changed(); note = "Deletion undone"
    }
    func find(_ side: Int, selected: Bool) throws {
        guard let root = sides[side].root else { return }
        let items = selected ? sides[side].selected() : sides[side].all
        if asyncUI {
            busy = true
            Task {
                defer { busy = false }
                do {
                    let result = try await Task.detached { try Self.group(items, root: root) }.value
                    present(result, side)
                } catch { note = error.localizedDescription }
            }
        } else { present(try Self.group(items, root: root), side) }
    }
    private func present(_ result: [[ManagedPreset]], _ side: Int) {
        duplicateSelection = []; duplicates = result
        active = side; showingDuplicates = true
    }
    nonisolated static func group(_ items: [ManagedPreset], root: URL) throws -> [[ManagedPreset]] {
        var groups: [Data:[ManagedPreset]] = [:]
        for item in items {
            var record = item.record
            if item.wav != nil {
                _ = withUnsafeMutableBytes(of: &record.values) { $0[(Int(record.count)-Int(ASP_ROOT_LENGTH))..<Int(record.count)].initializeMemory(as: UInt8.self, repeating: 0) }
            }
            var key = try ComponentLibrary.encode(record, name: "Preset")
            if let (_, data) = try readSample(item, root: root) { key.append(contentsOf: SHA256.hash(data: data)) }
            groups[key, default: []].append(item)
        }
        return groups.values.filter { $0.count > 1 }.sorted { $0[0].url.path < $1[0].url.path }
    }
}

private struct ShelfDrop: DropDelegate {
    let model: ManagerSession
    let side: Int
    let node: ShelfNode?
    var foldersOnly = false
    let hover: (Bool) -> Void
    @MainActor func validateDrop(info: DropInfo) -> Bool {
        guard (!foldersOnly || model.draggingFolders), model.dragSide != side, !model.dragNodes.isEmpty, model.sides[side].root != nil, model.sides[side].archive == nil else { return false }
        let node = model.dropDestination(over: self.node)
        if node?.type == nil && node != nil && side != 1 { return false }
        if node?.item != nil && model.drag.count != 1 { return false }
        return node?.type.map { type in model.drag.allSatisfy { $0.type == type } } ?? true
    }
    func dropEntered(info: DropInfo) { hover(true) }
    func dropExited(info: DropInfo) { hover(false) }
    func dropUpdated(info: DropInfo) -> DropProposal? { DropProposal(operation: validateDrop(info: info) ? .copy : .forbidden) }
    @MainActor func performDrop(info: DropInfo) -> Bool {
        defer { hover(false); model.drag = []; model.dragNodes = [] }
        guard validateDrop(info: info), let provider = info.itemProviders(for: [.plainText]).first else { return false }
        let nodes = model.dragNodes, from = model.dragSide, token = model.token
        let destination = model.dropDestination(over: node)
        provider.loadObject(ofClass: NSString.self) { value, _ in
            guard value as? String == token else { return }
            Task { @MainActor in model.run { try model.copyNodes(nodes, from: from, to: destination) } }
        }
        return true
    }
}

// Track the visible drop regions in the same coordinate space as the row gesture.
private struct ShelfRegion: Equatable {
    enum Kind: Equatable { case path, viewport, row(URL) }
    let side: Int
    let kind: Kind
    let frame: CGRect
}
private struct ShelfRegions: PreferenceKey {
    static let defaultValue: [ShelfRegion] = []
    static func reduce(value: inout [ShelfRegion], nextValue: () -> [ShelfRegion]) {
        value.append(contentsOf: nextValue())
    }
}
private extension View {
    func shelfRegion(_ side: Int, _ kind: ShelfRegion.Kind) -> some View {
        background(GeometryReader { proxy in
            Color.clear.preference(key: ShelfRegions.self, value: [
                ShelfRegion(side: side, kind: kind, frame: proxy.frame(in: .named("PresetPanes")))
            ])
        })
    }
}

// Isolate pointer updates so moving the preview doesn't rebuild either tree.
final class ShelfDragPreview: ObservableObject {
    @Published var point: CGPoint?
    var nodes: [ShelfNode] = []
}

struct ShelfDragLabel: View {
    let nodes: [ShelfNode]
    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            ForEach(Array(nodes.prefix(3).enumerated()), id: \.offset) { index, node in
                HStack(spacing: 7) {
                    Image(systemName: node.item == nil ? "folder.fill" : "waveform")
                        .foregroundStyle(node.item == nil ? Color.cyan : Color.white)
                        .frame(width: 17)
                    Text(node.title).lineLimit(1).font(.callout.weight(.medium))
                    Spacer(minLength: 2)
                    if index == 0 && nodes.count > 1 {
                        Text("\(nodes.count)").font(.caption.bold().monospacedDigit())
                            .padding(.horizontal, 6).padding(.vertical, 2)
                            .background(LXRStyle.accent, in: Capsule())
                    }
                }
                .padding(.horizontal, 8).frame(width: 184, height: 26)
                .background(Color(white: 0.16), in: RoundedRectangle(cornerRadius: 6))
                .overlay(RoundedRectangle(cornerRadius: 6).stroke(.white.opacity(0.3)))
                .opacity(0.90 - Double(index) * 0.13)
                .offset(x: CGFloat(index * 4))
            }
        }
        .foregroundStyle(.white)
        .shadow(color: .black.opacity(0.3), radius: 4, y: 2)
    }
}

private struct ShelfDragOverlay: View {
    @ObservedObject var preview: ShelfDragPreview
    var body: some View {
        GeometryReader { area in
            if let point = preview.point, !preview.nodes.isEmpty {
                ShelfDragLabel(nodes: preview.nodes)
                    .offset(x: point.x + 212 < area.size.width ? point.x + 14 : point.x - 206,
                            y: point.y + 104 < area.size.height ? point.y + 14 : point.y - 96)
            }
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }
}

// Only configure the manager sheet, never the main editor or a DAW host window.
private struct ManagerResizeGrip: NSViewRepresentable {
    final class Grip: NSView {
        private var monitor: Any?
        deinit { if let monitor { NSEvent.removeMonitor(monitor) } }
        private var origin: NSPoint?
        private var initial = NSRect.zero
        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            NotificationCenter.default.removeObserver(self)
            if let monitor { NSEvent.removeMonitor(monitor); self.monitor = nil }
            DispatchQueue.main.async { [weak self] in
                guard let self, let panel = self.window, panel.isSheet, self.monitor == nil else { return }
                // SwiftUI can intercept the corner before NSView hit testing.
                self.monitor = NSEvent.addLocalMonitorForEvents(matching: [.leftMouseDown, .leftMouseDragged, .leftMouseUp]) { [weak self] event in
                    guard let self, let sheet = self.window, event.window === sheet, sheet.isSheet else { return event }
                    switch event.type {
                    case .leftMouseDown:
                        self.origin = nil
                        guard self.bounds.contains(self.convert(event.locationInWindow, from: nil)) else { return event }
                        self.mouseDown(with: event)
                    case .leftMouseDragged where self.origin != nil: self.mouseDragged(with: event)
                    case .leftMouseUp where self.origin != nil: self.mouseUp(with: event)
                    default: return event
                    }
                    return nil
                }
                panel.styleMask.insert(.resizable)
                panel.contentMinSize = NSSize(width: 740, height: 450)
                panel.contentMaxSize = NSSize(width: 10000, height: 10000)
                self.resize(panel, frame: panel.frame, width: max(740, UserDefaults.standard.double(forKey: "managerWidth")),
                            height: UserDefaults.standard.object(forKey: "managerHeight") == nil ? 520 : UserDefaults.standard.double(forKey: "managerHeight"))
                NotificationCenter.default.addObserver(self, selector: #selector(self.storeSize),
                    name: NSWindow.didEndLiveResizeNotification, object: panel)
            }
        }
        private func resize(_ panel: NSWindow, frame: NSRect, width: CGFloat, height: CGFloat) {
            guard let screen = panel.screen?.visibleFrame else { return }
            let w = min(max(740, width), max(740, 2 * min(frame.midX-screen.minX, screen.maxX-frame.midX)-12))
            let h = min(max(450, height), max(450, frame.maxY-screen.minY-8))
            panel.setFrame(NSRect(x: frame.midX-w/2, y: frame.maxY-h, width: w, height: h), display: true)
        }
        @objc private func storeSize() {
            guard let panel = window, panel.isSheet else { return }
            UserDefaults.standard.set(panel.frame.width, forKey: "managerWidth")
            UserDefaults.standard.set(panel.frame.height, forKey: "managerHeight")
        }
        override func mouseDown(with event: NSEvent) {
            guard let panel = window, panel.isSheet else { return }
            initial = panel.frame
            origin = panel.convertPoint(toScreen: event.locationInWindow)
        }
        override func mouseDragged(with event: NSEvent) {
            guard let panel = window, panel.isSheet, let origin else { return }
            let p = panel.convertPoint(toScreen: event.locationInWindow)
            resize(panel, frame: initial, width: initial.width+2*(p.x-origin.x), height: initial.height+origin.y-p.y)
        }
        override func mouseUp(with event: NSEvent) { origin = nil; storeSize() }
        override func draw(_ dirtyRect: NSRect) {
            NSColor.secondaryLabelColor.setStroke()
            for offset in [6, 10, 14] {
                let path = NSBezierPath()
                path.move(to: NSPoint(x: bounds.maxX-CGFloat(offset), y: 3))
                path.line(to: NSPoint(x: bounds.maxX-3, y: CGFloat(offset)))
                path.stroke()
            }
        }
    }
    func makeNSView(context: Context) -> Grip { Grip() }
    func updateNSView(_ view: Grip, context: Context) {}
}

// Keep the mount identity as well as the path. Another card may reuse its name.
struct ManagerVolume: Equatable {
    let root: URL
    let device: UInt64
    let uuid: String?

    init?(_ location: URL) {
        let path = URL(fileURLWithPath: location.path).resolvingSymlinksInPath()
        guard let info = try? path.resourceValues(forKeys: [.volumeURLKey, .volumeIsLocalKey,
            .volumeIsRemovableKey, .volumeIsEjectableKey, .volumeUUIDStringKey]),
              info.volumeIsLocal == true,
              // An SD card in the built-in reader also reports itself as internal.
              info.volumeIsEjectable == true || info.volumeIsRemovable == true,
              let volume = info.volume, volume.path.hasPrefix("/Volumes/"),
              let attrs = try? FileManager.default.attributesOfItem(atPath: volume.path),
              let number = attrs[.systemNumber] as? NSNumber else { return nil }
        root = volume
        device = number.uint64Value
        uuid = info.volumeUUIDString
    }

    func contains(_ url: URL?) -> Bool {
        guard let path = url?.standardizedFileURL.path else { return false }
        return path == root.path || path.hasPrefix(root.path + "/")
    }

    @MainActor func eject(_ location: URL) throws {
        guard ManagerVolume(location) == self else { throw StockKit.Failure("The volume changed. Reopen it before ejecting.") }
        try NSWorkspace.shared.unmountAndEjectDevice(at: root)
    }
}

struct ManagerEjectButton: View {
    let location: URL
    let volume: ManagerVolume
    @ObservedObject var audio: DrumAudio
    @ObservedObject var model: ManagerSession
    @ObservedObject var projects: KitWorkspace

    var body: some View {
        Button { eject(volume) } label: { Image(systemName: "eject") }
            .disabled(model.busy)
            .help("Eject \(volume.root.lastPathComponent)")
            .accessibilityLabel("Eject \(volume.root.lastPathComponent)")
    }

    private func eject(_ volume: ManagerVolume) {
        guard !model.busy else { return }
        if audio.dirty && volume.contains(audio.externalKitPath) {
            let alert = NSAlert()
            alert.messageText = "Eject \(volume.root.lastPathComponent)?"
            alert.informativeText = "Your changes will stay in the editor. Reconnect the card to save them."
            alert.addButton(withTitle: "Cancel")
            alert.addButton(withTitle: "Eject")
            guard alert.runModal() == .alertSecondButtonReturn else { return }
        }
        model.stopAutoplay()
        do {
            try volume.eject(location)
        } catch {
            let alert = NSAlert()
            alert.messageText = "Couldn’t eject \(volume.root.lastPathComponent)"
            alert.informativeText = error.localizedDescription
            alert.runModal()
            return
        }
        for side in projects.panes.indices where volume.contains(projects.panes[side]?.directory) {
            projects.panes[side] = nil
            projects.reveal[side] = nil
        }
        if volume.contains(projects.clip?.shelf.directory) { projects.clip = nil }
        projects.undo.removeAll { $0.edits.contains { volume.contains($0.directory) } }
        projects.redo.removeAll { $0.edits.contains { volume.contains($0.directory) } }
        if volume.contains(model.sides[1].root) {
            model.sides[1] = Shelf()
            model.pendingReveal[1] = nil
            model.active = 0
            model.duplicates = []
            model.duplicateSelection = []
            model.showingDuplicates = false
        }
        if volume.contains(model.clipboardRoot) { model.clipboardNodes = []; model.clipboardRoot = nil }
        model.removed.removeAll { volume.contains($0.url) }
        model.trashedFolders.removeAll { volume.contains($0.original) }
        audio.updateKitAvailability()
        let message = "\(volume.root.lastPathComponent) ejected"
        projects.note = message
        model.note = message
    }
}

struct PresetManagerView: View {
    @ObservedObject var audio: DrumAudio
    @StateObject private var model: ManagerSession
    @StateObject private var projects = KitWorkspace()
    @Environment(\.dismiss) private var dismiss
    @FocusState private var focused: Int?
    @FocusState private var searching: Int?
    private var source: Shelf { model.sides[model.active] }
    private var other: Shelf { model.sides[1-model.active] }
    private var picked: [ShelfNode] { source.chosen(source.selection) }
    private var hasUndo: Bool { !model.removed.isEmpty || !model.trashedFolders.isEmpty }
    private var canTransfer: Bool {
        guard !picked.isEmpty, other.selection.count <= 1, model.canWrite(1-model.active) else { return false }
        let items = picked.flatMap(\.leaves)
        guard !items.isEmpty || picked.contains(where: { $0.type != nil }) else { return false }
        if let target = other.destination, let type = target.type {
            return (target.item == nil || items.count == 1) && items.allSatisfy { $0.type == type }
        }
        return true
    }
    private var canCreate: Bool {
        guard model.active == 1, source.selection.count <= 1, model.canWrite(1) else { return false }
        if let node = source.destination { return node.type == nil && node.item == nil }
        return source.selection.isEmpty
    }
    private var status: String {
        if model.busy { return model.progress.isEmpty ? "Working…" : model.progress }
        if !model.note.isEmpty { return model.note }
        if other.selection.count > 1 && !source.selection.isEmpty {
            if model.clipboardSide != model.active && !model.clipboardNodes.isEmpty {
                return "Paste into " + (source.destination?.title ?? "the active library") + " · ⌘V"
            }
            return "Select a single destination or click the opposite path for automatic routing."
        }
        let count = source.selected().count
        let folders = picked.filter { $0.item == nil }.count
        let prefix = folders == 0 ? "" : (folders == 1 ? "1 folder · " : "\(folders) folders · ")
        let target = other.destination
        let label = [target?.type.map { String(cString: lxr_component_folder($0)) }, target?.bank, target?.item?.name ?? (target?.type == nil ? target?.title : nil)].compactMap { $0 }.joined(separator: " / ")
        let direction = model.active == 0 ? "Editor → External" : "External → Editor"
        return prefix + "\(count) selected    ·    " + direction + (label.isEmpty ? "" : " / " + label)
    }
    init(audio: DrumAudio) {
        self.audio = audio
        _model = StateObject(wrappedValue: ManagerSession(root: audio.presetRoot, resolve: audio.resolvePresetSlot, batchResolver: audio.presetResolver, changed: audio.refreshManagedPresets))
    }
    var body: some View {
        VStack(spacing: 10) {
            HStack {
                Text("Library Manager").font(.title2.bold())
                Picker("View", selection: $model.tab) {
                    Text("KITS").tag(ManagerSession.Tab.kits)
                    Text("PRESETS").tag(ManagerSession.Tab.presets)
                    Text("SAMPLES").tag(ManagerSession.Tab.samples)
                }.labelsHidden().pickerStyle(.segmented).frame(width: 247)
                .onChange(of: model.tab) { _,_ in model.stopAutoplay(); cancelDrag() }
                Spacer()
                if model.tab != .kits, let location = model.sides[1].root, let volume = model.sides[1].volume {
                    ManagerEjectButton(location: location, volume: volume, audio: audio, model: model, projects: projects)
                }
                if model.tab != .kits {
                    Toggle("Autoplay", isOn: $model.autoplay)
                        .toggleStyle(.switch).controlSize(.small).tint(LXRStyle.accent)
                        .onChange(of: model.autoplay) { _, enabled in if !enabled { model.stopAutoplay() } }
                }
                if model.tab == .samples {
                    Button("Location…") { pickLocation() }
                }
            }
            if model.tab == .kits {
                KitManager(audio: audio, manager: model, state: projects)
            } else if model.tab == .samples {
                SampleManager(audio: audio, externalRoot: model.sides[1].root, autoplay: model.autoplay)
                Divider()
                HStack {
                    Spacer()
                    Button("Done") { dismiss() }.keyboardShortcut(.defaultAction).tint(LXRStyle.accent)
                }
            } else {
            HStack(spacing: 1) { pane(0); Divider(); pane(1) }
            Divider()
            HStack {
                if model.busy { ProgressView().controlSize(.small) }
                Text(status).font(.callout).lineLimit(2).help(status)
                Spacer()
                let unreadable = model.sides.flatMap(\.unreadable)
                if !unreadable.isEmpty {
                    Label("\(unreadable.count) unreadable CMP", systemImage: "exclamationmark.triangle")
                        .foregroundStyle(.orange).help(unreadable.map(\.path).joined(separator: "\n"))
                }
            }.frame(minHeight: 20)
            HStack {
                Button("Copy  F5") { copy(false) }.help("⌘C, then ⌘V in the other panel").disabled(!canTransfer)
                Button("Move  F6") { copy(true) }.help("⌘X then ⌘V, or ⌘C then ⌥⌘V").disabled(!canTransfer || !model.canWrite(model.active) || picked.isEmpty)
                Button("New Folder  F7") { newFolder() }.help("⇧⌘N").disabled(!canCreate)
                Button("Delete  F8", role: .destructive) { remove() }.help("Move to Trash (⌘⌫)").tint(LXRStyle.accent).disabled(picked.isEmpty || !model.canWrite(model.active))
                Button("Undo Delete") { model.run { try model.undo() } }.disabled(!hasUndo)
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction).tint(LXRStyle.accent)
            }
            }
        }
        .overlay { ShelfDragOverlay(preview: model.preview) }
        .coordinateSpace(name: "PresetPanes")
        .onPreferenceChange(ShelfRegions.self) { model.regions = $0 }
        .tint(Color(white: 0.84))
        .disabled(model.busy)
        .interactiveDismissDisabled(model.busy)
        .onChange(of: model.busy) { _, working in
            if model.tab == .presets && !working && !model.showingDuplicates { focused = model.active }
        }
        .padding(14).frame(minWidth: 740, idealWidth: 850, maxWidth: .infinity, minHeight: 450, idealHeight: 520, maxHeight: .infinity)
        .overlay(alignment: .bottomTrailing) {
            ManagerResizeGrip().frame(width: 18, height: 18).help("Drag to resize Library Manager")
        }
        .background(ManagerClipboardKeys(model: model) { command in
            guard !model.busy, !model.showingDuplicates else { return }
            if model.tab == .kits {
                KitManager(audio: audio, manager: model, state: projects).handle(command)
                return
            }
            guard model.tab == .presets else { return }
            switch command {
            case .copy: model.copyClipboard(model.active)
            case .cut: model.copyClipboard(model.active, cut: true)
            case .paste: model.paste(model.active)
            case .move: model.paste(model.active, move: true)
            case .trash: remove()
            case .folder: newFolder()
            case .undo: if hasUndo { model.run { try model.undo() } }
            case .redo: break
            case .all: selectAll(model.active)
            }
        })
        .onAppear {
#if !LXR_PLUGIN
            audio.openManager = model
#endif
            model.asyncUI = true
            model.run { model.restoreLocation() }
            focused = 0
        }
        .onChange(of: searching) { _, value in
            if let value { model.active = value; model.note = "" }
        }
        .onExitCommand {
            guard !model.busy else { return }
            if model.tab == .samples { model.tab = .presets; return }
            if model.tab == .kits { dismiss(); return }
            if model.pointerDrag { model.dragCancelled = true; cancelDrag(); model.note = "" }
            else if !source.query.isEmpty { model.sides[model.active].query = "" }
            else if !source.selection.isEmpty { model.sides[model.active].selection = [] }
            else { dismiss() }
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didResignActiveNotification)) { _ in
            if model.pointerDrag { cancelDrag() }
        }
        .onDisappear { cancelDrag(); model.stopAutoplay() }
        .onChange(of: model.blankFocus) { _, value in if let value { activate(value); model.blankFocus = nil } }
        .onChange(of: focused) { _, value in if let value { model.active = value } }
        .sheet(isPresented: $model.showingDuplicates) {
            VStack(alignment: .leading) {
                Text("Find duplicates").font(.headline)
                List(selection: $model.duplicateSelection) {
                    ForEach(model.duplicates.indices, id: \.self) { i in
                        Section(model.duplicates[i][0].name) {
                            ForEach(model.duplicates[i], id: \.url) { item in Text(item.url.path).tag(item.url) }
                        }
                    }
                }
                if model.duplicates.isEmpty { Text("No matching presets") }
                HStack {
                    Button("Delete selected…") {
                        model.run { try model.delete(model.duplicates.flatMap { $0 }.filter { model.duplicateSelection.contains($0.url) }, side: model.active) }
                        model.showingDuplicates = false
                    }.disabled(model.duplicateSelection.isEmpty || !model.canWrite(model.active))
                    Spacer(); Button("Done") { model.showingDuplicates = false }
                }
            }.padding().frame(width: 650, height: 360)
        }
    }

    private func pane(_ side: Int) -> some View {
        let shelf = model.sides[side]
        let rows = shelf.rows
        let total = shelf.all.count
        return VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(side == 0 ? "EDITOR LIBRARY" : "EXTERNAL").font(.headline)
                if shelf.root != nil && !shelf.shallow {
                    Text(shelf.query.isEmpty ? "\(total)" : "\(shelf.matches.count) / \(total)").foregroundStyle(.secondary)
                }
                Spacer()
                if shelf.archive != nil { Label("Read only", systemImage: "lock") }
            }
            .frame(height: 22)
            .contentShape(Rectangle()).onTapGesture { activate(side) }
            .onDrag {
                startDrag(side, ids: Set(shelf.nodes.map(\.id)))
            } preview: {
                ShelfDragLabel(nodes: shelf.chosen(Set(shelf.nodes.map(\.id))))
            }
            HStack(spacing: 5) {
                if side == 1 {
                    Button { model.run { try model.up() } } label: { Image(systemName: "arrow.up") }
                        .help("Up one level").accessibilityLabel("Up one level").disabled(model.parentLocation == nil)
                }
                Button {
                    if shelf.root == nil { pickLocation() }
                    else { activate(side); model.sides[side].selection = [] }
                } label: {
                    Label(shelf.root?.path ?? "Choose a location…", systemImage: "folder")
                        .lineLimit(1).truncationMode(.middle).padding(.horizontal, 7)
                        .frame(maxWidth: .infinity, minHeight: 28, alignment: .leading)
                        .background(model.rootHover == side ? LXRStyle.accent.opacity(0.24) : Color.secondary.opacity(0.12), in: RoundedRectangle(cornerRadius: 5))
                        .contentShape(Rectangle())
                }
                .shelfRegion(side, .path)
                .buttonStyle(.plain).help(shelf.root?.path ?? "Open a folder or library")
                .onDrop(of: [.plainText], delegate: ShelfDrop(model: model, side: side, node: nil, hover: { model.rootHover = $0 ? side : nil }))
                if side == 1 {
                    Menu("Location") {
                        Button("Downloads") { open(FileManager.default.urls(for: .downloadsDirectory, in: .userDomainMask)[0]) }
                        Button("Open Folder…", action: pickLocation)
                        Section("Volumes") {
                            ForEach((FileManager.default.mountedVolumeURLs(includingResourceValuesForKeys: nil, options: .skipHiddenVolumes) ?? []).filter { $0.path.hasPrefix("/Volumes/") }, id: \.self) { url in Button(url.lastPathComponent) { open(url) } }
                        }
                        Section("Recent") { ForEach(model.recent, id: \.self) { path in Button(path) { open(URL(fileURLWithPath: path)) } } }
                    }.fixedSize()
                }
            }
            .frame(height: 30)
            TextField("Search presets or folders", text: $model.sides[side].query)
                .textFieldStyle(.roundedBorder).focused($searching, equals: side)
                .disabled(shelf.root == nil)
                .onChange(of: shelf.query) { _, _ in if searching == side { model.stopAutoplay(); model.note = "" } }
            ScrollViewReader { proxy in
                GeometryReader { viewport in
                    ScrollView(.vertical) {
                        ZStack(alignment: .topLeading) {
                            BlankShelfTarget(model: model, side: side)
                                .frame(maxWidth: .infinity).frame(height: viewport.size.height)
                            LazyVStack(alignment: .leading, spacing: 0) {
                                ForEach(rows) { entry in row(entry, side: side, rows: rows).id(entry.id) }
                            }.frame(maxWidth: .infinity, alignment: .leading)
                            if rows.isEmpty && shelf.root != nil && !model.busy {
                                Text(shelf.query.isEmpty ? "Empty folder" : "No results")
                                    .foregroundStyle(.secondary).padding().allowsHitTesting(false)
                            }
                        }
                    }
                    .shelfRegion(side, .viewport)
                    .scrollIndicators(.visible)
                    .onChange(of: shelf.revealID) { _, url in
                        if let url { proxy.scrollTo(url); model.sides[side].revealID = nil }
                    }
                }
            }
            .focusable()
            .focused($focused, equals: side)
            .focusEffectDisabled()
            .onKeyPress(.space, phases: [.down,.up]) { key in
                if key.phase == .up { model.stopAutoplay() }
                else if let item = shelf.destination?.item { model.play(item, side: side, manual: true) }
                return .handled
            }
            .onKeyPress { key in
                if side == 1 && key.key == .upArrow && key.modifiers.contains(.command) { model.run { try model.up() }; return .handled }
                if key.key == .tab { activate(1-side); return .handled }
                if [.upArrow, .downArrow, .leftArrow, .rightArrow].contains(key.key) {
                    navigate(key, side, rows); return .handled
                }
                if key.key == .delete || key.key == .deleteForward { remove(); return .handled }
                if key.modifiers.contains(.command), key.characters.lowercased() == "z" { if hasUndo { model.run { try model.undo() } }; return .handled }
                if key.modifiers.contains(.command), key.characters.lowercased() == "a" {
                    selectAll(side)
                    return .handled
                }
                switch key.key.character.unicodeScalars.first?.value {
                case 0xf705: rename()
                case 0xf708: copy(false)
                case 0xf709: copy(true)
                case 0xf70a: newFolder()
                case 0xf70b: remove()
                default: return .ignored
                }
                return .handled
            }
        }.padding(9).frame(maxWidth: .infinity, maxHeight: .infinity)
        .contentShape(Rectangle())

        .overlay(alignment: .top) { Rectangle().fill(model.active == side ? LXRStyle.accent : Color.secondary.opacity(0.25)).frame(height: 2) }
    }
    private func toggle(_ node: ShelfNode, _ side: Int) {
        activate(side)
        if node.location {
            model.run { try model.choose(node.id, exact: true) }
        } else if model.sides[side].expanded.contains(node.id) {
            model.sides[side].collapse(node)
        } else { model.sides[side].expanded.insert(node.id) }
    }
    private func selectAll(_ side: Int) {
        activate(side)
        let shelf = model.sides[side]
        let nodes = shelf.query.isEmpty ? shelf.nodes.filter { $0.type != nil || !$0.leaves.isEmpty } : shelf.matches
        model.sides[side].selection = Set(nodes.map(\.id))
        model.sides[side].anchor = nodes.first?.id
        model.sides[side].cursor = nodes.last?.id
    }
    private func select(_ node: ShelfNode, _ side: Int, _ rows: [Shelf.Row], shift: Bool, command: Bool) {
        activate(side)
        let shelf = model.sides[side]
        if shift, let anchor = shelf.anchor, let a = rows.firstIndex(where: { $0.id == anchor }),
           let b = rows.firstIndex(where: { $0.id == node.id }) {
            let range = rows[min(a,b)...max(a,b)].filter { node.item == nil || $0.node.item != nil }
            model.sides[side].selection = Set(range.map(\.id))
        } else {
            if command { model.sides[side].selection.formSymmetricDifference([node.id]) }
            else { model.sides[side].selection = [node.id] }
            model.sides[side].anchor = node.id
        }
        model.sides[side].highlight = nil
        model.sides[side].cursor = node.id
        if model.autoplay && !shift && !command, let item = node.item { model.play(item, side: side) }
        else { model.stopAutoplay() }
    }
    private func navigate(_ key: KeyPress, _ side: Int, _ rows: [Shelf.Row]) {
        guard !rows.isEmpty else { return }
        let shelf = model.sides[side]
        let index = rows.firstIndex { $0.id == shelf.cursor }
        var target = index ?? 0
        if key.key == .downArrow { target = min(rows.count - 1, (index ?? -1) + 1) }
        if key.key == .upArrow { target = max(0, (index ?? 1) - 1) }
        let entry = rows[target]
        if key.key == .rightArrow && entry.node.item == nil {
            if entry.node.location || (shelf.query.isEmpty && !shelf.expanded.contains(entry.id)) { toggle(entry.node, side); return }
            if !entry.node.children.isEmpty && target + 1 < rows.count { target += 1 }
        }
        if key.key == .leftArrow {
            if shelf.query.isEmpty && shelf.expanded.contains(entry.id) { toggle(entry.node, side); return }
            if let parent = rows.firstIndex(where: { $0.id == entry.parent }) { target = parent }
        }
        select(rows[target].node, side, rows, shift: key.modifiers.contains(.shift), command: false)
        model.sides[side].revealID = rows[target].id
    }
    private func row(_ entry: Shelf.Row, side: Int, rows: [Shelf.Row]) -> some View {
        let shelf = model.sides[side], node = entry.node
        let folder = node.item == nil
        let expanded = !node.location && (shelf.expanded.contains(node.id) || !shelf.query.isEmpty)
        return HStack(spacing: 6) {
            if folder {
                Button { toggle(node, side) } label: {
                    Image(systemName: expanded ? "chevron.down" : "chevron.right")
                        .font(.caption.bold()).frame(width: 17, height: 23).contentShape(Rectangle())
                }.buttonStyle(.plain).disabled(!shelf.query.isEmpty && !node.location)
                 .accessibilityLabel((expanded ? "Collapse " : "Expand ") + node.title)
            }
            HStack(spacing: 7) {
                Image(systemName: folder ? "folder" : "waveform").foregroundStyle(.secondary)
                if let slot = node.item?.slot { Text(String(format: "%03d", slot)).font(.callout.monospacedDigit()) }
                Text(node.title).lineLimit(1).fontWeight(folder && entry.depth == 0 ? .medium : .regular)
                Spacer()
                if node.libraryLink {
                    Text("Library").font(.caption).foregroundStyle(.secondary)
                } else if folder && !node.location {
                    Text(shelf.countLabel(for: node))
                        .font(.callout.monospacedDigit()).foregroundStyle(.secondary)
                }
            }
            .frame(height: 26).contentShape(Rectangle())
            .onTapGesture {
                let flags = model.mouseFlags.union(NSApp.currentEvent?.modifierFlags ?? [])
                select(node, side, rows, shift: flags.contains(.shift), command: flags.contains(.command))
                if folder && NSApp.currentEvent?.clickCount == 2 {
                    if node.type == nil && !node.isPresetRoot { model.run { try model.choose(node.id, exact: true) } }
                    else if shelf.query.isEmpty { toggle(node, side) }
                }
            }
        }
        .padding(.leading, CGFloat(entry.depth * 18 + (folder ? 2 : 25))).padding(.trailing, 10)
        .background(shelf.selection.contains(node.id) ? (model.active == side ? LXRStyle.accent.opacity(0.30) : Color.secondary.opacity(0.18)) : Color.clear)
        .overlay(RoundedRectangle(cornerRadius: 4).stroke(model.hover == node.id ? LXRStyle.accent : (shelf.highlight == node.id ? Color.secondary : .clear)).allowsHitTesting(false))
        .contentShape(Rectangle())
        .shelfRegion(side, .row(node.id))
        .simultaneousGesture(DragGesture(minimumDistance: 5, coordinateSpace: .named("PresetPanes"))
            .onChanged { value in
                guard !model.dragCancelled else { return }
                if !model.pointerDrag {
                    let current = model.sides[side].selection
                    model.pointerDrag = true
                    let ids = node.isPresetRoot ? Set(node.children.map(\.id)) : (current.contains(node.id) ? current : [node.id])
                    beginDrag(side, ids: ids)
                    model.preview.nodes = node.isPresetRoot ? [node] : model.dragNodes
                }
                model.preview.point = value.location
                track(value.location, from: side, release: false)
            }
            .onEnded { value in track(value.location, from: side, release: true) })
        .onDrop(of: [.plainText], delegate: ShelfDrop(model: model, side: side, node: node, hover: { inside in
            let atRoot = !node.isPresetRoot && model.dropDestination(over: node) == nil
            model.hover = inside && !atRoot ? node.id : nil
            model.rootHover = inside && atRoot ? side : nil
            if inside && !model.draggingFolders && node.item == nil && !node.location {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.45) {
                    if model.hover == node.id { model.sides[side].expanded.insert(node.id) }
                }
            }
        }))
        .overlay(RowMenu { menu in
            let actions = model.actions(for: node, side: side)
            for action in actions {
                menu.add(action.rawValue) {
                    target(node, side)
                    switch action {
                    case .copy: model.copyClipboard(side)
                    case .paste: model.paste(side)
                    case .slot:
                        if let value = input("Destination slot (1–" + String(SoundBank.limit) + ")", String(node.item?.slot ?? 1)), let slot = Int(value) { copy(false, slot: slot) }
                    case .move: copy(true)
                    case .open: model.run { try model.choose(node.id, exact: true) }
                    case .rename: rename()
                    case .folder: newFolder()
                    case .delete: remove()
                    case .finder: NSWorkspace.shared.activateFileViewerSelecting([node.id])
                    }
                }
            }
        })
    }
    private func activate(_ side: Int) {
        model.active = side; focused = side; model.note = ""
    }
    private func pickLocation() {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true; panel.canChooseFiles = true
        panel.prompt = "Open"
        if panel.runModal() == .OK, let url = panel.url { open(url) }
    }
    private func target(_ node: ShelfNode, _ side: Int) {
        activate(side)
        if !model.sides[side].selection.contains(node.id) { model.sides[side].selection = [node.id] }
    }
    private func track(_ point: CGPoint, from side: Int, release: Bool) {
        guard model.pointerDrag, model.dragSide == side else { return }
        let target = 1-side
        let hits = model.regions.filter { $0.side == target && $0.frame.contains(point) }
        let path = hits.contains { $0.kind == .path }
        let inside = path || hits.contains { $0.kind == .viewport }
        let rowID = hits.compactMap { region -> URL? in
            if case let .row(url) = region.kind { return url }
            return nil
        }.first
        let shelf = model.sides[target]
        let row = path ? nil : rowID.flatMap { id in shelf.rows.first { $0.id == id }?.node }
        let dest = model.dropDestination(over: row)
        let allowed = inside && shelf.root != nil && shelf.archive == nil && (rowID == nil || row != nil || path)
        if release {
            let nodes = model.dragNodes
            cancelDrag()
            guard allowed else { model.note = "Transfer cancelled."; return }
            model.run { try model.copyNodes(nodes, from: side, to: dest) }
        } else {
            let hover = allowed ? (row?.isPresetRoot == true ? row?.id : dest?.id) : nil
            if model.hover != hover {
                model.hover = hover
                if let dest, dest.item == nil && !dest.location {
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.45) {
                        if model.hover == dest.id { model.sides[target].expanded.insert(dest.id) }
                    }
                }
            }
            let root = allowed && hover == nil ? target : nil
            if model.rootHover != root { model.rootHover = root }
        }
    }
    private func cancelDrag() {
        model.preview.point = nil; model.preview.nodes = []
        model.pointerDrag = false; model.dragNodes = []; model.drag = []
        model.hover = nil; model.rootHover = nil
    }
    private func beginDrag(_ side: Int, ids: Set<URL>) {
        model.token = UUID().uuidString; model.active = side; model.dragSide = side; model.dragNodes = model.sides[side].chosen(ids); model.drag = model.dragNodes.flatMap(\.leaves)
        model.note = "\(model.dragNodes.count) items · \(model.drag.count) presets · Drag to the opposite panel"
    }
    private func startDrag(_ side: Int, ids: Set<URL>) -> NSItemProvider {
        beginDrag(side, ids: ids)
        return NSItemProvider(object: model.token as NSString)
    }
    private func open(_ url: URL) { model.run { try model.choose(url) } }
    private func search(_ side: Int, _ selected: Bool) {
        do { try model.find(side, selected: selected) } catch { model.note = error.localizedDescription }
    }
    private func copy(_ move: Bool, slot: Int? = nil) {
        let side = model.active, shelf = model.sides[side]
        let other = model.sides[1-side]
        guard canTransfer, !move || model.canWrite(side) && !picked.isEmpty else {
            model.note = "Select presets and a compatible writable destination."
            return
        }
        let target = other.destination
        model.run { try model.copyNodes(shelf.chosen(shelf.selection), from: side, to: target, move: move, slot: slot) }
    }
    private func remove() {
        guard !picked.isEmpty && model.canWrite(model.active) else { return }
        let side = model.active, shelf = model.sides[side]
        model.run {
            try model.deleteSelection(shelf.chosen(shelf.selection), side: side) { title, detail in
                KitConfirmation.ask(title, detail: detail, action: "Move to Trash")
            }
        }
    }
    private func input(_ title: String, _ current: String) -> String? {
        let alert = NSAlert(); alert.messageText = title
        let field = NSTextField(string: current); field.frame.size = NSSize(width: 280, height: 24)
        alert.accessoryView = field; alert.window.initialFirstResponder = field
        alert.addButton(withTitle: "Save"); alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn else { return nil }
        return field.stringValue
    }
    private func newFolder() {
        guard canCreate else { return }
        let side = model.active
        model.run {
            let root = try model.writable(side)
            guard side == 1 else { throw StockKit.Failure("Editor folders follow the hardware layout.") }
            let folder = model.sides[1].selection.count == 1 ? model.sides[1].selection.first! : root
            guard !folder.pathComponents.contains("FKPRESET"), !folder.pathComponents.contains("SAMPLES"), try SoundBank.directoryExists(folder) else { throw StockKit.Failure("Select an external folder outside FKPRESET.") }
            guard let name = input("New folder", ""), validName(name) else { return }
            let created = folder.appendingPathComponent(name, isDirectory: true)
            try model.fm.createDirectory(at: created, withIntermediateDirectories: false)
            model.pendingReveal[side] = created
        }
    }
    private func validName(_ s: String) -> Bool { !s.isEmpty && !s.hasPrefix(".") && !s.contains("/") && !s.contains(":") && !["FKPRESET","SAMPLES","PROJ00","VIRTUALSD"].contains(s.uppercased()) }
    private func rename() {
        guard source.query.isEmpty || source.destination?.item != nil else { return }
        let side = model.active, shelf = model.sides[side]
        model.run {
            guard shelf.selection.count == 1, let url = shelf.selection.first else { return }
            let root = try model.writable(side)
            if let item = shelf.all.first(where: { $0.url == url }) {
                guard let name = input("Rename preset", item.name) else { return }
                let bytes = try ComponentLibrary.encode(item.record, name: name)
                try model.locked(side) {
                    try item.verify()
                    if url.path.hasPrefix(root.appendingPathComponent("FKPRESET").path + "/"), let slot = item.slot {
                        _ = try ComponentLibrary(root: root,id: item.type).put(bytes, bank: item.bank, slot: slot, old: url, previous: item.bytes)
                    } else { try bytes.write(to: url, options: .atomic) }
                }
                audio.refreshManagedPresets()
            } else if side == 1, !url.pathComponents.contains("FKPRESET"), try SoundBank.directoryExists(url),
                      let name = input("Rename folder", url.lastPathComponent), validName(name) {
                try model.fm.moveItem(at: url, to: url.deletingLastPathComponent().appendingPathComponent(name))
            }
        }
    }
}

// Intercept Edit shortcuts before a DAW or the app menu consumes them.
// Text fields keep the native text clipboard and modal alerts retain their keys.
struct ManagerClipboardKeys: NSViewRepresentable {
    let model: ManagerSession
    enum Command { case copy, cut, paste, move, trash, folder, undo, redo, all }
    let action: (Command) -> Void
    final class Holder: NSView {
        var monitor: Any?
        weak var model: ManagerSession?
        var action: ((Command) -> Void)?
        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            stop()
            guard window != nil else { return }
            monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .leftMouseDown]) { [weak self] event in
                guard let self, let window = self.window, window.isKeyWindow, event.window === window,
                      window.attachedSheet == nil, !self.isHiddenOrHasHiddenAncestor else { return event }
                if event.type == .leftMouseDown {
                    self.model?.mouseFlags = event.modifierFlags
                    self.model?.dragCancelled = false
                    self.model?.pointerDrag = false
                    if self.model?.preview.point != nil { self.model?.preview.point = nil }
                    return event
                }
                guard !(window.firstResponder is NSTextView) else { return event }
                let flags = event.modifierFlags.intersection([.command, .option, .control, .shift])
                let key = event.charactersIgnoringModifiers?.lowercased()
                let command: Command
                if self.model?.tab == .kits, flags == [.command, .shift], key == "z" { command = .redo }
                else if flags == [.command, .option], key == "v" { command = .move }
                else if flags == [.command, .shift], key == "n" { command = .folder }
                else if flags == .command {
                    switch key {
                    case "c": command = .copy
                    case "x": command = .cut
                    case "v": command = .paste
                    case "a": command = .all
                    case "z": command = .undo
                    default:
                        guard event.keyCode == 51 || event.keyCode == 117 else { return event }
                        command = .trash
                    }
                } else { return event }
                if !event.isARepeat { self.action?(command) }
                return nil
            }
        }
        func stop() { if let monitor { NSEvent.removeMonitor(monitor); self.monitor = nil } }
    }
    func makeNSView(context: Context) -> Holder { Holder() }
    func updateNSView(_ view: Holder, context: Context) { view.model = model; view.action = action }
    static func dismantleNSView(_ view: Holder, coordinator: ()) { view.stop() }
}

// Build the menu for the clicked row at click time, including pasteboard state.
private struct RowMenu: NSViewRepresentable {
    let build: (Presenter) -> Void
    final class Presenter: NSView {
        var build: ((Presenter) -> Void)?
        private var actions: [() -> Void] = []
        private let popup = NSMenu()
        func add(_ title: String, _ action: @escaping () -> Void) {
            let item = popup.addItem(withTitle: title, action: #selector(invoke(_:)), keyEquivalent: "")
            item.target = self; item.tag = actions.count
            actions.append(action)
        }
        @objc private func invoke(_ item: NSMenuItem) { actions[item.tag]() }
        override func hitTest(_ point: NSPoint) -> NSView? {
            guard let event = NSApp.currentEvent,
                  event.type == .rightMouseDown || (event.type == .leftMouseDown && event.modifierFlags.contains(.control)) else { return nil }
            return super.hitTest(point)
        }
        override func rightMouseDown(with event: NSEvent) { show(event) }
        override func mouseDown(with event: NSEvent) { show(event) }
        private func show(_ event: NSEvent) {
            popup.removeAllItems(); actions.removeAll()
            popup.allowsContextMenuPlugIns = false
            build?(self)
            if popup.numberOfItems > 0 { popup.popUp(positioning: nil, at: convert(event.locationInWindow, from: nil), in: self) }
            actions.removeAll()
        }
    }
    func makeNSView(context: Context) -> Presenter { Presenter() }
    func updateNSView(_ view: Presenter, context: Context) { view.build = build }
}

struct BlankShelfTarget: NSViewRepresentable {
    let model: ManagerSession
    let side: Int
    final class Surface: NSView {
        weak var model: ManagerSession?
        var side = 0
        override var isFlipped: Bool { true }
        override func scrollWheel(with event: NSEvent) {
            if let scroll = enclosingScrollView { scroll.scrollWheel(with: event) } else { super.scrollWheel(with: event) }
        }
        func accepts(_ board: NSPasteboard) -> Bool {
            guard let model, model.dragSide != side, !model.dragNodes.isEmpty,
                  model.sides[side].archive == nil, model.sides[side].root != nil else { return false }
            return board.string(forType: .string) == model.token
        }
        override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation { accepts(sender.draggingPasteboard) ? .copy : [] }
        override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation { draggingEntered(sender) }
        override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
            receive(sender.draggingPasteboard)
        }
        func receive(_ board: NSPasteboard) -> Bool {
            guard accepts(board), let model else { return false }
            let nodes = model.dragNodes, from = model.dragSide
            model.dragNodes = []; model.drag = []; model.hover = nil
            model.run { try model.copyNodes(nodes, from: from, to: nil) }
            return true
        }
        override func mouseDown(with event: NSEvent) { model?.active = side; model?.sides[side].selection = []; model?.note = ""; model?.blankFocus = side }
    }
    func makeNSView(context: Context) -> Surface {
        let view = Surface(); view.registerForDraggedTypes([.string]); return view
    }
    func updateNSView(_ view: Surface, context: Context) { view.model = model; view.side = side }
}
