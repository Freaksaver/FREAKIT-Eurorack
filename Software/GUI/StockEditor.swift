// SPDX-License-Identifier: GPL-3.0-only

import SwiftUI

extension View {
    func lockedForStock(_ locked: Bool) -> some View {
        disabled(locked).opacity(locked ? 0.48 : 1)
    }
}

// Stock and FREAKIT share the panel layout. The stock catalogue controls
// which bytes an editor control can change and which values it can offer.
extension StockKit {
    static let editorControls = Dictionary(uniqueKeysWithValues: controls.map { ($0.id, $0) })

    func editorParameter(_ id: Int, label: String) -> SoundParameter? {
        guard let control = Self.editorControls[id] else { return nil }
        if case .range(let range) = control.kind {
            return SoundParameter(id: id, section: 0, label: label, maximum: range.upperBound,
                                  options: [], minimum: range.lowerBound)
        }
        let choices = control.choices(in: self)
        return SoundParameter(id: id, section: 0, label: label, maximum: choices.last?.0 ?? 0,
                              options: choices.map { $0.1 }, optionValues: choices.map { $0.0 })
    }

    var effectControls: [SoundParameter] {
        let fields: [(Int, String)]
        switch value(Self.fxTypeAddress) {
        case 1: fields = [(237, "Distortion type"), (238, "Drive"), (239, "Color"), (240, "Tone"), (241, "Volume")]
        case 2: fields = [(243, "Ring waveform"), (238, "Frequency")]
        case 3: fields = [(242, "Ratio"), (238, "Attack"), (239, "Decay"), (240, "Threshold"), (241, "Gain")]
        case 4: fields = [(245, "Delay type"), (238, "Time"), (239, "Range"), (240, "Tone"), (241, "Feedback")]
        default: fields = []
        }
        return fields.compactMap { editorParameter($0.0, label: $0.1) }
    }
}

// Keep the original file bytes for offline browsing and for conflict checks.
struct KitFolder {
    struct Entry {
        let url: URL
        let data: Data
        let name: String
        var slot: Int? { VirtualSD.kitSlot(url.lastPathComponent) }
        var title: String { "\(name) · \(url.lastPathComponent)" }
        var shortTitle: String {
            let prefix = slot.map { String(format: "%03d · ", $0) } ?? ""
            return prefix + name.trimmingCharacters(in: .whitespaces)
        }

        init(url: URL, data: Data, displayName: String? = nil) throws {
            let file = try KitFile(data: data, parameterCount: Int(lxr_mac_kit_count()))
            guard file.isSupportedSlot, url.pathExtension.lowercased() != "fkt" || file.embeddedScenes != nil else { throw StockKit.Failure("Unsupported Eurorack kit.") }
            self.url = url
            self.data = data
            name = displayName ?? file.name
        }
    }

    let source: URL
    private(set) var project: StoredProject?
    var local: Bool { project != nil }
    var isProject: Bool { source.lastPathComponent.uppercased() == "PROJ00" }
    var projectTitle: String {
        if let project { return project.name }
        return source.lastPathComponent.uppercased() == "PROJ00"
            ? source.deletingLastPathComponent().lastPathComponent : source.lastPathComponent
    }
    private(set) var entries: [Entry] = []
    private(set) var conflicts: [Int: [String]] = [:]
    private(set) var skipped = 0

