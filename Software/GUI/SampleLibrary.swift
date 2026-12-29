import SwiftUI
import AVFoundation
import CryptoKit

// Hardware and host sessions share the same 8.3 key. Absolute paths are private
// to this Mac, never accepted from an imported library or written to an export.
struct SampleLibrary {
    static let instrument = "lxr.instrument.av-sample"
    static let limit = 128 * 1024 * 1024
    let root: URL
    var folder: URL { root.appendingPathComponent("SAMPLES") }
    var links: URL { root.appendingPathComponent(".sample-links") }
    private let fm = FileManager.default
    init(_ root: URL) { self.root = root }
    static func base(_ directory: URL) -> URL {
        if directory.lastPathComponent.uppercased() == "PROJ00" { return directory.deletingLastPathComponent() }
        var dir = directory
        for _ in 0..<4 {
            if dir.lastPathComponent.uppercased() == "FKPRESET" { return dir.deletingLastPathComponent() }
            dir.deleteLastPathComponent()
        }
        return directory
    }
    static func files(_ dir: URL) throws -> [URL] {
        guard try SoundBank.directoryExists(dir) else { return [] }
        return try FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: [.fileSizeKey], options: .skipsHiddenFiles)
    }
    func local(_ name: String) throws -> URL? {
        guard av_sample_valid_name(name) != 0 else { throw SoundBank.Issue.invalid }
        let matches = try Self.files(folder).filter { $0.lastPathComponent.caseInsensitiveCompare(name) == .orderedSame }
        guard matches.count < 2 else { throw StockKit.Failure("Ambiguous WAV: " + name) }
        return matches.first
    }
    func link(_ name: String) throws -> URL? {
        guard av_sample_valid_name(name) != 0 else { throw SoundBank.Issue.invalid }
        let file = links.appendingPathComponent(name.uppercased())
        guard try SoundBank.directoryExists(links), fm.fileExists(atPath: file.path) else { return nil }
        let bytes = try SoundBank.safeData(file, limit: Int(PATH_MAX)-1)
        if bytes.isEmpty { return nil } // Retired alias. Older DAW sessions may still reference its name.
        guard let path = String(data: bytes, encoding: .utf8), path.hasPrefix("/"), !path.utf8.contains(0),
              path.lowercased().hasSuffix(".wav") else { throw SoundBank.Issue.invalid }
        return URL(fileURLWithPath: path)
    }
    func resolve(_ name: String, external: Bool = false) throws -> URL {
        if let file = try local(name) { return file }
        if external, let file = try link(name), fm.fileExists(atPath: file.path) { return file }
        throw StockKit.Failure("Missing sample: " + name + ". Check SAMPLES or use Find Missing in Library Manager.")
    }
    func setLink(_ name: String, file: URL, replace: Bool) throws {
        guard av_sample_valid_name(name) != 0, file.pathExtension.lowercased() == "wav",
              file.path.utf8.count < Int(PATH_MAX), try local(name) == nil else { throw SoundBank.Issue.invalid }
        if try !SoundBank.directoryExists(links) { try fm.createDirectory(at: links, withIntermediateDirectories: true) }
        let url = links.appendingPathComponent(name.uppercased())
        let retired = (try? SoundBank.safeData(url, limit: 0).isEmpty) == true
        try Data(file.path.utf8).write(to: url, options: replace || retired ? .atomic : .withoutOverwriting)
    }
    func removeUnused(active: Set<String>) throws {
        for item in try rows(active: active) where !item.owned && item.file != nil && item.count == 0 && !active.contains(item.id) {
            // Clear the path but keep the identifier reserved so old projects cannot play a different sound.
            try Data().write(to: links.appendingPathComponent(item.id), options: .atomic)
        }
    }
    static func shortName(_ stem: String, occupied: Set<String>) throws -> String {
        let clean = stem.uppercased().filter { $0.isASCII && ($0.isLetter || $0.isNumber || "_-~".contains($0)) }
        let base = clean.isEmpty ? "SAMPLE" : clean
        for i in 0...9999 {
            let suffix = i == 0 ? "" : "~\(i)"
            let key = String(base.prefix(8 - suffix.count)) + suffix + ".WAV"
            if !occupied.contains(key) { return key }
        }
        throw StockKit.Failure("No free sample name.")
    }
    func load(_ file: URL, apply: (String) throws -> Void) throws {
        let file = file.resolvingSymlinksInPath()
        guard file.pathExtension.lowercased() == "wav" else { throw SoundBank.Issue.invalid }
        let attrs = try file.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey])
        guard attrs.isRegularFile == true, (attrs.fileSize ?? Int.max) <= Self.limit else { throw SoundBank.Issue.invalid }
        let keys = try Self.files(links).map { $0.lastPathComponent.uppercased() }
        let owned = try Self.files(folder)
        if file.deletingLastPathComponent().path == folder.path || Self.onCard(file) {
            let plan = SampleTransfer(root, privateLibrary: true)
            let key = try plan.add(file, preferred: file.lastPathComponent)
            try plan.install { try apply(key) }
            return
        }
        for key in keys where av_sample_valid_name(key) != 0 {
            if try link(key)?.path == file.path, try local(key) == nil { return try apply(key) }
        }
        let name = try Self.shortName(file.deletingPathExtension().lastPathComponent,
                                      occupied: Set(keys + owned.map { $0.lastPathComponent.uppercased() }))
        try setLink(name, file: file, replace: false)
        do { try apply(name) }
        catch { try? fm.removeItem(at: links.appendingPathComponent(name)); throw error }
    }
    static func onCard(_ file: URL) -> Bool {
        let volume = try? file.resourceValues(forKeys: [.volumeURLKey, .volumeIsRemovableKey])
        guard let root = volume?.volume else { return false }
        return volume?.volumeIsRemovable == true || (root.path != "/" && ["FKPRESET","PROJ00"].contains {
            FileManager.default.fileExists(atPath: root.appendingPathComponent($0).path)
        })
    }

    static func voices(_ kit: KitFile) -> [Int:String] {
        var result = [Int:String]()
        let bytes = kit.parameters
        for voice in 0..<6 {
            var name = [CChar](repeating: 0, count: Int(ASP_ROOT_LENGTH))
            if av_sample_kit_name(bytes, UInt32(voice), &name) != 0 { result[voice] = String(cString: name).uppercased() }
        }
        return result
    }
    static func component(_ data: Data, map: (String) throws -> String) throws -> Data {
        var p = LxrComponentPreset()
        guard lxr_component_decode(&p, Array(data), UInt32(data.count)) != 0 else { throw SoundBank.Issue.invalid }
        guard ComponentLibrary.identifier(p) == instrument else { return data }
        let end = Int(p.count), start = end - Int(ASP_ROOT_LENGTH)
        guard start >= 0, end <= MemoryLayout.size(ofValue: p.values) else { throw SoundBank.Issue.invalid }
        let name = withUnsafeBytes(of: p.values) { String(decoding: $0[start..<end].prefix { $0 != 0 }, as: UTF8.self) }
        guard !name.isEmpty else { return data }
        guard av_sample_valid_name(name) != 0 else { throw SoundBank.Issue.invalid }
        let next = try map(name.uppercased())
        guard next != name.uppercased() else { return data }
        guard av_sample_valid_name(next) != 0 else { throw SoundBank.Issue.invalid }
        withUnsafeMutableBytes(of: &p.values) { buf in
            for i in start..<end { buf[i] = 0 }
            buf[start..<end].copyBytes(from: next.utf8)
        }
        var bytes = [UInt8](repeating: 0, count: Int(LXR_COMPONENT_WIRE_SIZE))
        guard lxr_component_encode(&bytes, &p) != 0 else { throw SoundBank.Issue.invalid }
        return Data(bytes)
    }
}

