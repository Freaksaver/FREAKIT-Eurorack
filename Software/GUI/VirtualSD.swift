import Foundation
import Darwin

enum LibraryTransaction {
    static func withLock<T>(root: URL, _ body: () throws -> T) throws -> T {
        let parent = root.resolvingSymlinksInPath().deletingLastPathComponent()
        let path = parent.appendingPathComponent("library.transaction.lock").path
        let thread = Thread.current.threadDictionary
        if thread[path] != nil { return try body() }
        try FileManager.default.createDirectory(at: parent, withIntermediateDirectories: true)
        let descriptor = Darwin.open(path, O_CREAT | O_RDWR, 0o600)
        guard descriptor >= 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        defer { Darwin.close(descriptor) }
        guard flock(descriptor, LOCK_EX | LOCK_NB) == 0 else {
            if errno == EWOULDBLOCK {
                throw VirtualSD.Failure.message("Another instance is updating the library. Try again.")
            }
            throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO)
        }
        thread[path] = true
        defer { thread.removeObject(forKey: path) }
        return try body()
    }
}

struct StoredProject: Codable, Identifiable, Equatable {
    let id: String
    var name: String
}
struct StoredSound: Codable, Identifiable, Equatable {
    let id: UUID
    let engine: Int
    let name: String
    // Keys identify parameters within the engine, independent of the voice slot.
    let parameters: [String: UInt8]
}
struct StoredKitPreset: Codable {
    let id: UUID
    let name: String
    let kit: Data
    let scenes: Data
}
struct StoredSceneBankPreset: Codable {
    let id: UUID
    let name: String
    let scenes: Data
}

struct ModuleRequirement: Codable, Hashable {
    let kind: String
    let id: String
    let version: Int
}

struct ModuleManifest: Codable {
    let version: Int
    let modules: [ModuleRequirement]

    init(modules: [ModuleRequirement], version: Int = 1) {
        self.version = version
        self.modules = modules
    }

    func write(in directory: URL) throws {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try encoder.encode(self).write(to: directory.appendingPathComponent("lxr-modules.json"), options: .atomic)
    }
}

struct SharedPresetLibrary {
    struct KitEntry {
        let name: String
        let url: URL
        let legacy: Bool
    }

    let root: URL
    private let fm = FileManager.default
    private var soundsFile: URL { root.appendingPathComponent("sounds.plist") }
    var kitsFolder: URL { root.appendingPathComponent("Shared Kits", isDirectory: true) }

    var soundRevision: Date? {
        try? soundsFile.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate
    }

    func sounds() throws -> [StoredSound] {
        try LibraryTransaction.withLock(root: root) {
            guard fm.fileExists(atPath: soundsFile.path) else { return [] }
            return try read([StoredSound].self, from: soundsFile)
        }
    }

    func saveSound(_ sound: StoredSound, replacing previous: StoredSound?) throws {
        try LibraryTransaction.withLock(root: root) {
            try fm.createDirectory(at: root, withIntermediateDirectories: true)
            var entries = try sounds()
            let index = entries.firstIndex { $0.engine == sound.engine && $0.name.caseInsensitiveCompare(sound.name) == .orderedSame }
            guard index.map({ entries[$0] }) == previous else {
                throw VirtualSD.Failure.message("Another instance changed this sound. Choose a name and try saving again.")
            }
            if let index { entries[index] = sound }
            else { entries.append(sound) }
            try write(entries, to: soundsFile)
        }
    }

    func saveKit(_ preset: StoredKitPreset) throws {
        try LibraryTransaction.withLock(root: root) {
            try fm.createDirectory(at: kitsFolder, withIntermediateDirectories: true)
            let target = kitsFolder.appendingPathComponent(preset.id.uuidString + ".lxrpreset")
            guard !fm.fileExists(atPath: target.path) else {
                throw VirtualSD.Failure.message("A kit preset with this identifier already exists.")
            }
            try write(preset, to: target)
        }
    }
    func kits() throws -> [KitEntry] {
        try LibraryTransaction.withLock(root: root) {
            var entries: [KitEntry] = []
            if fm.fileExists(atPath: kitsFolder.path) {
                let keys: Set<URLResourceKey> = [.isRegularFileKey, .contentModificationDateKey]
                for file in try fm.contentsOfDirectory(at: kitsFolder, includingPropertiesForKeys: Array(keys)) {
                    guard file.pathExtension == "lxrpreset",
                          let values = try? file.resourceValues(forKeys: keys),
                          values.isRegularFile == true,
                          let preset = try? read(StoredKitPreset.self, from: file) else { continue }
                    let timestamp = values.contentModificationDate?.formatted(date: .numeric, time: .shortened)
                    entries.append(KitEntry(name: [preset.name, timestamp].compactMap { $0 }.joined(separator: " · "),
                                            url: file, legacy: false))
                }
            }
            let indexFile = root.appendingPathComponent("library.plist")
            if fm.fileExists(atPath: indexFile.path),
               let index = try? read(VirtualSD.Index.self, from: indexFile), index.version == 1 {
                for project in index.projects where UUID(uuidString: project.id) != nil {
                    let sd = root.appendingPathComponent("projects/\(project.id)/sd", isDirectory: true)
                    guard let folder = try? contents(sd).first(where: {
                        $0.lastPathComponent.caseInsensitiveCompare("proj00") == .orderedSame
                    }), let files = try? contents(folder) else { continue }
                    for file in files where VirtualSD.kitSlot(file.lastPathComponent) != nil {
                        guard (try? file.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true else { continue }
                        entries.append(KitEntry(name: "\(project.name) · \(file.deletingPathExtension().lastPathComponent)",
                                                url: file, legacy: true))
                    }
                }
            }
            return entries.sorted {
                if $0.legacy != $1.legacy { return !$0.legacy }
                return $0.name.localizedStandardCompare($1.name) == .orderedAscending
            }
        }
    }

    func loadKit(_ entry: KitEntry) throws -> StoredKitPreset {
        try LibraryTransaction.withLock(root: root) {
            if !entry.legacy { return try read(StoredKitPreset.self, from: entry.url) }
            let kit = try KitFile(data: Data(contentsOf: entry.url), parameterCount: Int(lxr_mac_kit_count()))
            return StoredKitPreset(id: UUID(), name: entry.name, kit: kit.data, scenes: kit.embeddedScenes ?? Data())
        }
    }

    private func contents(_ folder: URL) throws -> [URL] {
        try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.isRegularFileKey], options: .skipsHiddenFiles)
    }

    private func read<T: Decodable>(_ type: T.Type, from file: URL) throws -> T {
        try PropertyListDecoder().decode(type, from: Data(contentsOf: file))
    }

    private func write<T: Encodable>(_ value: T, to file: URL) throws {
        let encoder = PropertyListEncoder()
        encoder.outputFormat = .binary
        try encoder.encode(value).write(to: file, options: .atomic)
    }
}

struct WorkSession: Codable {
    var slot = 0
    var selected = 0
    var panel = 0
    var performOpen: Bool?
    var openHat = false
    var velocity = 127.0
    var monitor = 0.65
}

/// A project is one independent virtual Eurorack SD card. The firmware itself
/// always boots proj00; no desktop .prj, song or pattern format is synthesized.
final class VirtualSD {
    struct Index: Codable {
        var version = 1
        var activeID: String
        var projects: [StoredProject]
        var importedKitIDs: Set<UUID>?
    }
    struct KitSlotSnapshot: Equatable {
        let kit: Data?
        let scenes: Data?
        var path: String?
    }
    enum Failure: LocalizedError {
        case message(String)
        var errorDescription: String? { if case .message(let text) = self { return text }; return nil }
    }
    let root: URL
    let defaultKit: KitFile
    let defaultGlobals: Data
    let ownsStandaloneSession: Bool
    private(set) var index: Index
    private var lockFD: Int32 = -1
    private let fm = FileManager.default