    init(_ directory: URL, allowEmpty: Bool = false) throws {
        let fm = FileManager.default
        let keys: [URLResourceKey] = [.isDirectoryKey, .isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey]
        func children(_ url: URL) throws -> [URL] {
            try fm.contentsOfDirectory(at: url, includingPropertiesForKeys: keys, options: .skipsHiddenFiles)
        }
        let root = directory.resolvingSymlinksInPath()
        let files = try children(root)
        source = files.first { $0.lastPathComponent.lowercased() == "proj00" && $0.hasDirectoryPath } ?? root
        guard source.resolvingSymlinksInPath().path == source.path else { throw StockKit.Failure("Choose a project without a linked PROJ00 folder.") }
        project = try LocalProjects.identify(source)
        let contents = source == root ? files : try children(source)
        // The two firmwares can independently create an SND and an FKT in one slot.
        // Reserve that slot even when one of the files cannot be decoded.
        conflicts = KitSaveTarget.grouped(contents.map(\.lastPathComponent)).filter { $0.value.count > 1 }
        if let slot = conflicts.keys.min(), local || !isProject {
            throw StockKit.Failure("Multiple files use kit slot \(slot). Assign a unique number to each file.")
        }
        for file in contents where ["snd", "fkt"].contains(file.pathExtension.lowercased()) && file.lastPathComponent.lowercased() != "tmp.snd" {
            if let slot = VirtualSD.kitSlot(file.lastPathComponent), conflicts[slot] != nil { continue }
            let info = try file.resourceValues(forKeys: Set(keys))
            guard info.isRegularFile == true, info.isSymbolicLink != true, (info.fileSize ?? 0) <= 1_048_576,
                  let entry = try? Entry(url: file, data: Data(contentsOf: file)) else { skipped += 1; continue }
            if isProject && entry.slot == nil { skipped += 1; continue }
            entries.append(entry)
        }
        guard allowEmpty || !entries.isEmpty else { throw StockKit.Failure("No supported Eurorack kits found. Choose an SD card, PROJ00, or a folder of SND or FKT files.") }
        sortEntries()
    }

    private mutating func sortEntries() {
        entries.sort {
            let lhs = $0.slot ?? 128
            let rhs = $1.slot ?? 128
            if lhs != rhs { return lhs < rhs }
            let comparison = $0.name.localizedStandardCompare($1.name)
            return comparison == .orderedSame ? $0.url.path < $1.url.path : comparison == .orderedAscending
        }
    }

    func neighbor(of selection: URL?, offset: Int) -> URL? {
        guard let i = entries.firstIndex(where: { $0.url == selection }) else {
            // A new kit has no position in the list yet.
            return offset < 0 ? entries.last?.url : entries.first?.url
        }
        guard entries.indices.contains(i + offset) else { return nil }
        return entries[i + offset].url
    }

    mutating func record(_ entry: Entry) {
        entries.removeAll { $0.url == entry.url || (entry.slot != nil && $0.slot == entry.slot) }
        entries.append(entry)
        sortEntries()
    }
}

// Shared Kits already participates in library backup and WAV reference tracking.
enum LocalProjects {
    static func identify(_ directory: URL) throws -> StoredProject? {
        let root = try VirtualSD.userRoot().resolvingSymlinksInPath()
        guard directory.path == root.path || directory.path.hasPrefix(root.path + "/") else { return nil }
        let base = directory.deletingLastPathComponent().deletingLastPathComponent()
        guard directory.lastPathComponent.uppercased() == "PROJ00",
              directory.deletingLastPathComponent().lastPathComponent == "sd",
              base.deletingLastPathComponent().path == root.appendingPathComponent("projects").path,
              let match = try VirtualSD.readIndex(at: root).projects.first(where: { $0.id == base.lastPathComponent }) else {
            throw StockKit.Failure("Choose a local project from the list.")
        }
        return match
    }

    static func validate(_ name: String) throws {
        guard (1...8).contains(name.utf8.count), name.utf8.allSatisfy({ (32...126).contains($0) }) else {
            throw StockKit.Failure("Enter 1–8 ASCII characters without accents.")
        }
    }