// Plan names before asking about preset conflicts. Verify sources again at
// commit and never overwrite another WAV, including when a file appeared meanwhile.
final class SampleTransfer {
    let target: SampleLibrary
    private let privateLibrary: Bool
    private var reserved: Set<String>?
    private var files = [String: URL]()
    private var pending = [String: (URL, SHA256.Digest)]()
    private var reused = [String: SHA256.Digest]()
    var count: Int { pending.count }
    private(set) var sourceNames = Set<String>()
    init(_ destination: URL, privateLibrary: Bool = false) {
        target = SampleLibrary(destination)
        self.privateLibrary = privateLibrary
    }
    func add(_ file: URL, preferred: String, exact: Bool = false) throws -> String {
        if reserved == nil {
            let existing = try SampleLibrary.files(target.folder)
            reserved = []
            for entry in existing {
                let key = entry.lastPathComponent.uppercased()
                guard reserved!.insert(key).inserted else { throw StockKit.Failure("Ambiguous WAV: " + key) }
                if av_sample_valid_name(key) != 0 { files[key] = entry }
            }
            if privateLibrary {
                reserved!.formUnion(try SampleLibrary.files(target.links).map { $0.lastPathComponent.uppercased() })
            }
        }
        let bytes = try SoundBank.safeData(file, limit: SampleLibrary.limit)
        let hash = SHA256.hash(data: bytes)
        let name = preferred.uppercased()
        if !exact, let entry = pending.first(where: { $0.value.1 == hash }) { return entry.key }
        for key in exact ? [name] : [name] + files.keys.sorted() {
            guard let url = files[key], (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) == bytes.count,
                  (try? SoundBank.safeData(url, limit: bytes.count)) == bytes else { continue }
            reused[key] = hash
            return key
        }
        let key: String
        if exact {
            guard av_sample_valid_name(name) != 0, files[name] == nil, pending[name] == nil else { throw SoundBank.Issue.changed }
            key = name
        } else {
            key = try SampleLibrary.shortName((name as NSString).deletingPathExtension, occupied: reserved!)
        }
        pending[key] = (file, hash)
        reserved!.insert(key)
        return key
    }
    func mapped(_ name: String, from source: URL, external: Bool = false) throws -> String {
        sourceNames.insert(name.uppercased())
        return try add(SampleLibrary(source).resolve(name, external: external), preferred: name)
    }
    func preset(_ data: Data, from source: URL, external: Bool = false) throws -> Data {
        try SampleLibrary.component(data) { try mapped($0, from: source, external: external) }
    }
    func bank(_ bank: SoundBank, from source: URL, external: Bool = false) throws -> SoundBank {
        var result = bank
        let id = SampleLibrary.instrument
        for (slot, bytes) in bank.sounds[id] ?? [:] {
            result.sounds[id]?[slot] = try preset(bytes, from: source, external: external)
        }
        return result
    }
    func kit(_ kit: KitFile, from source: URL, external: Bool = false, allowLocal: Bool = false) throws -> KitFile {
        var result = kit
        var bytes = kit.parameters
        for (voice, name) in SampleLibrary.voices(kit) {
            if allowLocal, try SampleLibrary(source).local(name) == nil { continue }
            let key = try mapped(name, from: source, external: external)
            guard key != name else { continue }
            guard av_sample_set_name(&bytes, UInt32(voice), key) != 0 else { throw SoundBank.Issue.invalid }
            result.assignRack(bytes)
        }
        return result
    }
    func importKits(in directory: URL, from source: URL) throws {
        for file in try SampleLibrary.files(directory) where VirtualSD.kitSlot(file.lastPathComponent) != nil {
            let original = try KitFile(data: Data(contentsOf: file), parameterCount: Int(lxr_mac_kit_count()))
            let mapped = try kit(original, from: source)
            if mapped.data != original.data {
                let payload = try original.embeddedScenes.map { try mapped.document(scenes: $0) } ?? mapped.data
                try payload.write(to: file, options: .atomic)
            }
        }
    }
    func install<T>(_ operation: () throws -> T) throws -> T {
        let fm = FileManager.default
        var created = [URL: SHA256.Digest]()
        do {
            if !pending.isEmpty, try !SoundBank.directoryExists(target.folder) {
                try fm.createDirectory(at: target.folder, withIntermediateDirectories: true)
            }
            for (key, hash) in reused {
                let url = try target.resolve(key)
                guard SHA256.hash(data: try SoundBank.safeData(url, limit: SampleLibrary.limit)) == hash else { throw SoundBank.Issue.changed }
            }
            for (key, entry) in pending {
                let data = try SoundBank.safeData(entry.0, limit: SampleLibrary.limit)
                guard SHA256.hash(data: data) == entry.1, try target.local(key) == nil else { throw SoundBank.Issue.changed }
                if privateLibrary, try target.link(key) != nil { throw SoundBank.Issue.changed }
                let url = target.folder.appendingPathComponent(key)
                try data.write(to: url, options: .withoutOverwriting)
                created[url] = entry.1
                guard try SoundBank.safeData(url, limit: data.count) == data else { throw SoundBank.Issue.changed }
            }
            return try operation()
        } catch {
            for (url, hash) in created {
                if let data = try? SoundBank.safeData(url, limit: SampleLibrary.limit), SHA256.hash(data: data) == hash {
                    try? fm.removeItem(at: url)
                }
            }
            throw error
        }
    }
}