    init(root: URL, defaultKit: KitFile, defaultGlobals: Data, ownsStandaloneSession: Bool = true, createProjectIfMissing: Bool = true) throws {
        self.root = root
        self.defaultKit = defaultKit; self.defaultGlobals = defaultGlobals
        self.ownsStandaloneSession = ownsStandaloneSession
        index = Index(activeID: "", projects: [])
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        if ownsStandaloneSession {
            let path = root.deletingLastPathComponent().appendingPathComponent("standalone-session.lock").path
            let fd = Darwin.open(path, O_CREAT | O_RDWR, 0o600)
            guard fd >= 0 else { throw Failure.message("Could not open the Standalone working-state lock.") }
            guard flock(fd, LOCK_EX | LOCK_NB) == 0 else {
                Darwin.close(fd)
                throw Failure.message("Another Standalone instance has the working session open.")
            }
            lockFD = fd
        }
        do {
            try withLock {
                if fm.fileExists(atPath: root.appendingPathComponent("library.plist").path) {
                    try reloadIndex()
                } else if createProjectIfMissing {
                    _ = try addProject(name: "LXR 1")
                }
            }
        } catch {
            if lockFD >= 0 { Darwin.close(lockFD); lockFD = -1 }
            throw error
        }
    }
    deinit { if lockFD >= 0 { flock(lockFD, LOCK_UN); Darwin.close(lockFD) } }
    func withLock<T>(_ body: () throws -> T) throws -> T {
        try LibraryTransaction.withLock(root: root, body)
    }
    static func readIndex(at directory: URL) throws -> Index {
        let file = directory.appendingPathComponent("library.plist")
        if !FileManager.default.fileExists(atPath: file.path),
           !FileManager.default.fileExists(atPath: directory.appendingPathComponent("projects").path) {
            return Index(activeID: "", projects: [])
        }
        let loaded = try PropertyListDecoder().decode(Index.self, from: Data(contentsOf: file))
        guard loaded.version == 1, !loaded.projects.isEmpty,
              Set(loaded.projects.map(\.id)).count == loaded.projects.count,
              loaded.projects.allSatisfy({ UUID(uuidString: $0.id) != nil }),
              loaded.projects.contains(where: { $0.id == loaded.activeID }) else {
            throw Failure.message("The Virtual SD index is invalid. The original data is available for recovery.")
        }
        return loaded
    }
    func reloadIndex() throws {
        try withLock { index = try Self.readIndex(at: root) }
    }
    private func write<T: Encodable>(_ value: T, to url: URL) throws {
        let encoder = PropertyListEncoder(); encoder.outputFormat = .binary
        try encoder.encode(value).write(to: url, options: .atomic)
    }
    private func writeIndex(_ next: Index) throws {
        try write(next, to: root.appendingPathComponent("library.plist")); index = next
    }
    static func userRoot() throws -> URL {
        let support = try FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask,
                                                  appropriateFor: nil, create: true)
        let root = support.appendingPathComponent("Freaksaver/LXR Eurorack/VirtualSD", isDirectory: true)
        try ensureLocalExport(root)
        return root
    }
    func projectRoot(_ id: String) -> URL {
        root.appendingPathComponent("projects", isDirectory: true).appendingPathComponent(id, isDirectory: true)
    }
    // Lock the project root, separate from the PROJ00 lock used for individual kit saves.
    // Editors share the lock. Trash and library restore require exclusive access.
    func projectLock(_ project: StoredProject, exclusive: Bool = false) throws -> FileHandle {
        guard UUID(uuidString: project.id) != nil else { throw SoundBank.Issue.changed }
        return try withLock { try lockDirectory(projectRoot(project.id), exclusive: exclusive) }
    }
    private func lockDirectory(_ url: URL, exclusive: Bool) throws -> FileHandle {
        guard url.resolvingSymlinksInPath().path == url.path else { throw SoundBank.Issue.changed }
        let fd = Darwin.open(url.path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
        guard fd >= 0 else { throw SoundBank.Issue.changed }
        guard flock(fd, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) == 0 else {
            Darwin.close(fd)
            throw Failure.message("This project is in use. Close it in the other editor first.")
        }
        return FileHandle(fileDescriptor: fd, closeOnDealloc: true)
    }

    func trashProject(_ project: StoredProject, protecting openID: String?) throws {
        try withLock {
            try reloadIndex()
            guard project.id != openID, index.projects.contains(project) else { throw SoundBank.Issue.changed }
            guard index.projects.count > 1 else { throw Failure.message("Keep at least one local project.") }
            let folder = projectRoot(project.id)
            try Self.ensureLocalExport(folder)
            let lock = try projectLock(project, exclusive: true)
            defer { try? lock.close() }
            let previous = index
            var next = previous
            next.projects.removeAll { $0.id == project.id }
            if next.activeID == project.id { next.activeID = next.projects[0].id }
            try writeIndex(next)
            do {
                try fm.trashItem(at: folder, resultingItemURL: nil)
            } catch {
                try writeIndex(previous)
                throw error
            }
        }
    }

    func sdRoot(_ id: String) -> URL { projectRoot(id).appendingPathComponent("sd", isDirectory: true) }
    private func named(_ name: String, in folder: URL) throws -> URL? {
        guard fm.fileExists(atPath: folder.path) else { return nil }
        return try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil).first { $0.lastPathComponent.lowercased() == name.lowercased() }
    }
    func kitFolder(_ id: String) throws -> URL {
        guard let folder = try named("proj00", in: sdRoot(id)) else { throw Failure.message("The Virtual SD is missing its proj00 folder.") }
        return folder
    }
    private func addProject(name: String, stagedSD: URL? = nil) throws -> StoredProject {
        let project = StoredProject(id: UUID().uuidString, name: name)
        let base = projectRoot(project.id)
        try fm.createDirectory(at: base, withIntermediateDirectories: true)
        do {
            if let stagedSD { try fm.moveItem(at: stagedSD, to: sdRoot(project.id)) }
            else {
                let folder = sdRoot(project.id).appendingPathComponent("proj00", isDirectory: true)
                try fm.createDirectory(at: folder, withIntermediateDirectories: true)
                try defaultKit.document(scenes: SceneBank().encode()).write(to: folder.appendingPathComponent(try defaultKit.filename(slot: 0)), options: .atomic)
                try defaultGlobals.write(to: folder.appendingPathComponent("glo.cfg"), options: .atomic)
                try Data([0]).write(to: sdRoot(project.id).appendingPathComponent("state.idx"), options: .atomic)
            }
            var next = index
            next.projects.append(project)
            if ownsStandaloneSession || next.activeID.isEmpty { next.activeID = project.id }
            try writeIndex(next)
            return project
        } catch { try? fm.removeItem(at: base); throw error }
    }
    @discardableResult func createProject(name: String) throws -> StoredProject {
        try withLock {
            try reloadIndex()
            return try addProject(name: name)
        }
    }
    // Empty banks and one-time imports use the same checked index as library backups.
    func addKitProject(_ name: String, importing items: [(UUID, Data)] = []) throws -> StoredProject {
        try withLock {
            try reloadIndex()
            let title = name.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !title.isEmpty, items.count <= 128,
                  !index.projects.contains(where: { $0.name.localizedCaseInsensitiveCompare(title) == .orderedSame }) else {
                throw Failure.message("Choose a unique project name.")
            }
            let project = StoredProject(id: UUID().uuidString, name: title)
            let folder = sdRoot(project.id).appendingPathComponent("PROJ00", isDirectory: true)
            let parent = projectRoot(project.id).deletingLastPathComponent()
            let createParent = !fm.fileExists(atPath: parent.path)
            guard parent.resolvingSymlinksInPath().path == parent.path,
                  !fm.fileExists(atPath: projectRoot(project.id).path) else { throw Failure.message("Invalid project folder.") }
            do {
                try fm.createDirectory(at: folder, withIntermediateDirectories: true)
                var next = index
                for (slot, item) in items.enumerated() {
                    let kit = try KitFile(data: item.1, parameterCount: defaultKit.parameterCount)
                    let leaf = try kit.filename(slot: slot, stock: KitFile.nativeStock(item.1) != nil)
                    let output = folder.appendingPathComponent(leaf)
                    guard kit.isSupportedSlot, Self.kitSlot(leaf) == slot else { throw KitFile.Failure.slot }
                    try KitFile.projectData(item.1).write(to: output, options: .withoutOverwriting)
                    guard try Data(contentsOf: output) == item.1 else { throw Failure.message("Kit verification failed.") }
                }
                if !items.isEmpty { next.importedKitIDs = (next.importedKitIDs ?? []).union(items.map { $0.0 }) }
                next.projects.append(project)
                if next.activeID.isEmpty { next.activeID = project.id }
                try writeIndex(next)
                return project
            } catch {
                try? fm.removeItem(at: projectRoot(project.id))
                if createParent { _ = rmdir(parent.path) }
                throw error
            }
        }
    }

    func activate(_ id: String) throws {
        guard ownsStandaloneSession else { return }
        try withLock {
            try reloadIndex()
            guard index.projects.contains(where: { $0.id == id }) else { throw Failure.message("The project could not be found.") }
            _ = try kitFolder(id)
            var next = index; next.activeID = id; try writeIndex(next)
        }
    }
    static func kitSlot(_ filename: String) -> Int? {
        SDName.slot(filename, LXR_SD_KIT)
    }
    func kitFiles(_ id: String) throws -> [Int: URL] {
        try withLock {
            let folder = try kitFolder(id)
            var files: [Int: URL] = [:]
            for file in try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.isRegularFileKey]) {
                guard let slot = Self.kitSlot(file.lastPathComponent) else { continue }
                guard try file.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true else {
                    throw Failure.message("Kit slot \(slot) does not contain a regular file.")
                }
                guard files[slot] == nil else { throw Failure.message("The project has multiple kits for slot \(slot). Assign each kit a unique slot before importing.") }
                files[slot] = file
            }
            return files
        }
    }
    func loadKit(_ id: String, slot: Int) throws -> KitFile {
        try withLock {
            guard (0...127).contains(slot) else { throw Failure.message("The kit slot must be between 0 and 127.") }
            guard let file = try kitFiles(id)[slot] else { return defaultKit }
            return try KitFile(data: Data(contentsOf: file), parameterCount: defaultKit.parameterCount)
        }
    }
    func snapshot(_ id: String, slot: Int) throws -> KitSlotSnapshot {
        try withLock {
            let file = try kitFiles(id)[slot]
            guard let file else { return KitSlotSnapshot(kit: nil, scenes: nil) }
            let bytes = try Data(contentsOf: file)
            let kit = try KitFile(data: bytes, parameterCount: defaultKit.parameterCount)
            guard kit.isSupportedSlot else { throw Failure.message("Invalid kit file.") }
            return KitSlotSnapshot(kit: bytes, scenes: kit.embeddedScenes, path: file.path)
        }
    }

    private func stageDirectory(_ folder: URL, update: (URL) throws -> Void) throws {
        let stage = folder.deletingLastPathComponent().appendingPathComponent(".lxr-kits-" + UUID().uuidString)
        defer { try? fm.removeItem(at: stage) }
        try fm.copyItem(at: folder, to: stage)
        try update(stage)
        guard renameatx_np(AT_FDCWD, folder.path, AT_FDCWD, stage.path, UInt32(RENAME_SWAP)) == 0 else {
            throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO)
        }
    }
    private func storeKit(in folder: URL, slot: Int, kit: KitFile, sceneData: Data) throws {
        let files = try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
        let old = files.first { Self.kitSlot($0.lastPathComponent) == slot }
        let filename: String
        if let old, SDName.keep(old.lastPathComponent, LXR_SD_KIT, slot,
                                stored: try KitFile(data: Data(contentsOf: old), parameterCount: kit.parameterCount).name,
                                incoming: kit.name) {
            filename = old.lastPathComponent
        } else {
            filename = try kit.filename(slot: slot)
        }
        let target = try named(filename, in: folder) ?? folder.appendingPathComponent(filename)
        let bytes = try kit.document(scenes: sceneData)
        try bytes.write(to: target, options: .atomic)
        guard try Data(contentsOf: target) == bytes else { throw Failure.message("Kit verification failed.") }
        if let old, old != target { try fm.removeItem(at: old) }
    }
    func saveKit(_ id: String, slot: Int, kit: KitFile, sceneData: Data,
                 expecting previous: KitSlotSnapshot? = nil) throws {
        try withLock {
            if let previous, try snapshot(id, slot: slot) != previous {
                throw Failure.message("Another instance changed this kit slot. Review it and try saving again.")
            }
            let folder = try kitFolder(id)
            let old = try kitFiles(id)[slot]
            if let old, !(try Data(contentsOf: old)).starts(with: "FK01".utf8) {
                let backups = projectRoot(id).appendingPathComponent("Original Kits", isDirectory: true)
                try fm.createDirectory(at: backups, withIntermediateDirectories: true)
                let backup = backups.appendingPathComponent(UUID().uuidString+"-"+old.lastPathComponent)
                try fm.copyItem(at: old, to: backup)
            }
            try stageDirectory(folder) { try storeKit(in: $0, slot: slot, kit: kit, sceneData: sceneData) }
        }
    }
    func session(_ id: String) throws -> WorkSession {
        try withLock {
            var state = WorkSession()
            if let file = try named("state.idx", in: sdRoot(id)), let byte = try Data(contentsOf: file).first,
               byte < 128 { state.slot = Int(byte) }
            return state
        }
    }
    func globals(_ id: String) throws -> Data {
        try withLock { try globals(in: kitFolder(id)) }
    }
    private func globals(in folder: URL) throws -> Data {
        if let file = try named("glo.cfg", in: folder) { return try Data(contentsOf: file) }
        return defaultGlobals
    }
    func saveGlobals(_ data: Data, _ id: String) throws {
        try withLock {
            let folder = try kitFolder(id)
            let file = try named("glo.cfg", in: folder) ?? folder.appendingPathComponent("glo.cfg")
            try data.write(to: file, options: .atomic)
        }
    }
    private func writeIfDifferent(_ data: Data, to url: URL) throws {
        if (try? Data(contentsOf: url)) != data { try data.write(to: url, options: .atomic) }
    }
    func checkpoint(_ id: String, state: WorkSession) throws {
        try withLock {
            guard ownsStandaloneSession else { return }
            let file = try named("state.idx", in: sdRoot(id)) ?? sdRoot(id).appendingPathComponent("state.idx")
            try writeIfDifferent(Data([UInt8(state.slot)]), to: file)
        }
    }
    private func copyTree(_ source: URL, to target: URL) throws {
        let info = try source.resourceValues(forKeys: [.isSymbolicLinkKey, .isDirectoryKey, .isRegularFileKey])
        guard info.isSymbolicLink != true else { throw Failure.message("The import contains the symbolic link ‘\(source.lastPathComponent)’.") }
        if info.isDirectory == true {
            try fm.createDirectory(at: target, withIntermediateDirectories: true)
            for child in try fm.contentsOfDirectory(at: source, includingPropertiesForKeys: nil) where !child.lastPathComponent.hasPrefix(".") {
                try copyTree(child, to: target.appendingPathComponent(child.lastPathComponent))
            }
        } else if info.isRegularFile == true { try fm.copyItem(at: source, to: target) }
        else { throw Failure.message("The import contains an unsupported file type.") }
    }
    @discardableResult func importProject(from source: URL, name: String) throws -> StoredProject {
        let sourceFolder: URL
        let sourceRoot: URL
        if source.lastPathComponent.lowercased() == "proj00" {
            sourceFolder = source; sourceRoot = source.deletingLastPathComponent()
        } else if let folder = try named("proj00", in: source) {
            sourceFolder = folder; sourceRoot = source
        } else { throw Failure.message("Select the root of the Eurorack SD card or its proj00 folder. Desktop .prj projects are unsupported.") }
        let stage = root.deletingLastPathComponent().appendingPathComponent(".lxr-import-"+UUID().uuidString, isDirectory: true)
        try fm.createDirectory(at: stage, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: stage) }
        try copyTree(sourceFolder, to: stage.appendingPathComponent("proj00", isDirectory: true))
        if let last = try named("state.idx", in: sourceRoot) { try copyTree(last, to: stage.appendingPathComponent(last.lastPathComponent)) }
        // Validate before touching the project index or active project.
        let folder = stage.appendingPathComponent("proj00", isDirectory: true)
        var slots = Set<Int>()
        var recognized = false
        for file in try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil) {
            if let slot = Self.kitSlot(file.lastPathComponent) {
                guard slots.insert(slot).inserted else { throw Failure.message("Two kits use slot \(slot).") }
                _ = try KitFile(data: Data(contentsOf: file), parameterCount: defaultKit.parameterCount); recognized = true
            }
            if file.lastPathComponent.lowercased() == "glo.cfg" {
                guard try Data(contentsOf: file).count >= defaultGlobals.count - 4 else { throw Failure.message("glo.cfg is too short to contain the Eurorack firmware’s global settings.") }
                recognized = true
            }
        }
        guard recognized else { throw Failure.message("Select a folder containing Eurorack kits or a glo.cfg file.") }
        return try withLock {
            try reloadIndex()
            let plan = SampleTransfer(root, privateLibrary: true)
            try plan.importKits(in: folder, from: sourceRoot)
            return try plan.install { try addProject(name: name, stagedSD: stage) }
        }
    }
    static func ensureLocalExport(_ url: URL) throws {
        let resolved = url.resolvingSymlinksInPath()
        let info = try? resolved.resourceValues(forKeys: [.volumeIsRemovableKey, .volumeIsEjectableKey])
        if resolved.path == "/Volumes" || resolved.path.hasPrefix("/Volumes/") || info?.volumeIsRemovable == true || info?.volumeIsEjectable == true {
            throw Failure.message("Export to your Mac’s internal drive, then copy the export to the SD card manually.")
        }
    }
    static func libraryArchive(at selection: URL) -> URL? {
        let folder = selection.standardizedFileURL.resolvingSymlinksInPath()
        let root = folder.lastPathComponent == "VirtualSD" ? folder.deletingLastPathComponent() : folder
        if FileManager.default.fileExists(atPath: folder.appendingPathComponent("library-backup.plist").path) { return folder }
        return FileManager.default.fileExists(atPath: root.appendingPathComponent("library-backup.plist").path) ? root : nil
    }

    static func presetSources(at selected: URL, local: URL) throws -> [URL] {
        let folder = selected.standardizedFileURL.resolvingSymlinksInPath()
        if let archive = libraryArchive(at: folder) { return [archive] }
        let direct = try? SoundBank.importFolder(folder, library: local).root
        if let direct, direct.path != folder.path { return [direct] }
        var result = direct.map { [$0] } ?? []
        let fm = FileManager.default
        for child in try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.isDirectoryKey, .isSymbolicLinkKey], options: .skipsHiddenFiles) {
            let info = try child.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
            guard info.isDirectory == true, info.isSymbolicLink != true else { continue }
            if let archive = libraryArchive(at: child) { result.append(archive) }
            else if fm.fileExists(atPath: child.appendingPathComponent("FKPRESET").path),
                    let root = try? SoundBank.importFolder(child, library: local).root { result.append(root) }
        }
        if result.isEmpty { return [try SoundBank.importFolder(folder, library: local).root] }
        return result.sorted { $0.path < $1.path }
    }

    // Work in the private staging tree. Preserve relative WAV names and never
    // rename a conflict silently, since several presets may refer to one file.
    private func mergeWAVs(from source: URL, into target: URL, skipping: Set<String> = [], approve: (URL) -> Bool) throws {
        guard try SoundBank.directoryExists(source) else { return }
        if try !SoundBank.directoryExists(target) {
            try fm.createDirectory(at: target, withIntermediateDirectories: true)
        }
        var seen = Set<String>()
        for item in try fm.contentsOfDirectory(at: source, includingPropertiesForKeys: nil, options: .skipsHiddenFiles) {
            let name = item.lastPathComponent
            let info = try item.resourceValues(forKeys: [.isSymbolicLinkKey, .isDirectoryKey, .isRegularFileKey])
            guard info.isSymbolicLink != true, seen.insert(name.lowercased()).inserted else {
                throw Failure.message("Check duplicate names or symbolic links in SAMPLES: " + name)
            }
            if skipping.contains(name.uppercased()) { continue }
            if target.lastPathComponent == "SAMPLES", av_sample_valid_name(name) != 0,
               fm.fileExists(atPath: SampleLibrary(target.deletingLastPathComponent()).links.appendingPathComponent(name.uppercased()).path) {
                let plan = SampleTransfer(target.deletingLastPathComponent(), privateLibrary: true)
                _ = try plan.add(item, preferred: name)
                try plan.install {}
                continue
            }
            let existing = try named(name, in: target)
            let dest = existing ?? target.appendingPathComponent(name)
            if info.isDirectory == true {
                try mergeWAVs(from: item, into: dest, approve: approve)
            } else if item.pathExtension.lowercased() == "wav" {
                guard info.isRegularFile == true else { throw SoundBank.Issue.invalid }
                if let existing {
                    let attributes = try existing.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey])
                    guard attributes.isRegularFile == true, attributes.isSymbolicLink != true else { throw SoundBank.Issue.invalid }
                    if fm.contentsEqual(atPath: item.path, andPath: existing.path) { continue }
                    guard approve(existing) else { throw Failure.message("Library import cancelled.") }
                    try fm.removeItem(at: existing)
                }
                try fm.copyItem(at: item, to: dest)
            }
        }
    }