    // Only copy supported archives. Keep originals intact, including their UUIDs and scenes.
    static func prepare(_ library: VirtualSD) throws -> (StoredProject, Int) {
        try library.withLock {
            try library.reloadIndex()
            var selected = library.index.projects.first { $0.id == library.index.activeID }
            let dir = SharedPresetLibrary(root: library.root).kitsFolder
            var pending: [(UUID, String, Data)] = []
            var seen = library.index.importedKitIDs ?? []
            var skipped = 0
            if try SoundBank.directoryExists(dir) {
                for file in try FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)
                    where file.pathExtension.lowercased() == "lxrpreset" {
                    if let id = UUID(uuidString: file.deletingPathExtension().lastPathComponent), seen.contains(id) { continue }
                    do {
                        let bytes = try SoundBank.safeData(file, limit: 2_097_152)
                        let record = try PropertyListDecoder().decode(StoredKitPreset.self, from: bytes)
                        guard !seen.contains(record.id) else { continue }
                        let kit = try KitFile(data: record.kit, parameterCount: Int(lxr_mac_kit_count()))
                        guard kit.isSupportedSlot else { throw KitFile.Failure.slot }
                        var data = record.kit
                        if !record.scenes.isEmpty {
                            _ = try SceneBank(data: record.scenes)
                            data = try kit.document(scenes: record.scenes)
                        }
                        pending.append((record.id, record.name, data))
                        seen.insert(record.id)
                    } catch { skipped += 1 }
                }
            }
            pending.sort { $0.1.localizedStandardCompare($1.1) == .orderedAscending }
            var number = 1
            for offset in stride(from: 0, to: pending.count, by: 128) {
                var title: String
                repeat {
                    title = number == 1 ? "My Kits" : "My Kits \(number)"
                    number += 1
                } while library.index.projects.contains { $0.name.localizedCaseInsensitiveCompare(title) == .orderedSame }
                let project = try library.addKitProject(title, importing: pending[offset...].prefix(128).map { ($0.0, $0.2) })
                if offset == 0 { selected = project }
            }
            if let selected { return (selected, skipped) }
            return (try library.addKitProject("Project 1"), skipped)
        }
    }
}

struct KitSaveTarget {
    let directory: URL
    let original: KitFolder.Entry?
    let free: [Int]
    let occupied: [Int: [String]]

    static func grouped(_ names: [String]) -> [Int: [String]] {
        var result = [Int: [String]]()
        for name in names {
            if let slot = VirtualSD.kitSlot(name) { result[slot, default: []].append(name) }
        }
        return result
    }

    func occupant(_ slot: Int, in folder: KitFolder) -> KitFolder.Entry? {
        guard let names = occupied[slot], names.count == 1 else { return nil }
        return folder.entries.first { $0.url.lastPathComponent == names[0] }
    }

    init(directory: URL, original: KitFolder.Entry?) throws {
        self.directory = directory.resolvingSymlinksInPath()
        let names = try FileManager.default.contentsOfDirectory(atPath: self.directory.path)
        let used = Self.grouped(names)
        occupied = used
        free = (0..<128).filter { used[$0] == nil }
        if let original, original.url.deletingLastPathComponent().path == self.directory.path,
           names.contains(original.url.lastPathComponent),
           original.slot.map({ used[$0]?.count == 1 }) ?? true {
            self.original = original
        } else {
            self.original = nil
        }
    }

    func write(_ input: Data, replacing: Bool, slot: Int?, filename: String) throws -> KitFolder.Entry {
        let data = try KitFile.projectData(input)
        let stock = KitFile.nativeStock(data) != nil
        guard filename.lowercased().hasSuffix(stock ? ".snd" : ".fkt") else { throw KitFile.Failure.slot }
        return try StockSaveDestination.withDirectoryLock(directory) {
            let latest = try KitSaveTarget(directory: directory, original: original)
            let url: URL
            if replacing {
                guard let existing = latest.original, existing.slot == nil || existing.slot == slot,
                      existing.url.resolvingSymlinksInPath().path == existing.url.path,
                      try existing.url.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true,
                      try Data(contentsOf: existing.url) == existing.data else {
                    throw StockKit.Failure("The original kit changed. Use Save As to keep both versions.")
                }
                let changeFormat = existing.url.pathExtension.lowercased() != (stock ? "snd" : "fkt")
                let renameKit = changeFormat || (slot != nil && !stock && VirtualSD.kitSlot(filename) == slot)
                let keep = slot.map { SDName.keep(existing.url.lastPathComponent, LXR_SD_KIT, $0,
                                                   stored: existing.name, incoming: String(decoding: data.dropFirst(8).prefix(8), as: UTF8.self)) } ?? false
                url = renameKit && (changeFormat || !keep) ? directory.appendingPathComponent(filename) : existing.url
            } else {
                guard VirtualSD.kitSlot(filename) == slot, slot.map(latest.free.contains) ?? true else {
                    throw StockKit.Failure("This slot is no longer available. Choose another slot.")
                }
                url = directory.appendingPathComponent(filename)
            }
            let entry = try KitFolder.Entry(url: url, data: data)
            if replacing, let old = latest.original {
                let moved = old.url.path.caseInsensitiveCompare(url.path) != .orderedSame
                if moved {
                    try data.write(to: url, options: .withoutOverwriting)
                    do {
                        guard try Data(contentsOf: url) == data else { throw StockKit.Failure("Kit verification failed.") }
                        try FileManager.default.removeItem(at: old.url)
                    } catch {
                        try FileManager.default.removeItem(at: url)
                        throw error
                    }
                } else { try data.write(to: url, options: .atomic) }
            } else {
                try data.write(to: url, options: .withoutOverwriting)
            }
            return entry
        }
    }
}