extension SampleLibrary {
    private var kitIndex: URL { root.appendingPathComponent(".sample-kits.plist") }
    private func savedPaths() throws -> Set<String> {
        guard fm.fileExists(atPath: kitIndex.path) else { return [] }
        return try PropertyListDecoder().decode(Set<String>.self, from: SoundBank.safeData(kitIndex, limit: 16_777_216))
    }
    func knows(_ file: URL) throws -> Bool { try savedPaths().contains(file.path) }
    func remember(_ file: URL) throws {
        try LibraryTransaction.withLock(root: root) {
            var paths = try savedPaths()
            if paths.insert(file.path).inserted {
                try PropertyListEncoder().encode(paths).write(to: kitIndex, options: .atomic)
            }
        }
    }
    func usage() throws -> [String:Int] {
        try references(external: false).mapValues { $0.count }
    }
    private func references(external: Bool, skipped: ((String) -> Void)? = nil) throws -> [String:[String]] {
        var result = [String:[String]]()
        func scan(_ name: String, data: () throws -> Data) throws {
            do {
                for key in try KitFile.sampleReferences(in: data()) { result[key, default: []].append(name) }
            } catch {
                guard let skipped else { throw error }
                skipped(name)
            }
        }
        let bank = ComponentLibrary(root: root, id: Self.instrument)
        for letter in ComponentLibrary.banks {
            do {
                for (slot, url) in try bank.slots(letter).sorted(by: { $0.key < $1.key }) {
                    do {
                        let item = try ManagedPreset(url, bank: letter)
                        if let key = item.wav { result[key.uppercased(), default: []].append("\(item.name) · \(letter) / \(slot)") }
                    } catch {
                        guard let skipped else { throw error }
                        skipped(url.lastPathComponent)
                    }
                }
            } catch {
                guard let skipped else { throw error }
                skipped(letter)
            }
        }
        if external {
            for file in try Self.files(root.appendingPathComponent("PROJ00")) where VirtualSD.kitSlot(file.lastPathComponent) != nil {
                try scan(file.lastPathComponent) { try SoundBank.safeData(file, limit: 1_048_576) }
            }
        } else {
            let library = SharedPresetLibrary(root: root)
            for entry in try library.kits() {
                try scan(entry.name) {
                    if entry.legacy { return try SoundBank.safeData(entry.url, limit: 1_048_576) }
                    return try library.loadKit(entry).kit
                }
            }
            for path in try savedPaths() where fm.fileExists(atPath: path) {
                let url = URL(fileURLWithPath: path)
                try scan(url.lastPathComponent) { try SoundBank.safeData(url, limit: 1_048_576) }
            }
        }
        return result
    }
    func collect(_ keys: Set<String>) throws -> Int {
        let plan = SampleTransfer(root)
        var collected = [String]()
        for key in keys.sorted() {
            if try local(key) != nil { continue }
            _ = try plan.add(resolve(key, external: true), preferred: key, exact: true)
            collected.append(key)
        }
        try plan.install {}
        for key in collected { try fm.removeItem(at: links.appendingPathComponent(key)) }
        return collected.count
    }
    struct Row: Identifiable {
        let id: String
        let file: URL?
        let owned: Bool
        let missing: Bool
        let uses: [String]
        var count: Int { uses.count }
    }
    func rows(active: Set<String>, external: Bool = false, skipped: ((String) -> Void)? = nil) throws -> [Row] {
        let used = try references(external: external, skipped: skipped)
        var keys = Set(used.keys).union(active)
        let dir = external && root.lastPathComponent.uppercased() == "SAMPLES" ? root : folder
        let localFiles = try Self.files(dir).filter { $0.pathExtension.lowercased() == "wav" }
        let byName = Dictionary(grouping: localFiles) { $0.lastPathComponent.uppercased() }
        keys.formUnion(byName.keys)
        if !external {
            for file in try Self.files(links) where av_sample_valid_name(file.lastPathComponent) != 0 {
                if try file.resourceValues(forKeys: [.fileSizeKey]).fileSize != 0 { keys.insert(file.lastPathComponent.uppercased()) }
            }
        }
        return try keys.sorted().map { key in
            guard (byName[key]?.count ?? 0) <= 1 else { throw StockKit.Failure("Ambiguous WAV: " + key) }
            let owned = byName[key]?.first
            let file = external ? owned : try owned ?? link(key)
            return Row(id: key, file: file, owned: owned != nil,
                       missing: file.map { !fm.isReadableFile(atPath: $0.path) } ?? true, uses: used[key] ?? [])
        }
    }
}