#if !LXR_PLUGIN
    private func mergePatterns(from source: URL, into target: URL, approve: (URL) -> Bool) throws {
        guard try SoundBank.directoryExists(source) else { return }
        var names = Set<String>()
        for file in try fm.contentsOfDirectory(at: source, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)
            where file.pathExtension == "fkpattern" {
            let name = file.lastPathComponent
            guard names.insert(name.lowercased()).inserted else { throw SoundBank.Issue.invalid }
            let bytes = try SoundBank.safeData(file, limit: 4096)
            try StandaloneSequencer.validateArchivePattern(bytes)
            try fm.createDirectory(at: target, withIntermediateDirectories: true)
            if let old = try named(name, in: target) {
                if try SoundBank.safeData(old, limit: 4096) == bytes { continue }
                guard approve(old) else { throw Failure.message("Library import cancelled.") }
                try bytes.write(to: old, options: .atomic)
            } else {
                try bytes.write(to: target.appendingPathComponent(name), options: .withoutOverwriting)
            }
        }
    }
#endif

    func backupLibrary(to target: URL, portable: Bool = false) throws {
        if !portable {
            try Self.ensureLocalExport(target)
            try Self.ensureLocalExport(target.deletingLastPathComponent())
        }
        let destination = target.resolvingSymlinksInPath().path
        let source = root.resolvingSymlinksInPath().path
#if !LXR_PLUGIN
        let patterns = root.deletingLastPathComponent().appendingPathComponent("Patterns")
        let patternRoot = patterns.resolvingSymlinksInPath().path
        guard destination != patternRoot, !destination.hasPrefix(patternRoot + "/") else { throw SoundBank.Issue.invalid }
#endif
        let midiRoot = root.deletingLastPathComponent().appendingPathComponent("MIDI Presets").resolvingSymlinksInPath().path
        guard destination != source, !destination.hasPrefix(source + "/"),
              destination != midiRoot, !destination.hasPrefix(midiRoot + "/"),
              !fm.fileExists(atPath: target.path) else {
            throw Failure.message("Choose a new backup folder outside the Virtual SD library.")
        }
        let stage = target.deletingLastPathComponent().appendingPathComponent(".lxr-backup-" + UUID().uuidString)
        defer { try? fm.removeItem(at: stage) }
        try fm.createDirectory(at: stage, withIntermediateDirectories: false)
        try withLock {
            _ = try Self.readIndex(at: root)
            let library = stage.appendingPathComponent("VirtualSD", isDirectory: true)
            try fm.createDirectory(at: library, withIntermediateDirectories: false)
            for name in ["library.plist", "projects", "sounds.plist", "Shared Kits", "Scene Banks", "FKPRESET"] {
                let part = root.appendingPathComponent(name)
                if fm.fileExists(atPath: part.path) {
                    try copyTree(part, to: library.appendingPathComponent(name))
                }
            }
            try mergeWAVs(from: root.appendingPathComponent("SAMPLES"), into: library.appendingPathComponent("SAMPLES")) { _ in false }
            let lib = SampleLibrary(root)
            let plan = SampleTransfer(library)
            for key in try lib.usage().keys where try lib.local(key) == nil {
                _ = try plan.add(lib.resolve(key, external: true), preferred: key, exact: true)
            }
            try plan.install {}
#if !LXR_PLUGIN
            try mergePatterns(from: patterns, into: stage.appendingPathComponent("Patterns")) { _ in false }
#endif
            let midi = root.deletingLastPathComponent().appendingPathComponent("MIDI Presets", isDirectory: true)
            if fm.fileExists(atPath: midi.path) {
                try copyTree(midi, to: stage.appendingPathComponent("MIDI Presets", isDirectory: true))
            }
        }
        try write(["version": 1], to: stage.appendingPathComponent("library-backup.plist"))
        try fm.moveItem(at: stage, to: target)
    }

    @discardableResult
    func restoreLibrary(from backup: URL, openProject: (StoredProject, FileHandle)? = nil, resolve: ResolveSlot? = nil, approve: (URL) -> Bool) throws -> FileHandle? {
        let marker = backup.appendingPathComponent("library-backup.plist")
        let version = try PropertyListDecoder().decode([String: Int].self, from: Data(contentsOf: marker))
        guard version["version"] == 1 else { throw Failure.message("Unsupported LXR library backup version.") }
        let source = backup.appendingPathComponent("VirtualSD", isDirectory: true)
        guard try SoundBank.directoryExists(source) else { throw Failure.message("Missing VirtualSD library folder.") }
        return try restoreContents(source: source, archive: backup, openProject: openProject, resolve: resolve, approve: approve)
    }

    func importPresetFolder(_ selection: URL, resolve: ResolveSlot? = nil, approve: (URL) -> Bool) throws {
        let source = try SoundBank.importFolder(selection, library: root).root
        _ = try restoreContents(source: source, archive: nil, resolve: resolve, approve: approve)
    }

    private func restoreContents(source: URL, archive: URL?, openProject: (StoredProject, FileHandle)? = nil, resolve: ResolveSlot?, approve: (URL) -> Bool) throws -> FileHandle? {
        let incoming = archive == nil ? Index(activeID: "", projects: []) : try Self.readIndex(at: source)
        let parent = root.deletingLastPathComponent()
        let staging = parent.appendingPathComponent(".lxr-restore-" + UUID().uuidString, isDirectory: true)
        let merged = staging.appendingPathComponent("VirtualSD", isDirectory: true)
        let midi = parent.appendingPathComponent("MIDI Presets", isDirectory: true)
        let mergedMidi = staging.appendingPathComponent("MIDI Presets", isDirectory: true)
        let incomingMidi = archive?.appendingPathComponent("MIDI Presets", isDirectory: true)
        var preserveStaging = false
        defer { if !preserveStaging { try? fm.removeItem(at: staging) } }
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        return try withLock {
            var next = try Self.readIndex(at: root)
            let originalProjects = next.projects
            try copyTree(root, to: merged)
            // Preserve only our local registry. Never take paths from the incoming archive.
            for name in [".sample-links", ".sample-kits.plist"] {
                let local = root.appendingPathComponent(name)
                if fm.fileExists(atPath: local.path) { try copyTree(local, to: merged.appendingPathComponent(name)) }
            }
            let samples = SampleTransfer(merged, privateLibrary: true)
            if let ids = incoming.importedKitIDs {
                next.importedKitIDs = (next.importedKitIDs ?? []).union(ids)
            }
            let destinationProjects = merged.appendingPathComponent("projects", isDirectory: true)
            try fm.createDirectory(at: destinationProjects, withIntermediateDirectories: true)
            for project in incoming.projects {
                let existing = source.appendingPathComponent("projects").appendingPathComponent(project.id)
                let id = next.projects.contains(where: { $0.id == project.id }) ? UUID().uuidString : project.id
                let projectFolder = destinationProjects.appendingPathComponent(id)
                try copyTree(existing, to: projectFolder)
                guard let folder = try named("proj00", in: projectFolder.appendingPathComponent("sd")),
                      try SoundBank.directoryExists(folder) else {
                    throw Failure.message("Missing kit folder for “\(project.name)”.")
                }
                try samples.importKits(in: folder, from: source)
                var title = project.name
                var suffix = 2
                while next.projects.contains(where: { $0.name.localizedCaseInsensitiveCompare(title) == .orderedSame }) {
                    title = "\(project.name) (\(suffix))"
                    suffix += 1
                }
                next.projects.append(StoredProject(id: id, name: title))
            }
            if !next.projects.isEmpty {
                if next.activeID.isEmpty { next.activeID = next.projects[0].id }
                try write(next, to: merged.appendingPathComponent("library.plist"))
            } else {
                try fm.removeItem(at: destinationProjects)
            }
            try mergeComponents(from: source, into: merged, samples: samples, resolve: resolve, approve: approve)
            if archive != nil {
                try mergeSounds(from: source, into: merged)
                try mergePresets(StoredKitPreset.self, folder: "Shared Kits", fileExtension: "lxrpreset", from: source, into: merged) {
                    let kit = try KitFile(data: $0.kit, parameterCount: defaultKit.parameterCount)
                    let mapped = try samples.kit(kit, from: source)
                    return StoredKitPreset(id: $1, name: $0.name, kit: mapped.data == kit.data ? $0.kit : mapped.data, scenes: $0.scenes)
                }
                try mergePresets(StoredSceneBankPreset.self, folder: "Scene Banks", fileExtension: "lxrscenes", from: source, into: merged) {
                    StoredSceneBankPreset(id: $1, name: $0.name, scenes: $0.scenes)
                }
            }
            try samples.install {}
            try mergeWAVs(from: source.appendingPathComponent("SAMPLES"), into: merged.appendingPathComponent("SAMPLES"),
                          skipping: samples.sourceNames, approve: approve)
            var exchanges: [(URL, URL)] = []
#if !LXR_PLUGIN
            if let incoming = archive?.appendingPathComponent("Patterns"), try SoundBank.directoryExists(incoming) {
                let live = parent.appendingPathComponent("Patterns")
                let staged = staging.appendingPathComponent("Patterns")
                if try SoundBank.directoryExists(live) { try fm.copyItem(at: live, to: staged) }
                try mergePatterns(from: incoming, into: staged, approve: approve)
                if try SoundBank.directoryExists(staged) { exchanges.append((live, staged)) }
            }
#endif
            if let incomingMidi, try SoundBank.directoryExists(incomingMidi) {
                try fm.createDirectory(at: midi, withIntermediateDirectories: true)
                try copyTree(midi, to: mergedMidi)
                let destination = MidiPresetLibrary(root: mergedMidi)
                for preset in try MidiPresetLibrary(root: incomingMidi).list() {
                    try destination.importPreset(preset)
                }
                exchanges.append((midi, mergedMidi))
            }
            // The directory swap would strand another editor's project lock on the old tree.
            // Check under the library transaction, just before the first live change.
            var replacementLock: FileHandle?
            if archive != nil {
                if let (active, _) = openProject {
                    guard originalProjects.contains(active) else { throw SoundBank.Issue.changed }
                    // Lock the replacement before it becomes visible to other editors.
                    replacementLock = try lockDirectory(destinationProjects.appendingPathComponent(active.id), exclusive: false)
                }
                for project in originalProjects {
                    if let (active, handle) = openProject, project.id == active.id {
                        let fd = handle.fileDescriptor
                        defer { flock(fd, LOCK_SH | LOCK_NB) }
                        guard flock(fd, LOCK_EX | LOCK_NB) == 0 else {
                            throw Failure.message("Close the project in the other editor before restoring.")
                        }
                    } else {
                        try projectLock(project, exclusive: true).close()
                    }
                }
            }
            var completed: [(URL, URL)] = []
            do {
                for (live, staged) in exchanges {
                    try fm.createDirectory(at: live, withIntermediateDirectories: true)
                    try exchange(live, with: staged)
                    completed.append((live, staged))
                }
                try exchange(root, with: merged)
            } catch {
                for (live, staged) in completed.reversed() {
                    do { try exchange(live, with: staged) } catch { preserveStaging = true }
                }
                if preserveStaging {
                    throw Failure.message("Could not finish the restore. Recovery files are available at \(staging.path).")
                }
                throw error
            }
            index = next
            return replacementLock
        }
    }

    enum SlotChoice { case keepBoth, skip, replace, cancel }
    typealias ResolveSlot = (URL, URL, Int?) -> SlotChoice

    private func mergeComponents(from source: URL, into merged: URL, samples: SampleTransfer, resolve: ResolveSlot?, approve: (URL) -> Bool) throws {
        for entry in try ComponentLibrary.inventory(at: source) {
            let bytes = try samples.preset(entry.bytes, from: source)
            var preset = LxrComponentPreset()
            guard lxr_component_decode(&preset, Array(bytes), UInt32(bytes.count)) != 0,
                  let slot = SDName.slot(entry.url.lastPathComponent, LXR_SD_PRESET) else { throw SoundBank.Issue.invalid }
            let id = ComponentLibrary.identifier(preset)
            let dest = ComponentLibrary(root: merged, id: id)
            let owners = try dest.slots(entry.bank)
            var targetSlot = slot
            if let existing = owners[slot] {
                let previous = try SoundBank.safeData(existing, limit: Int(LXR_COMPONENT_WIRE_SIZE))
                if resolve == nil && previous == bytes { continue }
                if let resolve {
                    let reserved = try ComponentLibrary(root: source, id: id).slots(entry.bank)
                    let free = (1...SoundBank.limit).first { owners[$0] == nil && reserved[$0] == nil }
                    switch resolve(existing, entry.url, free) {
                    case .skip: continue
                    case .cancel: throw Failure.message("Import cancelled.")
                    case .keepBoth:
                        guard let free else { throw SoundBank.Issue.full }
                        targetSlot = free
                    case .replace: break
                    }
                } else if !approve(existing) { throw Failure.message("Import cancelled.") }
                if targetSlot == slot {
                    let target = existing.deletingLastPathComponent().appendingPathComponent(entry.url.lastPathComponent)
                    if existing.path != target.path { try fm.removeItem(at: existing) } // private restore stage
                    try bytes.write(to: target, options: .atomic)
                    continue
                }
            }
            let directory = try dest.createBank(entry.bank)
            let leaf = targetSlot == slot ? entry.url.lastPathComponent : try dest.leaf(targetSlot, bytes)
            try bytes.write(to: directory.appendingPathComponent(leaf), options: .withoutOverwriting)
        }
    }

    private func mergeSounds(from source: URL, into target: URL) throws {
        let incoming = source.appendingPathComponent("sounds.plist")
        guard fm.fileExists(atPath: incoming.path) else { return }
        let destination = target.appendingPathComponent("sounds.plist")
        let decoder = PropertyListDecoder()
        var merged = fm.fileExists(atPath: destination.path)
            ? try decoder.decode([StoredSound].self, from: Data(contentsOf: destination)) : []
        for sound in try decoder.decode([StoredSound].self, from: Data(contentsOf: incoming)) {
            guard !merged.contains(sound) else { continue }
            var name = sound.name
            var copy = 1
            while merged.contains(where: { $0.engine == sound.engine && $0.name.caseInsensitiveCompare(name) == .orderedSame }) {
                name = "\(sound.name) (Restored \(copy))"
                copy += 1
            }
            let id = merged.contains(where: { $0.id == sound.id }) ? UUID() : sound.id
            merged.append(StoredSound(id: id, engine: sound.engine, name: name, parameters: sound.parameters))
        }
        try write(merged, to: destination)
    }

    private func mergePresets<T: Codable>(_ type: T.Type, folder: String, fileExtension suffix: String,
                                           from source: URL, into target: URL, copy: (T, UUID) throws -> T) throws {
        let incoming = source.appendingPathComponent(folder, isDirectory: true)
        guard fm.fileExists(atPath: incoming.path) else { return }
        let destination = target.appendingPathComponent(folder, isDirectory: true)
        try fm.createDirectory(at: destination, withIntermediateDirectories: true)
        for file in try fm.contentsOfDirectory(at: incoming, includingPropertiesForKeys: nil)
            where file.pathExtension == suffix && UUID(uuidString: file.deletingPathExtension().lastPathComponent) != nil {
            var payload = try Data(contentsOf: file)
            let value = try PropertyListDecoder().decode(type, from: payload)
            if let original = value as? StoredKitPreset {
                let updated = try copy(value, original.id)
                if (updated as? StoredKitPreset)?.kit != original.kit {
                    payload = try PropertyListEncoder().encode(updated)
                }
            }
            let proposed = destination.appendingPathComponent(file.lastPathComponent)
            if fm.fileExists(atPath: proposed.path) {
                guard try Data(contentsOf: proposed) != payload else { continue }
                let id = UUID()
                try write(copy(value, id), to: destination.appendingPathComponent(id.uuidString + "." + suffix))
            } else {
                try payload.write(to: proposed, options: .atomic)
            }
        }
    }

    private func exchange(_ live: URL, with staged: URL) throws {
        guard renameatx_np(AT_FDCWD, live.path, AT_FDCWD, staged.path, UInt32(RENAME_SWAP)) == 0 else {
            throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO)
        }
    }

    func exportProject(_ id: String, to target: URL,
                       requirements: (KitFile) -> [ModuleRequirement]) throws {
        try Self.ensureLocalExport(target)
        try Self.ensureLocalExport(target.deletingLastPathComponent())
        guard !fm.fileExists(atPath: target.path) else { throw Failure.message("The destination folder already exists. Choose a new location.") }
        let stage = target.deletingLastPathComponent().appendingPathComponent(".lxr-export-"+UUID().uuidString, isDirectory: true)
        defer { try? fm.removeItem(at: stage) }
        try withLock {
            _ = try kitFiles(id)
            try copyTree(sdRoot(id), to: stage)
        }
        guard let folder = try named("proj00", in: stage) else {
            throw Failure.message("The Virtual SD is missing its proj00 folder.")
        }
        let samples = SampleTransfer(stage)
        var modules = Set<ModuleRequirement>()
        for file in try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
            where Self.kitSlot(file.lastPathComponent) != nil {
            let bytes = try Data(contentsOf: file)
            if KitFile.nativeStock(bytes) != nil && file.pathExtension.lowercased() == "snd" { continue }
            let kit = try KitFile(data: bytes, parameterCount: defaultKit.parameterCount)
            let portable = try samples.kit(kit, from: root, external: true)
            modules.formUnion(requirements(kit))
            let bank = try kit.embeddedScenes ?? SceneBank().encode()
            let target = file.pathExtension.lowercased() == "fkt" ? file : file.deletingPathExtension().appendingPathExtension("FKT")
            let document = try portable.document(scenes: bank, hardware: true)
            if target == file { try writeIfDifferent(document, to: file) }
            else {
                try document.write(to: target, options: .withoutOverwriting)
                try fm.removeItem(at: file)
            }
        }
        try samples.install {}
        // Only prune the private export stage. Never touch the source card.
        for file in try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
            where ["tmp.snd", "perf.tmp"].contains(file.lastPathComponent.lowercased()) || file.pathExtension.lowercased() == "lps" {
            try fm.removeItem(at: file)
        }
        try ModuleManifest(modules: modules.sorted { ($0.kind, $0.id, $0.version) < ($1.kind, $1.id, $1.version) }).write(in: stage)
        try fm.moveItem(at: stage, to: target)
    }
}