final class DisplayNameFormatter: Formatter {
    let limit: Int
    init(_ limit: Int) { self.limit = limit; super.init() }
    required init?(coder: NSCoder) { return nil }
    override func string(for obj: Any?) -> String? { obj as? String }
    override func getObjectValue(_ obj: AutoreleasingUnsafeMutablePointer<AnyObject?>?, for string: String,
                                 errorDescription error: AutoreleasingUnsafeMutablePointer<NSString?>?) -> Bool {
        obj?.pointee = string as NSString
        return true
    }
    override func isPartialStringValid(_ partialString: String,
        newEditingString newString: AutoreleasingUnsafeMutablePointer<NSString?>?,
        errorDescription error: AutoreleasingUnsafeMutablePointer<NSString?>?) -> Bool {
        partialString.utf8.count <= limit && partialString.utf8.allSatisfy { (32...126).contains($0) }
    }
}

// Keep the preview separate from the open kit. A new PROJ00 is created only on Save.
struct KitProjectDestination {
    let directory: URL
    let folder: KitFolder?
    let listing: KitSaveTarget?

    init(_ selection: URL, create: Bool, current: Bool = false) throws {
        let root = selection.resolvingSymlinksInPath()
        guard try SoundBank.directoryExists(root), root.path != "/",
              !["SAMPLES", "FKPRESET"].contains(root.lastPathComponent.uppercased()) else {
            throw StockKit.Failure("Choose the project folder or the SD card root.")
        }
        let direct = root.lastPathComponent.uppercased() == "PROJ00"
        let project = root.appendingPathComponent("PROJ00", isDirectory: true)
        if create {
            guard !direct, try !SoundBank.directoryExists(project) else {
                throw StockKit.Failure("This project already exists. Open the project instead.")
            }
            let files = try FileManager.default.contentsOfDirectory(atPath: root.path)
            guard !files.contains(where: { $0.uppercased() == "PROJ00" || $0.lowercased().hasSuffix(".snd") || $0.lowercased().hasSuffix(".fkt") }) else {
                throw StockKit.Failure("This folder already contains a project or kits. Choose another folder.")
            }
            directory = project
            folder = nil
            listing = nil
        } else {
            let loaded = try KitFolder(root, allowEmpty: true)
            guard direct || loaded.source.path != root.path || current || !loaded.entries.isEmpty else {
                throw StockKit.Failure("No project here. Choose an existing project folder or card root.")
            }
            guard loaded.source.resolvingSymlinksInPath().path == loaded.source.path else {
                throw StockKit.Failure("Choose a project without a linked PROJ00 folder.")
            }
            directory = loaded.source
            folder = loaded
            listing = try KitSaveTarget(directory: directory, original: nil)
        }
    }

    func save(slot: Int, write: (KitFolder, KitSaveTarget) throws -> Bool) throws -> Bool {
        guard (0..<128).contains(slot) else { throw KitFile.Failure.slot }
        let original = listing.flatMap { target in folder.flatMap { target.occupant(slot, in: $0) } }
        if let listing, original == nil, !listing.free.contains(slot) {
            throw StockKit.Failure("This slot is unavailable.")
        }
        let creating = folder == nil
        guard directory.deletingLastPathComponent().resolvingSymlinksInPath().path == directory.deletingLastPathComponent().path else {
            throw StockKit.Failure("The project path changed. Choose the project again.")
        }
        if creating {
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: false)
        }
        var saved = false
        defer {
            // rmdir only succeeds if the directory we added is still empty.
            if creating && !saved { _ = rmdir(directory.path) }
        }
        let fresh = try KitFolder(directory, allowEmpty: true)
        let target = try KitSaveTarget(directory: directory, original: original)
        guard fresh.source.path == directory.path, target.directory.path == directory.path,
              original == nil ? target.free.contains(slot) : target.original != nil else {
            throw StockKit.Failure("The destination changed. Choose the project again.")
        }
        saved = try write(fresh, target)
        return saved
    }
}