extension DrumAudio {
    func collectAllSamples() {
        guard KitConfirmation.ask("Collect all samples?", detail: "Copy external WAVs used by saved sound presets and known kits into SAMPLES. They will play from the library afterwards. Originals are unchanged.", action: "Collect") else { return }
        do {
            let library = SampleLibrary(try VirtualSD.userRoot())
            let count = try LibraryTransaction.withLock(root: library.root) {
                try library.collect(Set(library.usage().keys))
            }
            let alert = NSAlert()
            alert.messageText = "Collect All Samples"
            alert.informativeText = "\(count) external WAV files copied to SAMPLES for saved kits and sound presets. Originals are unchanged."
            alert.runModal()
            objectWillChange.send()
        } catch { NSAlert(error: error).runModal() }
    }
}

struct SampleManager: View {
    @ObservedObject var audio: DrumAudio
    let externalRoot: URL?
    let autoplay: Bool
    private final class StateModel: ObservableObject {
        @Published var external = UserDefaults.standard.bool(forKey: "sampleManagerExternal")
        @Published var searching = false
        var searchTask: Task<Void, Never>?
        @Published var rows = [SampleLibrary.Row]()
        @Published var selection: String?
        var player: AVAudioPlayer?
        @Published var note = ""
    }
    @StateObject private var model = StateModel()
    private var row: SampleLibrary.Row? { model.rows.first { $0.id == model.selection } }
    private func run(_ action: (SampleLibrary) throws -> Void) {
        model.player?.stop()
        do {
            var skipped = [String]()
            if model.external {
                guard let externalRoot else {
                    model.rows = []
                    model.selection = nil
                    model.note = ""
                    return
                }
                guard try SoundBank.directoryExists(externalRoot) else {
                    throw StockKit.Failure("Location unavailable. Choose a folder with Location…")
                }
                model.rows = try SampleLibrary(externalRoot).rows(active: [], external: true) { skipped.append($0) }
            } else {
                let lib = SampleLibrary(try VirtualSD.userRoot())
                try LibraryTransaction.withLock(root: lib.root) {
                    try action(lib)
                    model.rows = try lib.rows(active: audio.activeSamples) { skipped.append($0) }
                }
            }
            model.note = skipped.isEmpty ? "" : "Skipped unreadable items: " + skipped.joined(separator: ", ")
            audio.objectWillChange.send()
        } catch { model.note = error.localizedDescription }
    }
    private func refresh() {
        model.rows = []
        model.selection = nil
        run { _ in }
    }
    private func play() {
        model.player?.stop()
        guard let row, !row.missing, let file = row.file else { return }
        do {
            let player = try AVAudioPlayer(contentsOf: file)
            player.volume = 0.65
            model.player = player
            player.play()
        } catch { model.note = error.localizedDescription }
    }