// The local tree can be copied directly to a FAT32 card. DSP field order,
// validation, stable IDs and CRC come from the firmware codec.
struct ComponentLibrary {
    struct Entry {
        let url: URL
        let bank: String
        let name: String
        let bytes: Data

        func checkedBytes() throws -> Data {
            let raw = try SoundBank.safeData(url, limit: Int(LXR_COMPONENT_WIRE_SIZE))
            guard raw == bytes else { throw SoundBank.Issue.changed }
            return raw
        }
    }

    static func bankLayout(at root: URL) throws -> [String: Set<String>] {
        let presets = root.appendingPathComponent("FKPRESET")
        guard try SoundBank.directoryExists(presets) else { return [:] }
        let folders = try FileManager.default.contentsOfDirectory(at: presets, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)
        var layout: [String: Set<String>] = [:]
        for type in folders.sorted(by: { $0.path < $1.path }) {
            guard try SoundBank.directoryExists(type) else { throw SoundBank.Issue.invalid }
            let bytes = try SoundBank.safeData(type.appendingPathComponent("TYPE.ID"), limit: 128)
            let id = String(decoding: bytes.dropLast(), as: UTF8.self)
            let library = Self(root: root, id: id)
            guard lxr_component_folder(id) != nil, bytes == library.markerBytes,
                  [library.folder.path, library.legacyFolder.path].contains(type.path) else { throw SoundBank.Issue.invalid }
            let names = try FileManager.default.contentsOfDirectory(atPath: type.path)
            guard names.allSatisfy({ $0.hasPrefix(".") || $0 == "TYPE.ID" || banks.contains($0) }) else { throw SoundBank.Issue.invalid }
            layout[id, default: []].formUnion(names.filter { banks.contains($0) })
        }
        return layout
    }