extension KitProjectDestination {
    // The chosen folder is the project itself. Never guess a parent directory.
    static func selected(_ selection: URL) throws -> KitProjectDestination {
        let root = selection.resolvingSymlinksInPath()
        let fm = FileManager.default
        let local = try VirtualSD.userRoot().resolvingSymlinksInPath()
        guard root.path != local.path, !root.path.hasPrefix(local.path + "/") else {
            throw StockKit.Failure("Choose a local project from the list.")
        }
        let direct = root.lastPathComponent.uppercased() == "PROJ00"
        let files = try fm.contentsOfDirectory(at: root, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)
        if direct || files.contains(where: { $0.lastPathComponent.uppercased() == "PROJ00" }) {
            return try KitProjectDestination(root, create: false)
        }
        let protected = [fm.homeDirectoryForCurrentUser] + [FileManager.SearchPathDirectory.desktopDirectory,
            .documentDirectory, .downloadsDirectory].flatMap { fm.urls(for: $0, in: .userDomainMask) }
        guard !protected.contains(where: { $0.resolvingSymlinksInPath().path == root.path }) else {
            throw StockKit.Failure("Select a project folder or use New Folder to create one.")
        }
        return try KitProjectDestination(root, create: true)
    }

    @MainActor static func chooseExternal(exporting: String? = nil, allowLoose: Bool = false) throws -> URL? {
        let dialog = NSOpenPanel()
        dialog.title = exporting.map { "Export Project · " + $0 } ?? "Open External Project"
        dialog.message = "Select a folder, PROJ00 or an SD card. Use New Folder to create a project."
        dialog.canChooseFiles = false
        dialog.canChooseDirectories = true
        dialog.canCreateDirectories = true
        dialog.prompt = "Choose"
        guard dialog.runModal() == .OK, let url = dialog.url else { return nil }
        if allowLoose {
            let folder = try KitFolder(url, allowEmpty: true)
            if !folder.isProject && !folder.entries.isEmpty { return folder.source }
        }
        let target = try selected(url)
        if target.folder == nil {
            let alert = NSAlert()
            alert.messageText = "Create an external project here?"
            alert.informativeText = target.projectRoot.path + "\n\nKits go in PROJ00. Required WAVs go in SAMPLES."
            alert.addButton(withTitle: "Create Project")
            alert.addButton(withTitle: "Cancel")
            guard alert.runModal() == .alertFirstButtonReturn else { return nil }
            let checked = try selected(url)
            guard checked.folder == nil, checked.directory.path == target.directory.path else { throw SoundBank.Issue.changed }
            try FileManager.default.createDirectory(at: target.directory, withIntermediateDirectories: false)
        }
        return target.directory
    }

    var projectRoot: URL {
        directory.lastPathComponent.uppercased() == "PROJ00" ? directory.deletingLastPathComponent() : directory
    }
}