    nonisolated static func matches(in folder: URL, names: Set<String>) throws -> [URL] {
        let keys: [URLResourceKey] = [.isRegularFileKey, .isSymbolicLinkKey]
        var incomplete = false
        guard let files = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: keys,
            options: [.skipsHiddenFiles, .skipsPackageDescendants], errorHandler: { _,_ in incomplete = true; return true })
            else { throw StockKit.Failure("Cannot read the selected folder.") }
        var found = [URL]()
        for case let file as URL in files {
            try Task.checkCancellation()
            guard names.contains(file.lastPathComponent.lowercased()) else { continue }
            let info = try file.resourceValues(forKeys: Set(keys))
            if info.isRegularFile == true && info.isSymbolicLink != true { found.append(file) }
        }
        if incomplete && found.isEmpty { throw StockKit.Failure("No match in readable folders. Check folder permissions or use Locate.") }
        return found.sorted { $0.path < $1.path }
    }

    private func findMissing() {
        guard let row, row.missing, !model.external else { return }
        let name = row.file?.lastPathComponent ?? row.id
        model.player?.stop()
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.prompt = "Search"
        panel.message = "Search this folder and its subfolders for " + name
        guard panel.runModal() == .OK, let folder = panel.url else { return }
        model.searching = true
        model.searchTask = Task { @MainActor in
            defer { model.searching = false; model.searchTask = nil }
            let worker = Task.detached(priority: .userInitiated) {
                try Self.matches(in: folder, names: [name.lowercased(), row.id.lowercased()])
            }
            do {
                let found = try await withTaskCancellationHandler(operation: { try await worker.value }, onCancel: { worker.cancel() })
                guard !Task.isCancelled, !model.external, model.selection == row.id else { return }
                guard !found.isEmpty else { model.note = "No matching WAV found. Use Locate to select a renamed file."; return }
                let alert = NSAlert()
                alert.messageText = "Relink " + row.id + "?"
                let picker = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 480, height: 26), pullsDown: false)
                if found.count == 1 { alert.informativeText = found[0].path }
                else {
                    alert.informativeText = "Select the correct file from \(found.count) matches."
                    picker.addItems(withTitles: found.map(\.path))
                    alert.accessoryView = picker
                }
                alert.addButton(withTitle: "Relink")
                alert.addButton(withTitle: "Cancel")
                if alert.runModal() == .alertFirstButtonReturn {
                    relink(row, to: found[found.count == 1 ? 0 : picker.indexOfSelectedItem])
                }
            } catch { if !Task.isCancelled { model.note = error.localizedDescription } }
        }
    }

    private func locate() {
        guard let row, let file = SampleBrowser().choose(row.file?.deletingLastPathComponent() ?? FileManager.default.homeDirectoryForCurrentUser) else { return }
        relink(row, to: file)
    }
    private func relink(_ row: SampleLibrary.Row, to file: URL) {
        run { lib in
            let file = file.resolvingSymlinksInPath()
            let audioFile = try AVAudioFile(forReading: file)
            let format = audioFile.fileFormat
            guard [44100,48000].contains(format.sampleRate), (1...2).contains(format.channelCount),
                  [16,24,32].contains(format.streamDescription.pointee.mBitsPerChannel),
                  audioFile.length > 0 else { throw StockKit.Failure("Unsupported WAV format.") }
            _ = try SoundBank.safeData(file, limit: SampleLibrary.limit)
            guard try lib.link(row.id) == row.file else { throw SoundBank.Issue.changed }
            try lib.setLink(row.id, file: file, replace: row.file != nil)
            do {
                try audio.reloadSample(row.id)
                if SampleLibrary.onCard(file) { _ = try lib.collect([row.id]) }
            } catch {
                if let old = row.file { try lib.setLink(row.id, file: old, replace: true) }
                else { try? FileManager.default.removeItem(at: lib.links.appendingPathComponent(row.id)) }
                throw error
            }
        }
    }
    private func removeUnused() {
        guard KitConfirmation.ask("Remove unused external links?", detail: "Only saved library presets, known kits and this working kit can be checked. Other DAW projects and loose kits may need Locate afterwards. No WAV files will be deleted.", action: "Remove Links") else { return }
        run { lib in
            try lib.removeUnused(active: audio.activeSamples)
        }
    }
    var body: some View {
        VStack(alignment: .leading) {
            HStack {
                Picker("Source", selection: $model.external) {
                    Text("EDITOR LIBRARY").tag(false)
                    Text("EXTERNAL").tag(true)
                }.pickerStyle(.segmented).labelsHidden().frame(width: 260)
                Text(model.external ? externalRoot?.path ?? "No location selected" : "Local copies and linked originals")
                    .foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
                Spacer()
                if !model.external {
                    Button("Collect All Samples…") {
                        model.player?.stop()
                        audio.collectAllSamples()
                        refresh()
                    }.disabled(model.searching)
                }
                Text("\(model.rows.count) WAV")
                Button { refresh() } label: { Image(systemName: "arrow.clockwise") }.help("Refresh samples")
            }
            Table(model.rows, selection: $model.selection) {
                TableColumn("Sample") { Text($0.id).monospaced().lineLimit(1) }.width(122)
                TableColumn("Status") { item in
                    Text(item.missing ? "Missing" : model.external ? "External" : item.owned ? "In library" : "Linked")
                        .foregroundStyle(item.missing ? Color.orange : item.owned ? Color.secondary : Color.blue)
                }.width(70)
                TableColumn("Used by") { item in
                    Text(item.uses.isEmpty ? "—" : item.uses.joined(separator: ", "))
                        .lineLimit(1).help(item.uses.joined(separator: "\n"))
                }.width(min: 95, ideal: 150)
                TableColumn("Uses") { Text(String($0.count)) }.width(34)
                TableColumn("Location") { item in
                    Text(item.file?.path ?? "—").lineLimit(1).truncationMode(.middle).help(item.file?.path ?? "")
                }
            }
            HStack {
                Button("Preview") { play() }.disabled(row?.missing != false)
                Button("Stop") { model.player?.stop() }
                Button("Show in Finder") { if let file = row?.file { NSWorkspace.shared.activateFileViewerSelecting([file]) } }.disabled(row?.missing != false)
                if !model.external {
                if model.searching {
                    Button("Cancel Search") { model.searchTask?.cancel() }
                } else if row?.missing == true {
                    Button("Find Missing…") { findMissing() }
                    Button("Locate…") { locate() }
                }
                if row?.missing != true {
                Button("Collect Sample") { if let selection = model.selection { run { _ = try $0.collect([selection]) } } }
                    .disabled(row?.missing != false || row?.owned != false)
                }
                Spacer()
                Button("Remove Unused…") { removeUnused() }
                }
            }
            let externalHint = externalRoot == nil ? "Choose an external folder or SD card using Location…" : "External files are shown read-only. Transfer presets from PRESETS."
            Text(model.note.isEmpty ? (model.external ? externalHint : "Linked files play from their original location. Uses exclude DAW projects.") : model.note)
                .lineLimit(2).help(model.note)
                .font(.callout).foregroundStyle(model.note.isEmpty ? Color.secondary : Color.orange)
        }
        .onAppear { refresh() }
        .onChange(of: model.external) { _, value in
            UserDefaults.standard.set(value, forKey: "sampleManagerExternal")
            refresh()
        }
        .onChange(of: externalRoot) { _, url in
            if url != nil && !model.external { model.external = true } else { refresh() }
        }
        .onChange(of: model.selection) { _,_ in
            model.searchTask?.cancel()
            if autoplay { play() } else { model.player?.stop() }
        }
        .onChange(of: autoplay) { _, enabled in
            if enabled { play() } else { model.player?.stop() }
        }
        .onDisappear { model.searchTask?.cancel(); model.player?.stop() }
    }
}