    static func inventory(at root: URL) throws -> [Entry] {
        let layout = try bankLayout(at: root)
        return try layout.keys.sorted().flatMap { id in
            try layout[id]!.sorted().flatMap { try Self(root: root, id: id).entries($0) }
        }
    }

    static func title(_ p: LxrComponentPreset) -> String {
        withUnsafeBytes(of: p.name) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
    }

    func leaf(_ slot: Int, _ data: Data, previous: Data? = nil, file: String? = nil) throws -> String {
        let name = Self.title(try decode(data))
        if let previous, let file,
           SDName.keep(file, LXR_SD_PRESET, slot, stored: Self.title(try decode(previous)), incoming: name) {
            return file
        }
        return try SDName.file(LXR_SD_PRESET, slot, name)
    }

    static let banks = "ABCDEFGH".prefix(Int(LXR_COMPONENT_BANKS)).map(String.init)
    private static let recordSizes = [Int(LXR_COMPONENT_V1_SIZE), Int(LXR_COMPONENT_WIRE_SIZE)]
    let root: URL
    let id: String
    var legacyFolder: URL {
        let hash = id.utf8.reduce(UInt32(2166136261)) { ($0 ^ UInt32($1)) &* 16777619 }
        return root.appendingPathComponent("FKPRESET").appendingPathComponent(String(format: "%08X", hash))
    }
    var folder: URL {
        guard let name = lxr_component_folder(id) else { return legacyFolder }
        return root.appendingPathComponent("FKPRESET").appendingPathComponent(String(cString: name))
    }
    fileprivate var marker: URL { folder.appendingPathComponent("TYPE.ID") }
    fileprivate var markerBytes: Data { Data(id.utf8) + Data([0]) }
    private let fm = FileManager.default

    static func identifier(_ preset: LxrComponentPreset) -> String {
        withUnsafeBytes(of: preset.id) { String(decoding: $0.prefix(while: { $0 != 0 }), as: UTF8.self) }
    }

    static func encode(_ preset: LxrComponentPreset, name: String) throws -> Data {
        guard (1...16).contains(name.utf8.count), name.utf8.allSatisfy({ (32...126).contains($0) }) else {
            throw VirtualSD.Failure.message("Use 1–16 printable ASCII characters for the display.")
        }
        var copy = preset
        withUnsafeMutableBytes(of: &copy.name) { buffer in
            buffer.initializeMemory(as: UInt8.self, repeating: 0)
            buffer.copyBytes(from: name.utf8)
        }
        var bytes = [UInt8](repeating: 0, count: Int(LXR_COMPONENT_WIRE_SIZE))
        guard lxr_component_encode(&bytes, &copy) != 0 else { throw VirtualSD.Failure.message("Invalid preset values.") }
        return Data(bytes)
    }

    func decode(_ data: Data) throws -> LxrComponentPreset {
        var record = LxrComponentPreset()
        guard Self.recordSizes.contains(data.count),
              lxr_component_decode(&record, Array(data), UInt32(data.count)) != 0,
              Self.identifier(record) == id else { throw VirtualSD.Failure.message("Invalid or incompatible preset.") }
        return record
    }

    func slots(_ bank: String) throws -> [Int: URL] {
        guard Self.banks.contains(bank), lxr_component_folder(id) != nil else { throw SoundBank.Issue.invalid }
        var result: [Int: URL] = [:]
        guard try SoundBank.directoryExists(root.appendingPathComponent("FKPRESET")) else { return result }
        for type in [folder, legacyFolder] where try SoundBank.directoryExists(type) {
            guard try SoundBank.safeData(type.appendingPathComponent("TYPE.ID"), limit: 128) == markerBytes
                else { throw SoundBank.Issue.invalid }
            let directory = type.appendingPathComponent(bank)
            guard try SoundBank.directoryExists(directory) else { continue }
            for file in try fm.contentsOfDirectory(atPath: directory.path) where !file.hasPrefix(".") {
                guard let slot = SDName.slot(file, LXR_SD_PRESET) else {
                    throw VirtualSD.Failure.message("Review the unexpected or pending file at " + directory.appendingPathComponent(file).path)
                }
                let url = directory.appendingPathComponent(file)
                if let other = result[slot] {
                    throw VirtualSD.Failure.message("Two files occupy the same preset slot. Back up both and resolve the conflict: " + other.path + " and " + url.path)
                }
                result[slot] = url
            }
        }
        return result
    }