@MainActor
final class KitSaveDialog: NSObject, NSTextFieldDelegate {
    enum Choice {
        case project(String, KitProjectDestination, Int), cancel
    }
    private let panel = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 450, height: 276),
                                styleMask: [.titled], backing: .buffered, defer: false)
    private let field = NSTextField()
    private let destination = NSPopUpButton()
    private let picker = NSPopUpButton()
    private let slotLabel = NSTextField(labelWithString: "Slot")
    private let summary = NSTextField(wrappingLabelWithString: "")
    private let save = NSButton()
    private let audio: DrumAudio
    private let current: URL?
    private var project: KitProjectDestination
    private var choice = Choice.cancel
    private var projects: [StoredProject] = []

    init(audio: DrumAudio, project: KitProjectDestination) {
        self.audio = audio
        self.current = audio.currentFile?.url
        self.project = project
        super.init()
        panel.title = current == nil ? "Save Kit" : "Save Kit As"
        panel.isReleasedWhenClosed = false
        let view = panel.contentView!
        func add(_ control: NSView, _ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) {
            control.frame = NSRect(x: x, y: y, width: w, height: h)
            view.addSubview(control)
        }
        add(NSTextField(labelWithString: "Kit name"), 20, 231, 82, 20)
        field.stringValue = audio.kitName.trimmingCharacters(in: .whitespaces)
        field.placeholderString = "1–8 ASCII characters"
        field.delegate = self
        add(field, 98, 229, 330, 24)
        add(NSTextField(labelWithString: "Project"), 20, 193, 80, 20)
        destination.target = self
        destination.action = #selector(changeDestination)
        add(destination, 95, 188, 336, 30)
        add(slotLabel, 20, 155, 80, 20)
        picker.autoenablesItems = false
        picker.target = self
        picker.action = #selector(validateChoice)
        add(picker, 95, 150, 336, 30)
        summary.font = .systemFont(ofSize: 12)
        summary.textColor = .secondaryLabelColor
        summary.lineBreakMode = .byCharWrapping
        summary.maximumNumberOfLines = 4
        add(summary, 22, 67, 406, 74)
        let cancel = NSButton(title: "Cancel", target: self, action: #selector(closeDialog))
        cancel.keyEquivalent = "\u{1b}"
        save.bezelStyle = .rounded
        save.target = self
        save.action = #selector(closeDialog)
        save.keyEquivalent = "\r"
        add(cancel, 193, 17, 100, 34)
        add(save, 293, 17, 142, 34)
        panel.initialFirstResponder = field
        refresh()
    }

    private func refresh() {
        destination.removeAllItems()
        func option(_ title: String, _ tag: Int) {
            let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
            item.tag = tag
            destination.menu?.addItem(item)
        }
        if let local = project.folder?.project {
            projects = audio.localProjects
            for (i, item) in projects.enumerated() { option(item.name, i) }
            destination.menu?.addItem(.separator())
            option("New Local Project…", -2)
            destination.selectItem(withTag: projects.firstIndex(of: local) ?? -1)
        } else {
            option("External · " + project.projectRoot.lastPathComponent, 0)
            destination.isEnabled = false
        }
        picker.removeAllItems()
        if let listing = project.listing {
            let first = listing.free.first
            if first == nil {
                picker.addItem(withTitle: "Project full · Choose a slot to replace")
                picker.lastItem?.tag = -1
            }
            for number in 0..<128 {
                let free = listing.free.contains(number)
                let old = project.folder.flatMap { listing.occupant(number, in: $0) }
                let locked = old != nil && old?.url == current
                let label = free ? (number == first ? "First free slot" : "Empty")
                    : locked ? "Current kit" : old.map { "Replace · " + $0.name } ?? "Unavailable"
                picker.addItem(withTitle: String(format: "%03d · %@", number, label))
                picker.lastItem?.tag = number
                picker.lastItem?.isEnabled = !locked && (free || old != nil)
            }
            picker.selectItem(withTag: first ?? -1)
        }
        validateChoice()
    }

    @objc private func changeDestination() {
        guard project.folder?.local == true, let tag = destination.selectedItem?.tag else { return }
        defer { refresh() }
        do {
            if tag == -2 {
                let name = field.stringValue.trimmingCharacters(in: .whitespaces)
                try LocalProjects.validate(name)
                guard let created = try audio.createLocalProject() else { return }
                let target = try KitProjectDestination(created.source, create: false)
                guard target.listing?.free.contains(0) == true else { throw SoundBank.Issue.changed }
                choice = .project(name, target, 0)
                NSApp.stopModal()
                return
            }
            guard projects.indices.contains(tag) else { return }
            let folder = try audio.localFolder(projects[tag])
            project = try KitProjectDestination(folder.source, create: false)
        } catch { NSAlert(error: error).runModal() }
    }

    func controlTextDidChange(_ obj: Notification) { validateChoice() }

    @objc private func validateChoice() {
        save.title = "Save"
        guard let item = picker.selectedItem, item.tag >= 0, item.isEnabled else {
            save.isEnabled = false
            summary.stringValue = "No free slots. Select a kit to replace."
            return
        }
        save.isEnabled = true
        let local = project.folder?.local == true
        if let old = project.folder.flatMap({ project.listing?.occupant(item.tag, in: $0) }) {
            save.title = "Replace…"
            summary.stringValue = "Replace “\(old.name)”?"
        } else {
            summary.stringValue = local ? "Local project · \(project.listing?.free.count ?? 0) of 128 slots free" : "External project · Required WAVs included"
        }
        if !local { summary.stringValue += "\n" + project.directory.path }
        summary.toolTip = summary.stringValue
    }

    @objc private func closeDialog(_ sender: NSButton) {
        if sender === save {
            let name = field.stringValue.trimmingCharacters(in: .whitespaces)
            do { try LocalProjects.validate(name) }
            catch {
                summary.stringValue = error.localizedDescription
                field.selectText(nil)
                return
            }
            guard let item = picker.selectedItem, item.tag >= 0, item.isEnabled else { return }
            choice = .project(name, project, item.tag)
        }
        NSApp.stopModal()
    }

    func run() -> Choice {
        panel.center()
        defer { panel.orderOut(nil) }
        RunLoop.main.perform(inModes: [.modalPanel]) { self.field.selectText(nil) }
        NSApp.runModal(for: panel)
        return choice
    }
}