    // Never use recursive deletion for a move. A late file must prevent removal.
    func removeEmptyFolders(bank: String?) throws {
        for parent in [folder, legacyFolder] where try SoundBank.directoryExists(parent) {
            let marker = parent.appendingPathComponent("TYPE.ID")
            guard try SoundBank.safeData(marker, limit: 128) == markerBytes else { throw SoundBank.Issue.changed }
            let path = bank.map { parent.appendingPathComponent($0) } ?? parent
            guard try SoundBank.directoryExists(path) else { continue }
            if bank == nil {
                guard try fm.contentsOfDirectory(atPath: path.path) == ["TYPE.ID"] else { throw SoundBank.Issue.changed }
                try fm.removeItem(at: marker)
            }
            guard rmdir(path.path) == 0 else {
                if bank == nil { try markerBytes.write(to: marker, options: .withoutOverwriting) }
                throw SoundBank.Issue.changed
            }
        }
    }

    func createTypeFolder() throws {
        if try !SoundBank.directoryExists(folder) {
            try fm.createDirectory(at: folder, withIntermediateDirectories: true)
            try markerBytes.write(to: marker, options: .withoutOverwriting)
        }
        guard try SoundBank.safeData(marker, limit: 128) == markerBytes else { throw SoundBank.Issue.invalid }
    }

    func createBank(_ bank: String) throws -> URL {
        try createTypeFolder()
        let directory = folder.appendingPathComponent(bank)
        if try !SoundBank.directoryExists(directory) {
            try fm.createDirectory(at: directory, withIntermediateDirectories: false)
        }
        return directory
    }

    func entries(_ bank: String, browsing: Bool = false) throws -> [Entry] {
        try slots(bank).sorted { $0.key < $1.key }.compactMap { _, url in
            do {
                let data = try SoundBank.safeData(url, limit: Int(LXR_COMPONENT_WIRE_SIZE))
                let preset = try decode(data)
                return Entry(url: url, bank: bank, name: Self.title(preset), bytes: data)
            } catch {
                if browsing { return nil }
                throw error
            }
        }
    }

    // A single CMP must never replace the rest of the destination bank.
    static func importFile(_ file: URL, root: URL, bank: String, allowFX: Bool, resolve: VirtualSD.ResolveSlot? = nil, approve: (URL) -> Bool) throws -> Bool {
        let bytes = try SoundBank.safeData(file, limit: Int(LXR_COMPONENT_WIRE_SIZE))
        var record = LxrComponentPreset()
        guard lxr_component_decode(&record, Array(bytes), UInt32(bytes.count)) != 0 else { throw SoundBank.Issue.invalid }
        let id = identifier(record)
        guard allowFX || SoundBank.ids.contains(id) else { throw StockKit.Failure("Switch to FREAKIT to import Send FX.") }
        let library = Self(root: root, id: id)
        let slots = try library.slots(bank)
        let free = (1...SoundBank.limit).first { slots[$0] == nil }
        guard var slot = SDName.slot(file.lastPathComponent, LXR_SD_PRESET) ?? free else { throw SoundBank.Issue.full }
        var old = slots[slot]
        var previous = try old.map { try SoundBank.safeData($0, limit: Int(LXR_COMPONENT_WIRE_SIZE)) }
        if let existing = old, previous != nil {
            if resolve == nil && previous == bytes && id != SampleLibrary.instrument { return true }
            if let resolve {
                switch resolve(existing, file, free) {
                case .skip, .cancel: return false
                case .replace: break
                case .keepBoth:
                    guard let free else { throw SoundBank.Issue.full }
                    slot = free
                    old = nil
                    previous = nil
                }
            } else if !approve(existing) { return false }
        }
        return try LibraryTransaction.withLock(root: root) {
            guard try library.slots(bank)[slot] == old else { throw SoundBank.Issue.changed }
            let plan = SampleTransfer(root, privateLibrary: true)
            let payload = try plan.preset(bytes, from: SampleLibrary.base(file.deletingLastPathComponent()))
            _ = try plan.install { try library.put(payload, bank: bank, slot: slot, old: old, previous: previous) }
            return true
        }
    }

    @discardableResult func put(_ bytes: Data, bank: String, slot: Int, old: URL?, previous: Data?) throws -> URL {
        let directory = try old?.deletingLastPathComponent() ?? createBank(bank)
        let target = directory.appendingPathComponent(try leaf(slot, bytes, previous: previous, file: old?.lastPathComponent))
        if let old {
            guard try SoundBank.safeData(old, limit: Int(LXR_COMPONENT_WIRE_SIZE)) == previous else { throw SoundBank.Issue.changed }
            let moved = old.path != target.path
            if moved { try fm.moveItem(at: old, to: target) }
            do { try bytes.write(to: target, options: .atomic) }
            catch {
                if moved { try fm.moveItem(at: target, to: old) }
                throw error
            }
        } else { try bytes.write(to: target, options: .withoutOverwriting) }
        return target
    }

    func save(_ preset: LxrComponentPreset, name: String, bank: String, replacing old: Entry?) throws -> Entry {
        let bytes = try Self.encode(preset, name: name)
        guard Self.banks.contains(bank), Self.identifier(preset) == id else { throw VirtualSD.Failure.message("Wrong bank.") }
        return try LibraryTransaction.withLock(root: root) {
            let owners = try slots(bank)
            if let old, !owners.values.contains(old.url) {
                throw VirtualSD.Failure.message("Bank changed. Please save again.")
            }
            guard let slot = old.flatMap({ SDName.slot($0.url.lastPathComponent, LXR_SD_PRESET) })
                    ?? (1...SoundBank.limit).first(where: { owners[$0] == nil }) else { throw SoundBank.Issue.full }
            let previous = try old?.checkedBytes()
            let url = try put(bytes, bank: bank, slot: slot, old: old?.url, previous: previous)
            return Entry(url: url, bank: bank, name: name, bytes: bytes)
        }
    }
}

// One bank letter spans all supported instruments. FX, kits and sample files
// stay outside the transfer. Preserve the original CMP bytes unless renamed.
struct SoundBank: Codable, Equatable {
    typealias Slots = [Int: Data]
    var version = 1
    var name = ""
    var sounds: [String: Slots] = [:]
    // Disk identity is local, never part of a portable .fkbank.
    fileprivate struct Origin: Equatable { let url: URL; let raw: Data }
    fileprivate var origins: [String: [Int: Origin]] = [:]
    private enum CodingKeys: String, CodingKey { case version, name, sounds }
    static func == (lhs: Self, rhs: Self) -> Bool {
        lhs.version == rhs.version && lhs.name == rhs.name && lhs.sounds == rhs.sounds
    }

    func owner(_ id: String, _ slot: Int, root: URL, bank: String) throws -> URL {
        guard let url = origins[id]?[slot]?.url,
              try ComponentLibrary(root: root, id: id).slots(bank)[slot] == url else { throw Issue.changed }
        return url
    }

    var count: Int { sounds.values.reduce(0) { $0 + $1.count } }
    static let limit = Int(LXR_COMPONENT_BANK_LIMIT)
    static let engineIndices: ClosedRange<Int> = {
#if FREAKIT_EURO_STANDARD
        let last = Int(ASB_ENGINE)
#else
        let last = Int(ASP_ENGINE)
#endif
        return 0...last
    }()
    static let ids: [String] = {
        engineIndices.compactMap { i in
            guard let instrument = rack_instrument(UInt32(i)), let id = instrument.pointee.id else { return nil }
            return String(cString: id)
        }
    }()

    enum Issue: LocalizedError {
        case full, invalid, changed
        var errorDescription: String? {
            switch self {
            case .full: return "Not enough space after the last sound. Choose another bank."
            case .invalid: return "Invalid or unsupported sound bank. Check the LXCP files and TYPE.ID."
            case .changed: return "The destination bank changed. Please try again."
            }
        }
    }

    fileprivate static func decoded(_ data: Data) throws -> LxrComponentPreset {
        var preset = LxrComponentPreset()
        guard data.count == Int(LXR_COMPONENT_WIRE_SIZE) || data.count == Int(LXR_COMPONENT_V1_SIZE),
              lxr_component_decode(&preset, Array(data), UInt32(data.count)) != 0,
              ids.contains(ComponentLibrary.identifier(preset)) else { throw Issue.invalid }
        return preset
    }

    func validate() throws {
        guard version == 1, name.count <= 32, !name.unicodeScalars.contains(where: CharacterSet.controlCharacters.contains)
        else { throw Issue.invalid }
        for (id, slots) in sounds {
            guard Self.ids.contains(id), !slots.isEmpty else { throw Issue.invalid }
            for (index, data) in slots {
                guard (1...Self.limit).contains(index),
                      try ComponentLibrary.identifier(Self.decoded(data)) == id else { throw Issue.invalid }
            }
        }
    }

    static func readFile(_ url: URL) throws -> SoundBank {
        let data = try safeData(url, limit: 8 * 1024 * 1024)
        if url.pathExtension.lowercased() == "cmp" {
            let id = try ComponentLibrary.identifier(decoded(data))
            let slot = SDName.slot(url.lastPathComponent, LXR_SD_PRESET) ?? 1
            return SoundBank(sounds: [id: [slot: data]])
        }
        let bank = try JSONDecoder().decode(SoundBank.self, from: data)
        try bank.validate()
        guard bank.count > 0 else { throw Issue.invalid }
        return bank
    }

    static func safeData(_ url: URL, limit: Int) throws -> Data {
        let info = try url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey])
        guard info.isRegularFile == true, info.isSymbolicLink != true, (info.fileSize ?? Int.max) <= limit else {
            throw Issue.invalid
        }
        return try Data(contentsOf: url)
    }

    static func directoryExists(_ url: URL) throws -> Bool {
        do {
            let info = try url.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
            guard info.isDirectory == true, info.isSymbolicLink != true else { throw Issue.invalid }
            return true
        } catch CocoaError.fileReadNoSuchFile { return false }
    }

    // A letter directory identifies a bank across every instrument, even
    // when the user chose it inside one instrument's folder in Finder.
    static func importFolder(_ selection: URL, library: URL) throws -> (root: URL, bank: String?) {
        let chosen = selection.standardizedFileURL.resolvingSymlinksInPath()
        let parent = chosen.deletingLastPathComponent()
        let upper = chosen.lastPathComponent.uppercased()
        var root = chosen
        var bank: String?
        if ["FKPRESET", "PROJ00"].contains(upper) {
            root = parent
        } else if parent.lastPathComponent.uppercased() == "FKPRESET" {
            root = parent.deletingLastPathComponent()
        } else if ComponentLibrary.banks.contains(upper),
                  parent.deletingLastPathComponent().lastPathComponent.uppercased() == "FKPRESET" {
            root = parent.deletingLastPathComponent().deletingLastPathComponent()
            bank = upper
        }
        let local = library.standardizedFileURL.resolvingSymlinksInPath().path
        guard root.path != local, !root.path.hasPrefix(local + "/"),
              try directoryExists(root.appendingPathComponent("FKPRESET")) else {
            throw VirtualSD.Failure.message("Choose FKPRESET, a bank inside it, or a separate folder containing FKPRESET.")
        }
        guard !FileManager.default.fileExists(atPath: root.appendingPathComponent(".freakit-bank-export").path) else {
            throw VirtualSD.Failure.message("An export was interrupted. Choose Export → All sound banks to recover it first.")
        }
        return (root, bank)
    }

    static func read(root: URL, bank: String) throws -> SoundBank {
        guard ComponentLibrary.banks.contains(bank) else { throw Issue.invalid }
        var result = SoundBank()
        guard try directoryExists(root.appendingPathComponent("FKPRESET")) else { return result }
        for id in ids {
            let library = ComponentLibrary(root: root, id: id)
            for (slot, url) in try library.slots(bank) {
                let raw = try safeData(url, limit: Int(LXR_COMPONENT_WIRE_SIZE))
                result.origins[id, default: [:]][slot] = Origin(url: url, raw: raw)
                result.sounds[id, default: [:]][slot] = raw
            }
        }
        try result.validate()
        return result
    }

    func merging(_ other: SoundBank) throws -> SoundBank {
        try validate()
        try other.validate()
        var result = self
        for (id, incoming) in other.sounds {
            var slots = sounds[id] ?? [:]
            var last = slots.keys.max() ?? 0
            var names = Set<String>()
            var values = Set<Data>()
            func title(_ p: LxrComponentPreset) -> String {
                withUnsafeBytes(of: p.name) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
            }
            // Canonical encoding also compares legacy LXCP 1 with LXCP 2.
            for data in slots.values {
                let p = try Self.decoded(data)
                names.insert(title(p).lowercased())
                values.insert(try ComponentLibrary.encode(p, name: "x"))
            }
            for index in incoming.keys.sorted() {
                guard let data = incoming[index] else { continue }
                let p = try Self.decoded(data)
                guard try values.insert(ComponentLibrary.encode(p, name: "x")).inserted else { continue }
                guard last < Self.limit else { throw Issue.full }
                last += 1
                let base = title(p)
                var label = base
                var suffix = 2
                while names.contains(label.lowercased()) {
                    let end = " \(suffix)"
                    label = String(base.prefix(16 - end.count)) + end
                    suffix += 1
                }
                names.insert(label.lowercased())
                slots[last] = label == base ? data : try ComponentLibrary.encode(p, name: label)
            }
            result.sounds[id] = slots
        }
        return result
    }

    // Re-read the destination under lock. Only move changed CMP files, so
    // Merge never replaces existing entries and hidden files remain intact.
    func store(root: URL, bank: String, previous: SoundBank, onCard: Bool, approved: [String: Set<Int>] = [:]) throws {
        try validate()
        guard count > 0 else { throw Issue.invalid }
        for (id, slots) in previous.sounds {
            for (slot, old) in slots where sounds[id]?[slot] != old {
                guard approved[id]?.contains(slot) == true else {
                    throw VirtualSD.Failure.message("Missing approval for " + id + String(format: " / %@ / %03d", bank, slot))
                }
            }
        }
        let commit = {
            let fm = FileManager.default
            let disk = try Self.read(root: root, bank: bank)
            guard disk.sounds == previous.sounds, previous.origins.isEmpty || disk.origins == previous.origins else { throw Issue.changed }
            let stage = root.appendingPathComponent(".freakit-" + UUID().uuidString)
            try fm.createDirectory(at: stage, withIntermediateDirectories: false)
            var keep = false
            defer { if !keep { try? fm.removeItem(at: stage) } }
            var writes: [(URL, URL)] = []
            var originals: [(URL, Data)] = []
            var moved: [(URL, URL)] = []
            var installed: [URL] = []
            do {
                for id in Self.ids where previous.sounds[id] != sounds[id] {
                    let library = ComponentLibrary(root: root, id: id)
                    let owners = try library.slots(bank)
                    let old = previous.sounds[id] ?? [:]
                    let next = sounds[id] ?? [:]
                    for slot in Set(old.keys).union(next.keys).sorted() where old[slot] != next[slot] {
                        let existing = disk.origins[id]?[slot]
                        guard existing?.url == owners[slot] else { throw Issue.changed }
                        if let existing { originals.append((existing.url, existing.raw)) }
                        if let data = next[slot] {
                            let directory = try existing?.url.deletingLastPathComponent() ?? library.createBank(bank)
                            let url = directory.appendingPathComponent(try library.leaf(slot, data, previous: existing?.raw, file: existing?.url.lastPathComponent))
                            let pending = stage.appendingPathComponent("new-\(writes.count)")
                            try data.write(to: pending, options: .withoutOverwriting)
                            writes.append((pending, url))
                        }
                    }
                }
                for (url, data) in originals {
                    guard try Self.safeData(url, limit: Int(LXR_COMPONENT_WIRE_SIZE)) == data else { throw Issue.changed }
                    let backup = stage.appendingPathComponent("old-\(moved.count)")
                    try fm.moveItem(at: url, to: backup)
                    moved.append((backup, url))
                }
                for (pending, destination) in writes {
                    try fm.moveItem(at: pending, to: destination)
                    installed.append(destination)
                }
                guard try Self.read(root: root, bank: bank).sounds == self.sounds else { throw Issue.changed }
            } catch {
                for url in installed.reversed() {
                    do { try fm.removeItem(at: url) } catch { keep = true }
                }
                for (backup, url) in moved.reversed() {
                    do { try fm.moveItem(at: backup, to: url) } catch { keep = true }
                }
                if keep { throw VirtualSD.Failure.message("Transfer interrupted. Recovery files: \(stage.path)") }
                throw error
            }
        }
        if onCard {
            try StockSaveDestination.withDirectoryLock(root, commit)
        } else {
            try LibraryTransaction.withLock(root: root) {
                try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
                try commit()
            }
        }
    }
}

// Export by instrument and slot. The card only carries a random transaction ID.
// Trusted paths and original bytes for recovery stay in Application Support.
struct SoundBankExport {
    typealias Failure = StockKit.Failure
    struct Change: Codable {
        let bank: String
        let id: String
        let slot: Int
        let original: Data?
        let incoming: Data

        // Older recovery journals always referred to hashed paths.
        var legacy: Bool?
        var savedLeaf: String?
        var newLeaf: String?
        var filename: String { savedLeaf ?? newLeaf ?? String(format: "P%03d.CMP", slot) }
        func output(_ root: URL) -> URL {
            let original = url(root)
            guard let newLeaf else { return original }
            return original.deletingLastPathComponent().appendingPathComponent(newLeaf)
        }
        func url(_ root: URL) -> URL {
            let lib = ComponentLibrary(root: root, id: id)
            return (legacy == false ? lib.folder : lib.legacyFolder).appendingPathComponent(bank).appendingPathComponent(filename)
        }
        func label(_ data: Data) throws -> String {
            let p = try SoundBank.decoded(data)
            return withUnsafeBytes(of: p.name) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
        }
    }

    private struct Journal: Codable {
        let token: UUID
        let volume: String?
        let changes: [Change]
    }

    struct Destination {
        let root: URL
        let library: URL
        let volume: String?
        private let device: UInt64
        private let inode: UInt64
        var presets: URL { root.appendingPathComponent("FKPRESET") }
        var marker: URL { root.appendingPathComponent(".freakit-bank-export") }
        var pending: Bool { FileManager.default.fileExists(atPath: marker.path) }
        var backups: URL { library.deletingLastPathComponent().appendingPathComponent("Bank Export Recovery") }
        func backup(_ token: UUID) -> URL { backups.appendingPathComponent(token.uuidString + ".json") }

        init(_ selection: URL, library: URL) throws {
            let fm = FileManager.default
            let chosen = selection.standardizedFileURL.resolvingSymlinksInPath()
            let aliases = ["PROJ00", "FKPRESET"]
            let root = aliases.contains(chosen.lastPathComponent.uppercased()) ? chosen.deletingLastPathComponent() : chosen
            let info = try root.resourceValues(forKeys: [.volumeURLKey, .volumeUUIDStringKey, .volumeIsReadOnlyKey,
                                                        .volumeIsRemovableKey, .volumeIsEjectableKey, .volumeIsLocalKey])
            let external = root.path.hasPrefix("/Volumes/") || info.volumeIsRemovable == true || info.volumeIsEjectable == true
            let local = library.resolvingSymlinksInPath().path
            guard root.path != "/", root.path != "/Volumes", info.volumeIsLocal != false,
                  !external || info.volume?.resolvingSymlinksInPath().path == root.path,
                  !root.pathComponents.contains(where: { aliases.contains($0.uppercased()) }),
                  root.path != local, !root.path.hasPrefix(local + "/"),
                  try SoundBank.directoryExists(root) else {
                throw Failure("Choose the card root, its PROJ00 or FKPRESET folder, or a separate folder on your Mac.")
            }
            guard info.volumeIsReadOnly != true, fm.isWritableFile(atPath: root.path) else {
                throw Failure("The destination is read-only. Check the SD card lock.")
            }
            let names = try fm.contentsOfDirectory(atPath: root.path)
            guard !names.contains(where: { $0.uppercased() == "FKPRESET" && $0 != "FKPRESET" }) else {
                throw Failure("Check the FKPRESET folder name before exporting.")
            }
            let folder = root.appendingPathComponent("FKPRESET")
            if try SoundBank.directoryExists(folder) {
                guard fm.isWritableFile(atPath: folder.path),
                      !(try fm.contentsOfDirectory(atPath: folder.path)).contains(where: { $0.uppercased() == "FKPRESET" }) else {
                    throw Failure("Check the FKPRESET folder and its permissions. Nested FKPRESET folders are not supported.")
                }
            }
            let attrs = try fm.attributesOfItem(atPath: root.path)
            guard let dev = attrs[.systemNumber] as? NSNumber, let ino = attrs[.systemFileNumber] as? NSNumber else {
                throw Failure("Could not identify the destination.")
            }
            device = dev.uint64Value
            inode = ino.uint64Value
            volume = info.volumeUUIDString
            self.root = root
            self.library = library
        }

        func check(_ token: UUID? = nil) throws {
            let attrs = try FileManager.default.attributesOfItem(atPath: root.path)
            guard (attrs[.systemNumber] as? NSNumber)?.uint64Value == device,
                  (attrs[.systemFileNumber] as? NSNumber)?.uint64Value == inode else { throw SoundBank.Issue.changed }
            if let token {
                guard try SoundBank.safeData(marker, limit: 64) == Data(token.uuidString.utf8) else { throw SoundBank.Issue.changed }
            }
        }
    }