// Keep both choices visible even when the file path wraps or the system
// makes a destructive NSAlert button transparent.
@MainActor
final class KitConfirmation: NSPanel {
    private final class Choice: NSButton {
        override func draw(_ dirtyRect: NSRect) {
            let fill = tag == 1 ? NSColor(srgbRed: 0.72, green: 0.13, blue: 0.12, alpha: 1) :
                                  NSColor(srgbRed: 0.18, green: 0.32, blue: 0.58, alpha: 1)
            (isHighlighted ? fill.blended(withFraction: 0.23, of: .black) ?? fill : fill).setFill()
            NSBezierPath(roundedRect: bounds, xRadius: 9, yRadius: 9).fill()
            let label = NSAttributedString(string: title, attributes: [
                .foregroundColor: NSColor.white, .font: NSFont.systemFont(ofSize: 14, weight: .semibold)
            ])
            let size = label.size()
            label.draw(at: NSPoint(x: (bounds.width - size.width) / 2, y: (bounds.height - size.height) / 2))
        }
    }

    override func cancelOperation(_ sender: Any?) { NSApp.stopModal(withCode: .cancel) }
    @objc private func answer(_ button: NSButton) { NSApp.stopModal(withCode: button.tag == 1 ? .OK : .cancel) }

    static func ask(_ title: String, detail: String, action: String = "Replace") -> Bool {
        let width: CGFloat = 340
        let heading = NSTextField(wrappingLabelWithString: title)
        heading.font = .systemFont(ofSize: 17, weight: .bold)
        let text = NSTextField(wrappingLabelWithString: detail)
        text.font = .systemFont(ofSize: 13)
        for label in [heading, text] {
            label.preferredMaxLayoutWidth = width
            label.lineBreakMode = .byWordWrapping
            label.frame.size = label.cell!.cellSize(forBounds: NSRect(x: 0, y: 0, width: width, height: 1000))
            label.frame.size.width = width
            label.frame.size.height = min(ceil(label.frame.height) + 4, 260)
        }
        let height = 120 + heading.frame.height + text.frame.height
        let panel = KitConfirmation(contentRect: NSRect(x: 0, y: 0, width: width + 48, height: height),
                                    styleMask: [.titled, .fullSizeContentView], backing: .buffered, defer: false)
        panel.title = title
        panel.titleVisibility = .hidden
        panel.titlebarAppearsTransparent = true
        panel.isReleasedWhenClosed = false
        panel.isMovableByWindowBackground = true
        heading.setFrameOrigin(NSPoint(x: 24, y: 94 + text.frame.height))
        text.setFrameOrigin(NSPoint(x: 24, y: 80))
        panel.contentView?.addSubview(heading)
        panel.contentView?.addSubview(text)
        for (index, label) in ["Cancel", action].enumerated() {
            let button = Choice(frame: NSRect(x: 24 + index * 176, y: 22, width: 164, height: 36))
            button.title = label
            button.tag = index
            button.isBordered = false
            button.target = panel
            button.action = #selector(answer(_:))
            panel.contentView?.addSubview(button)
            if index == 0 {
                button.keyEquivalent = "\r"
                panel.defaultButtonCell = button.cell as? NSButtonCell
                panel.initialFirstResponder = button
            }
        }
        panel.center()
        defer { panel.orderOut(nil) }
        return NSApp.runModal(for: panel) == .OK
    }
}