    let destination: Destination
    private var sources: [String: [String: [Int: SoundBank.Origin]]] = [:]
    private(set) var changes: [Change] = []
    private(set) var skipped = 0
    let samples: SampleTransfer
    private(set) var bankCount = 0
    var total: Int { skipped + changes.count }
    var conflicts: [Change] { changes.filter { $0.original != nil } }

    init(_ destination: Destination) throws {
        self.destination = destination
        guard !destination.pending else { throw Failure("Recover the interrupted export first.") }
        let source = try LibraryTransaction.withLock(root: destination.library) {
            try ComponentLibrary.banks.map { try SoundBank.read(root: destination.library, bank: $0) }
        }
        samples = SampleTransfer(destination.root)
        for (bank, original) in zip(ComponentLibrary.banks, source) where original.count > 0 {
            let sourceBank = try samples.bank(original, from: destination.library, external: true)
            sources[bank] = original.origins
            bankCount += 1
            let current = try SoundBank.read(root: destination.root, bank: bank)
            for id in sourceBank.sounds.keys.sorted() {
                let lib = ComponentLibrary(root: destination.root, id: id)
                let owners = try lib.slots(bank)
                let folder = lib.folder
                for directory in [folder, folder.appendingPathComponent(bank)] where try SoundBank.directoryExists(directory) {
                    guard FileManager.default.isWritableFile(atPath: directory.path) else {
                        throw Failure("Cannot write to \(directory.path).")
                    }
                }
                for (slot, bytes) in sourceBank.sounds[id]!.sorted(by: { $0.key < $1.key }) {
                    let old = current.sounds[id]?[slot]
                    if old == bytes { skipped += 1; continue }
                    let origin = current.origins[id]?[slot]
                    guard origin?.url == owners[slot] else { throw SoundBank.Issue.changed }
                    changes.append(Change(bank: bank, id: id, slot: slot, original: origin?.raw, incoming: bytes,
                        legacy: origin?.url.deletingLastPathComponent().deletingLastPathComponent().path == lib.legacyFolder.path,
                        savedLeaf: origin?.url.lastPathComponent, newLeaf: try lib.leaf(slot, bytes, previous: origin?.raw, file: origin?.url.lastPathComponent)))
                }
            }
        }
        guard total > 0 else { throw Failure("All sound banks are empty. Save or import a sound first.") }
        try checkSpace()
    }

    func checkSpace(available: Int64? = nil) throws {
        guard !changes.isEmpty else { return }
        var stats = statfs()
        guard statfs(destination.root.path, &stats) == 0 else { throw Failure("Cannot check free space.") }
        let block = max(Int64(stats.f_bsize), 4096)
        let free = available ?? Int64(stats.f_bavail) * Int64(stats.f_bsize)
        let directories = Set(changes.map { $0.id + "." + $0.bank }).count
        let required = block * Int64(changes.count + 4 * directories + 8) + 1_048_576
        guard free >= required else { throw Failure("Insufficient free space for a verified export. Choose another destination.") }
    }

    private static func current(_ change: Change, at root: URL) throws -> Data? {
        let lib = ComponentLibrary(root: root, id: change.id)
        guard let url = try lib.slots(change.bank)[change.slot] else { return nil }
        guard url.path == change.url(root).path || url.path == change.output(root).path else { throw SoundBank.Issue.changed }
        return try SoundBank.safeData(url, limit: Int(LXR_COMPONENT_WIRE_SIZE))
    }

    private static func install(_ data: Data, to url: URL, replacing previous: Data?, destination: Destination, token: UUID) throws {
        let fm = FileManager.default
        let stage = destination.root.appendingPathComponent(".freakit-" + UUID().uuidString)
        try destination.check(token)
        try data.write(to: stage, options: .withoutOverwriting)
        defer { if (try? destination.check(token)) != nil { try? fm.removeItem(at: stage) } }
        let file = try FileHandle(forWritingTo: stage)
        try file.synchronize()
        try file.close()
        guard try SoundBank.safeData(stage, limit: 1024) == data else { throw SoundBank.Issue.invalid }
        try destination.check(token)
        if let previous {
            guard try SoundBank.safeData(url, limit: 1024) == previous else { throw SoundBank.Issue.changed }
            guard rename(stage.path, url.path) == 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        } else {
            try fm.moveItem(at: stage, to: url)
        }
        guard try SoundBank.safeData(url, limit: 1024) == data else { throw SoundBank.Issue.invalid }
    }

    private static func prepare(_ change: Change, _ dest: Destination, _ token: UUID) throws {
        let fm = FileManager.default
        let lib = ComponentLibrary(root: dest.root, id: change.id)
        try dest.check(token)
        if try !SoundBank.directoryExists(dest.presets) {
            try fm.createDirectory(at: dest.presets, withIntermediateDirectories: false)
        }
        let type = change.legacy == false ? lib.folder : lib.legacyFolder
        if try !SoundBank.directoryExists(type) {
            // Publish the type directory and its identity together.
            let stage = dest.root.appendingPathComponent(".freakit-type-" + UUID().uuidString)
            try fm.createDirectory(at: stage, withIntermediateDirectories: false)
            defer { if (try? dest.check(token)) != nil { try? fm.removeItem(at: stage) } }
            try install(lib.markerBytes, to: stage.appendingPathComponent("TYPE.ID"), replacing: nil, destination: dest, token: token)
            try dest.check(token)
            try fm.moveItem(at: stage, to: type)
        }
        guard try SoundBank.safeData(type.appendingPathComponent("TYPE.ID"), limit: 128) == lib.markerBytes else { throw SoundBank.Issue.invalid }
        let bank = type.appendingPathComponent(change.bank)
        if try !SoundBank.directoryExists(bank) {
            try fm.createDirectory(at: bank, withIntermediateDirectories: false)
        }
    }

    private static func finish(_ destination: Destination, _ token: UUID) throws {
        try destination.check(token)
        try FileManager.default.removeItem(at: destination.marker)
        try? FileManager.default.removeItem(at: destination.backup(token))
    }

    // The caller has approved every listed collision before any directory is created.
    func write(approved: Set<URL>, afterWrite: ((Int) throws -> Void)? = nil) throws {
        let dest = destination
        guard approved == Set(conflicts.map { $0.url(dest.root) }) else { throw Failure("Missing replacement confirmation.") }
        guard !changes.isEmpty || samples.count > 0 else { return }
        try LibraryTransaction.withLock(root: dest.library) {
            for (bank, expected) in sources {
                guard try SoundBank.read(root: dest.library, bank: bank).origins == expected else { throw SoundBank.Issue.changed }
            }
        }
        try StockSaveDestination.withDirectoryLock(dest.root) {
            try dest.check()
            guard !dest.pending else { throw SoundBank.Issue.changed }
            try checkSpace()
            for item in changes {
                guard try Self.current(item, at: dest.root) == item.original else { throw SoundBank.Issue.changed }
            }
            try samples.install {}
            guard !changes.isEmpty else { return }
            let token = UUID()
            let journal = Journal(token: token, volume: dest.volume, changes: changes)
            let data = try JSONEncoder().encode(journal)
            try VirtualSD.ensureLocalExport(dest.backups)
            try FileManager.default.createDirectory(at: dest.backups, withIntermediateDirectories: true)
            try data.write(to: dest.backup(token), options: .withoutOverwriting)
            guard try Data(contentsOf: dest.backup(token)) == data else { throw SoundBank.Issue.invalid }
            try Data(token.uuidString.utf8).write(to: dest.marker, options: .withoutOverwriting)
            for (index, item) in changes.enumerated() {
                try Self.prepare(item, dest, token)
                guard try Self.current(item, at: dest.root) == item.original else { throw SoundBank.Issue.changed }
                let old = item.url(dest.root), output = item.output(dest.root)
                if item.original != nil && old.path != output.path {
                    try FileManager.default.moveItem(at: old, to: output)
                }
                try Self.install(item.incoming, to: output, replacing: item.original, destination: dest, token: token)
                try afterWrite?(index + 1)
            }
            try dest.check(token)
            for letter in Set(changes.map(\.bank)) {
                let bank = try SoundBank.read(root: dest.root, bank: letter)
                for item in changes where item.bank == letter {
                    guard bank.sounds[item.id]?[item.slot] == item.incoming else { throw SoundBank.Issue.invalid }
                }
            }
            try Self.finish(dest, token)
        }
    }

    static func recover(_ dest: Destination, approve: (Change) -> Bool) throws {
        try StockSaveDestination.withDirectoryLock(dest.root) {
            let marker = try SoundBank.safeData(dest.marker, limit: 64)
            guard let token = UUID(uuidString: String(decoding: marker, as: UTF8.self)) else { throw SoundBank.Issue.invalid }
            let data = try SoundBank.safeData(dest.backup(token), limit: 16 * 1024 * 1024)
            let journal = try JSONDecoder().decode(Journal.self, from: data)
            guard journal.token == token, journal.volume == dest.volume else { throw Failure("Reconnect the original card.") }
            try dest.check(token)
            var restore: [Change] = []
            for item in journal.changes {
                guard SoundBank.ids.contains(item.id), ComponentLibrary.banks.contains(item.bank),
                      (1...SoundBank.limit).contains(item.slot),
                      [item.filename, item.newLeaf].compactMap({ $0 }).allSatisfy({
                          !$0.utf8.contains(0) && !$0.contains("/") && SDName.slot($0, LXR_SD_PRESET) == item.slot
                      }),
                      try ComponentLibrary.identifier(SoundBank.decoded(item.incoming)) == item.id else { throw SoundBank.Issue.invalid }
                if let original = item.original, try ComponentLibrary.identifier(SoundBank.decoded(original)) != item.id { throw SoundBank.Issue.invalid }
                let actual = try current(item, at: dest.root)
                if actual == item.original && (actual == nil || FileManager.default.fileExists(atPath: item.url(dest.root).path)) { continue }
                guard actual == item.incoming || actual == item.original else { throw Failure("A preset changed after export. Recovery stopped. Your backup is in \(dest.backups.path).") }
                restore.append(item)
            }
            guard restore.allSatisfy(approve) else { throw Failure("Recovery cancelled.") }
            for item in restore.reversed() {
                try dest.check(token)
                let actual = try current(item, at: dest.root)
                let output = item.output(dest.root), old = item.url(dest.root)
                guard actual == item.incoming || (actual != nil && actual == item.original),
                      try SoundBank.safeData(output, limit: 1024) == actual else { throw SoundBank.Issue.changed }
                if let original = item.original {
                    if actual != original { try install(original, to: output, replacing: item.incoming, destination: dest, token: token) }
                    if old.path != output.path { try FileManager.default.moveItem(at: output, to: old) }
                } else {
                    try FileManager.default.removeItem(at: output)
                }
                guard try current(item, at: dest.root) == item.original else { throw SoundBank.Issue.changed }
            }
            try finish(dest, token)
        }
    }
}
