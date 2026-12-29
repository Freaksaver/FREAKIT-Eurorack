// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI
import AppKit

// Project folders are portable. A loose SND folder can also supply kits, but
// writing slots requires an explicit PROJ00 so the module can find them.
struct KitShelf {
    let folder: KitFolder
    let volume: ManagerVolume?
    let target: KitSaveTarget
    let entries: [Int: KitFolder.Entry]
    var selection = Set<Int>()
    var anchor: Int?
    var directory: URL { folder.source }
    var portable: Bool { directory.lastPathComponent.uppercased() == "PROJ00" }
    var local: Bool { folder.local }
    var writable: Bool { portable }
    var root: URL {
        if local { return (0..<4).reduce(directory) { dir, _ in dir.deletingLastPathComponent() } }
        return SampleLibrary.base(directory)
    }
    var rows: [Int] {
        let loose = entries.keys.filter { $0 >= 128 }.sorted()
        return loose + (portable ? Array(0..<128) : entries.keys.filter { $0 < 128 }.sorted())
    }

    init(_ url: URL, create: Bool = false) throws {
        let project = try KitProjectDestination(url, create: create, current: false)
        if create {
            try FileManager.default.createDirectory(at: project.directory, withIntermediateDirectories: false)
        }
        let loaded = try project.folder ?? KitFolder(project.directory, allowEmpty: true)
        guard loaded.source.path == project.directory.path else { throw StockKit.Failure("Check the project path.") }
        folder = loaded
        volume = loaded.local ? nil : ManagerVolume(loaded.source)
        target = try project.listing ?? KitSaveTarget(directory: loaded.source, original: nil)
        var index = [Int: KitFolder.Entry]()
        var loose = 128
        for item in loaded.entries {
            if let slot = item.slot { index[slot] = item }
            else { index[loose] = item; loose += 1 }
        }
        entries = index
    }

    func verify(_ item: KitFolder.Entry) throws {
        guard item.url.deletingLastPathComponent().path == directory.path,
              item.url.resolvingSymlinksInPath().path == item.url.path,
              try SoundBank.safeData(item.url, limit: 2_097_152) == item.data else {
            throw StockKit.Failure("The kit changed. Refresh the project.")
        }
    }

    func conflictItems(_ slot: Int) -> [KitFolder.Entry] {
        let names = folder.conflicts[slot] ?? []
        return names.sorted().compactMap { name -> KitFolder.Entry? in
            let url = directory.appendingPathComponent(name)
            guard url.resolvingSymlinksInPath().path == url.path,
                  let bytes = try? SoundBank.safeData(url, limit: 1_048_576) else { return nil }
            return try? KitFolder.Entry(url: url, data: bytes)
        }.sorted { $0.url.pathExtension.lowercased() < $1.url.pathExtension.lowercased() }
    }

    func resolveConflict(_ item: KitFolder.Entry, to slot: Int?) throws -> KitAction {
        guard !local, portable, let source = item.slot, let names = folder.conflicts[source],
              names.contains(item.url.lastPathComponent), item.url.deletingLastPathComponent().path == directory.path
        else { throw SoundBank.Issue.changed }
        let peers = names.filter { $0 != item.url.lastPathComponent }
        var after = [KitFolder.Entry]()
        if let slot {
            guard target.free.contains(slot) else { throw SoundBank.Issue.changed }
            let kit = try KitFile(data: item.data, parameterCount: Int(lxr_mac_kit_count()))
            let leaf = try kit.filename(slot: slot, stock: item.url.pathExtension.lowercased() == "snd")
            let url = directory.appendingPathComponent(leaf).deletingPathExtension().appendingPathExtension(item.url.pathExtension)
            after = [try KitFolder.Entry(url: url, data: item.data)]
        } else if !target.free.isEmpty { throw SoundBank.Issue.changed }
        let edit = KitEdit(self, before: [item], after: after, conflictPeers: peers)
        return KitAction(name: slot == nil ? "Delete" : "Move", edits: [edit])
    }

    func editable(_ item: KitFolder.Entry, protecting current: URL?) throws {
        guard portable && item.slot != nil else { throw StockKit.Failure("Copy this file to a project slot first.") }
        guard current.map({ $0.path.caseInsensitiveCompare(item.url.path) != .orderedSame }) ?? true else {
            throw StockKit.Failure("This kit is open in the editor. Open another kit first.")
        }
        try verify(item)
    }

    func rename(_ item: KitFolder.Entry, to name: String, protecting current: URL?) throws -> KitFolder.Entry {
        try editable(item, protecting: current)
        guard (1...8).contains(name.utf8.count),
              name.utf8.allSatisfy({ (32...126).contains($0) }) else {
            throw StockKit.Failure("Enter a name of 1–8 ASCII characters.")
        }
        var kit = try KitFile(data: item.data, parameterCount: Int(lxr_mac_kit_count()))
        kit.rename(name)
        let bytes = try kit.embeddedScenes.map { try kit.document(scenes: $0) } ?? kit.data
        guard let slot = item.slot else { throw KitFile.Failure.slot }
        let leaf = try kit.filename(slot: slot, stock: KitFile.nativeStock(item.data) != nil)
        let output = try KitSaveTarget(directory: directory, original: item)
        return try output.write(bytes, replacing: true, slot: slot, filename: leaf)
    }
}

// An edit only owns the affected kit slots. Never roll back shared samples or
// overwrite files changed by another instance, Finder or the module.
struct KitEdit {
    let directory: URL
    let localRoot: URL?
    let before: [KitFolder.Entry]
    let after: [KitFolder.Entry]
    // Only the chosen file changes. Its neighbours must still occupy the original slot.
    private let conflictPeers: [String]

    init(_ shelf: KitShelf, before: [KitFolder.Entry], after: [KitFolder.Entry], conflictPeers: [String] = []) {
        directory = shelf.directory
        localRoot = shelf.local ? shelf.root : nil
        self.before = before
        self.after = after
        self.conflictPeers = conflictPeers
    }

    func apply(reverse: Bool, protecting current: URL?) throws {
        if let localRoot {
            try LibraryTransaction.withLock(root: localRoot) {
                try change(reverse: reverse, protecting: current)
            }
        } else { try change(reverse: reverse, protecting: current) }
    }

    private func change(reverse: Bool, protecting current: URL?) throws {
        let old = reverse ? after : before
        let new = reverse ? before : after
        let fm = FileManager.default
        try StockSaveDestination.withDirectoryLock(directory) {
            let listing = try KitSaveTarget(directory: directory, original: nil)
            let slots = Set((old + new).compactMap(\.slot))
            guard listing.directory.path == directory.path,
                  slots.allSatisfy({ slot in
                      let names = old.filter { $0.slot == slot }.map { $0.url.lastPathComponent }
                      let peers = slot == before.first?.slot ? conflictPeers : []
                      return names.count <= 1 && (listing.occupied[slot] ?? []).sorted() == (names + peers).sorted()
                  }) else { throw StockKit.Failure("Slots have changed. Refresh the project.") }
            for item in old + new {
                guard item.slot != nil, item.url.deletingLastPathComponent().path == directory.path,
                      item.url.resolvingSymlinksInPath().path == item.url.path else { throw SoundBank.Issue.changed }
                if let current, current.path.caseInsensitiveCompare(item.url.path) == .orderedSame {
                    throw StockKit.Failure("Open another kit first.")
                }
            }
            for item in old {
                guard try SoundBank.safeData(item.url, limit: 2_097_152) == item.data else {
                    throw StockKit.Failure("The kit has changed. Refresh the project.")
                }
            }
            if !conflictPeers.isEmpty, let source = old.first {
                if let destination = new.first {
                    try fm.moveItem(at: source.url, to: destination.url)
                } else {
                    guard listing.free.isEmpty else { throw StockKit.Failure("A free slot is available. Refresh the project.") }
                    try fm.trashItem(at: source.url, resultingItemURL: nil)
                }
                return
            }
            // Keep originals on the same volume until every replacement verifies.
            var backups: [(KitFolder.Entry, URL)] = []
            var installed: [KitFolder.Entry] = []
            do {
                for item in old {
                    let backup = directory.appendingPathComponent(".freakit-\(UUID().uuidString).tmp")
                    try fm.moveItem(at: item.url, to: backup)
                    backups.append((item, backup))
                    guard try Data(contentsOf: backup) == item.data else { throw SoundBank.Issue.changed }
                }
                for item in new {
                    try item.data.write(to: item.url, options: .withoutOverwriting)
                    installed.append(item)
                    guard try Data(contentsOf: item.url) == item.data else { throw SoundBank.Issue.changed }
                }
            } catch {
                var incomplete = false
                for item in installed {
                    do {
                        guard try Data(contentsOf: item.url) == item.data else { throw SoundBank.Issue.changed }
                        try fm.removeItem(at: item.url)
                    } catch { incomplete = true }
                }
                for (item, backup) in backups {
                    do { try fm.moveItem(at: backup, to: item.url) } catch { incomplete = true }
                }
                if incomplete { throw StockKit.Failure("Recovery interrupted. Check the hidden .freakit- files in PROJ00.") }
                throw error
            }
            for (_, backup) in backups { try? fm.removeItem(at: backup) }
        }
    }
}

struct KitAction {
    let name: String
    let edits: [KitEdit]

    func apply(reverse: Bool, protecting current: URL?) throws {
        var completed: [KitEdit] = []
        do {
            for edit in reverse ? Array(edits.reversed()) : edits {
                try edit.apply(reverse: reverse, protecting: current)
                completed.append(edit)
            }
        } catch {
            for edit in completed.reversed() { try edit.apply(reverse: !reverse, protecting: current) }
            throw error
        }
    }
}

struct KitTransfer {
    let source: KitShelf
    let destination: KitShelf
    let protectedFile: URL?
    var edited: KitFolder.Entry? = nil
    var moving = false
    struct Write {
        let input: KitFolder.Entry
        let previous: KitFolder.Entry?
        let slot: Int
        let leaf: String
        let bytes: Data
    }

    func transfer(_ items: [KitFolder.Entry], startingAt start: Int?, resolve: VirtualSD.ResolveSlot) throws -> KitAction? {
        if let start, start < 0 || start + items.count > 128 {
            throw StockKit.Failure("The whole selection must fit in slots 000–127.")
        }
        guard destination.portable, !items.isEmpty else { throw StockKit.Failure("Choose a project with PROJ00.") }
        if moving {
            for item in items { try source.editable(item, protecting: protectedFile) }
        }
        if source.directory == destination.directory {
            guard let start else { throw StockKit.Failure("Select a destination slot.") }
            let original = Set(items.compactMap(\.slot))
            let slots = start..<(start + items.count)
            if moving {
                guard slots.allSatisfy({ original.contains($0) || destination.target.free.contains($0) }) else {
                    throw StockKit.Failure("Move the selection to empty slots.")
                }
                if Array(slots) == items.compactMap(\.slot) { return nil }
                let moved = try zip(slots, items).map { slot, item -> KitFolder.Entry in
                    let kit = try KitFile(data: item.data, parameterCount: Int(lxr_mac_kit_count()))
                    let leaf = try kit.filename(slot: slot, stock: KitFile.nativeStock(item.data) != nil)
                    return try KitFolder.Entry(url: destination.directory.appendingPathComponent(leaf), data: KitFile.projectData(item.data))
                }
                let edit = KitEdit(source, before: items, after: moved)
                try edit.apply(reverse: false, protecting: protectedFile)
                return KitAction(name: "Move", edits: [edit])
            }
            guard original.isDisjoint(with: slots) else { throw StockKit.Failure("Choose slots outside the copied selection.") }
        }
        if destination.local {
            return try LibraryTransaction.withLock(root: destination.root) {
                try copySlots(items, startingAt: start, resolve: resolve)
            }
        }
        return try copySlots(items, startingAt: start, resolve: resolve)
    }

    private func copySlots(_ items: [KitFolder.Entry], startingAt start: Int?, resolve: VirtualSD.ResolveSlot) throws -> KitAction? {
        let requested = items.enumerated().map { index, item in start.map { $0 + index } ?? item.slot }
        var spare = destination.target.free.filter { !requested.contains($0) }
        let samples = SampleTransfer(destination.root, privateLibrary: destination.local)
        var writes = [Write]()
        for (index, item) in items.enumerated() {
            try source.verify(item)
            guard var slot = requested[index] ?? spare.first else {
                throw StockKit.Failure("No free kit slot. Drop the kit onto a specific slot to replace it.")
            }
            if requested[index] == nil { spare.removeFirst() }
            if !destination.target.free.contains(slot) {
                guard let old = destination.entries[slot] else {
                    throw StockKit.Failure("Slot \(slot) is unavailable. Its original file has been preserved.")
                }
                switch resolve(old.url, item.url, spare.first) {
                case .skip: continue
                case .cancel: return nil
                case .keepBoth:
                    guard !spare.isEmpty else { throw StockKit.Failure("No free kit slot.") }
                    slot = spare.removeFirst()
                case .replace: try destination.editable(old, protecting: protectedFile)
                }
            }
            let input = edited?.url == item.url ? (edited ?? item) : item
            let kit = try KitFile(data: input.data, parameterCount: Int(lxr_mac_kit_count()))
            let stock = KitFile.nativeStock(input.data) != nil
            let leaf = try kit.filename(slot: slot, stock: stock)
            var bytes = input.data
            if !stock && !SampleLibrary.voices(kit).isEmpty {
                var origin = source.root
                var linked = source.local
                if edited?.url == item.url {
                    origin = try VirtualSD.userRoot()
                    linked = true
                } else if !source.local && !source.portable && !SampleLibrary.onCard(source.directory) {
                    let local = try VirtualSD.userRoot()
                    if try SampleLibrary(local).knows(item.url) { origin = local; linked = true }
                }
                let mapped = destination.local && linked ? kit : try samples.kit(kit, from: origin, external: linked)
                if mapped.data != kit.data {
                    bytes = try kit.embeddedScenes.map { try mapped.document(scenes: $0) } ?? mapped.data
                }
            }
            writes.append(Write(input: item, previous: destination.entries[slot], slot: slot, leaf: leaf, bytes: bytes))
        }
        // Resolve every conflict and WAV before creating any files. Leave the WAVs
        // installed if an external change prevents a complete rollback.
        guard !writes.isEmpty else { return nil }
        var outputs: [KitFolder.Entry] = []
        guard destination.directory.resolvingSymlinksInPath().path == destination.directory.path,
              try SoundBank.directoryExists(destination.directory) else {
            throw StockKit.Failure("The destination project changed. Reopen it before copying.")
        }
        var retained: Error?
        try samples.install {
            var completed = [(Write, KitFolder.Entry)]()
            do {
                for write in writes {
                    try source.verify(write.input)
                    let target = try KitSaveTarget(directory: destination.directory, original: write.previous)
                    guard target.directory.path == destination.directory.path else { throw SoundBank.Issue.changed }
                    let out = try target.write(write.bytes, replacing: write.previous != nil, slot: write.slot, filename: write.leaf)
                    completed.append((write, out))
                    try destination.verify(out)
                    outputs.append(out)
                }
            } catch {
                let reason = error
                do {
                    try StockSaveDestination.withDirectoryLock(destination.directory) {
                        for (write, out) in completed.reversed() {
                            try destination.verify(out)
                    outputs.append(out)
                            if let old = write.previous {
                                if old.url == out.url { try old.data.write(to: old.url, options: .atomic) }
                                else {
                                    try old.data.write(to: old.url, options: .withoutOverwriting)
                                    try FileManager.default.removeItem(at: out.url)
                                }
                            } else { try FileManager.default.removeItem(at: out.url) }
                        }
                    }
                } catch {
                    retained = StockKit.Failure("Transfer interrupted. Check the destination before retrying. " + reason.localizedDescription)
                    return
                }
                throw reason
            }
        }
        if let retained { throw retained }
        let edit = KitEdit(destination, before: writes.compactMap(\.previous), after: outputs)
        if moving {
            let removal = KitEdit(source, before: writes.map(\.input), after: [])
            do { try removal.apply(reverse: false, protecting: protectedFile) }
            catch {
                try edit.apply(reverse: true, protecting: protectedFile)
                throw error
            }
            return KitAction(name: "Move", edits: [edit, removal])
        }
        return KitAction(name: "Copy", edits: [edit])
    }

}

@MainActor final class KitWorkspace: ObservableObject {
    @Published var panes: [KitShelf?] = [nil, nil]
    @Published var active = 0
    @Published var note = ""
    @Published var hover: String?
    @Published var reveal: [Int: Int] = [:]
    struct Clip {
        let shelf: KitShelf
        let items: [KitFolder.Entry]
        let edit: KitFolder.Entry?
        let cut: Bool
    }
    @Published var clip: Clip?
    @Published var undo: [KitAction] = []
    @Published var redo: [KitAction] = []

    func record(_ action: KitAction) {
        undo.append(action)
        if undo.count > 30 { undo.removeFirst() }
        redo.removeAll()
    }

    var restored = false
    let token = UUID().uuidString

    func selectAll() {
        guard let pane = panes[active] else { return }
        panes[active]?.selection = Set(pane.entries.keys)
        note = ""
    }

    func select(_ side: Int, _ row: Int) {
        guard var pane = panes[side], pane.entries[row] != nil || pane.target.free.contains(row) else { return }
        active = side
        note = ""
        let flags = NSEvent.modifierFlags
        if pane.entries[row] == nil {
            pane.selection = [row]
            pane.anchor = row
        } else if flags.contains(.shift), let first = pane.anchor {
            let rows = pane.rows
            if let a = rows.firstIndex(of: first), let b = rows.firstIndex(of: row) {
                pane.selection = Set(rows[min(a,b)...max(a,b)].filter { pane.entries[$0] != nil })
            }
        } else {
            if flags.contains(.command) {
                pane.selection = pane.selection.intersection(pane.entries.keys)
                pane.selection.formSymmetricDifference([row])
            }
            else { pane.selection = [row] }
            pane.anchor = row
        }
        panes[side] = pane
    }

    func open(_ url: URL, side: Int, create: Bool = false) throws {
        let pane = try KitShelf(url, create: create)
        panes[side] = pane
        UserDefaults.standard.set(pane.directory.path, forKey: "kitManagerFolder\(side)")
        note = pane.writable ? "" : "Loose files · Copy into a project to assign kit slots."
    }

    func rescan(_ side: Int, select: Set<Int> = []) throws {
        guard let old = panes[side] else { return }
        do {
            var pane = try KitShelf(old.directory)
            pane.selection = select.intersection(pane.entries.keys)
            panes[side] = pane
        } catch { panes[side] = nil; throw error }
    }
}

struct KitManager: View {
    @ObservedObject var audio: DrumAudio
    @ObservedObject var manager: ManagerSession
    @ObservedObject var state: KitWorkspace
    @Environment(\.dismiss) private var dismiss
    private var active: Int { state.active }
    private var source: KitShelf? { state.panes[active] }
    private var selected: [KitFolder.Entry] {
        guard let source else { return [] }
        return source.rows.filter { source.selection.contains($0) }.compactMap { source.entries[$0] }
    }
    private var editable: Bool {
        source?.writable == true && !selected.isEmpty && selected.allSatisfy {
            $0.slot != nil && $0.url != audio.currentFile?.url
        }
    }

    var body: some View {
        VStack(spacing: 10) {
            HStack(spacing: 1) { pane(0); Divider(); pane(1) }
            Divider()
            HStack {
                if manager.busy { ProgressView().controlSize(.small) }
                Text(message).font(.callout).lineLimit(2).help(message)
                Spacer()
            }.frame(minHeight: 20)
            HStack {
                Button(active == 0 ? "Copy →" : "← Copy") { copy(from: active, items: selected) }
                    .disabled(selected.isEmpty || state.panes[1-active]?.writable != true ||
                              source?.directory == state.panes[1-active]?.directory)
                    .help("Copy selected kits and their samples to the other pane")
                Button("Export Project…") { exportProject() }
                    .disabled(source?.local != true || source?.entries.isEmpty != false)
                Button("Select All") { state.selectAll() }.disabled(source?.entries.isEmpty != false)
                Button("Undo") { history() }.disabled(state.undo.isEmpty)
                    .help("Undo " + (state.undo.last?.name ?? "kit changes") + " (⌘Z)")
                Button("Load") { load() }.disabled(selected.count != 1 || audio.editingScene)
                Menu("More") {
                    Button("Copy   ⌘C") { handle(.copy) }.disabled(selected.isEmpty)
                    Button("Cut   ⌘X") { handle(.cut) }.disabled(!editable)
                    Button("Paste   ⌘V") { handle(.paste) }.disabled(state.clip == nil || !canPaste)
                    Button("Redo   ⇧⌘Z") { history(redo: true) }.disabled(state.redo.isEmpty)
                    Divider()
                    Button("Move…") { move() }.disabled(!editable || selected.count != 1 || source?.target.free.isEmpty != false)
                    Button("Rename…") { rename() }.disabled(!editable || selected.count != 1)
                    Button("Delete…   ⌘⌫", role: .destructive) { trash() }.disabled(!editable)
                }.fixedSize()
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction).tint(LXRStyle.accent)
            }
        }
        .onAppear { restore() }
    }

    private var message: String {
        if manager.busy { return manager.progress.isEmpty ? "Working…" : manager.progress }
        if !state.note.isEmpty { return state.note }
        if let slot = pasteSlot, let clip = state.clip {
            return "\(clip.cut ? "Move" : "Paste") \(clip.items.count) at slot \(String(format: "%03d", slot)) · ⌘V"
        }
        if let slot = pasteSlot, selected.isEmpty { return String(format: "Slot %03d · Empty", slot) }
        if source?.directory != nil && source?.directory == state.panes[1-active]?.directory {
            return "Both panes show the same project. Choose another project to copy kits."
        }
        if selected.isEmpty { return "Open a project or SD card. Drag a saved kit to a slot or select kits to copy." }
        if audio.dirty && selected.contains(where: { $0.url == audio.currentFile?.url }) {
            return "Copy includes current edits. The original stays open and unsaved."
        }
        let count = "\(selected.count) selected"
        if selected.contains(where: { $0.url == audio.currentFile?.url }) {
            return count + " · Open kit protected. Copy uses the saved version."
        }
        return count + (active == 0 ? " · Left → Right" : " · Right → Left") + " · ⌘C Copy   ⌘V Paste   ⌘⌫ Delete"
    }

    private func pane(_ side: Int) -> some View {
        let shelf = state.panes[side]
        return VStack(alignment: .leading, spacing: 7) {
            Rectangle().fill(active == side ? LXRStyle.accent : Color.secondary.opacity(0.35)).frame(height: 2)
            HStack {
                Text(shelf?.folder.projectTitle ?? (side == 0 ? "LOCAL" : "EXTERNAL"))
                    .font(.headline).lineLimit(1).truncationMode(.middle)
                if let shelf {
                    Text("\(shelf.entries.count)").foregroundStyle(.secondary)
                    if let first = shelf.folder.conflicts.keys.min() {
                        Button {
                            state.reveal[side] = first
                            resolve(shelf, side: side, index: first)
                        } label: {
                            Label(String(format: "%03d", first), systemImage: "exclamationmark.triangle")
                                .foregroundStyle(.orange)
                        }.buttonStyle(.plain).help("Resolve a kit slot conflict")
                    }
                    if shelf.folder.skipped > 0 {
                        Label("\(shelf.folder.skipped)", systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
                            .help("Unsupported files are excluded and preserved.")
                    }
                }
                Spacer()
                Button { perform { try state.rescan(side); audio.refreshKitList() } } label: {
                    Image(systemName: "arrow.clockwise")
                }.disabled(shelf == nil).help("Refresh project")
                Menu("Project") {
                    ForEach(audio.localProjects) { project in
                        Button("Local · " + project.name) {
                            perform { try state.open(audio.localFolder(project).source, side: side) }
                        }
                    }
                    Divider()
                    Button("New Local Project…") { newLocal(side) }
                    Button("Open External Project…") { choose(side) }
                    if let url = audio.externalKitPath {
                        Button("Current External Project") { perform { try state.open(url, side: side) } }
                    }
                    if let shelf {
                        Divider()
                        Button("Show in Finder") { NSWorkspace.shared.open(shelf.local ? shelf.directory : shelf.root) }
                        if let project = shelf.folder.project {
                            Button("Move Local Project to Trash…", role: .destructive) {
                                trashProject(project, side: side)
                            }
                            .disabled(manager.busy || audio.localProjects.count <= 1 || audio.kitFolder?.project?.id == project.id)
                        }
                    }
                }.fixedSize()
            }.padding(.horizontal, 8)
            HStack(spacing: 4) {
                Button { choose(side) } label: {
                    HStack {
                        Image(systemName: "folder")
                        Text(shelf?.local == true ? "Local · 128 slots" : shelf.map { "External · " + $0.root.path } ?? "Choose external folder or SD card…").lineLimit(1).truncationMode(.middle)
                        Spacer(minLength: 0)
                    }.frame(maxWidth: .infinity, alignment: .leading)
                }.help(shelf?.local == true ? "Choose an external project" : shelf?.root.path ?? "Select a project folder or card root")
                if let shelf, let volume = shelf.volume {
                    ManagerEjectButton(location: shelf.directory, volume: volume, audio: audio, model: manager, projects: state)
                }
            }.padding(.horizontal, 8)
            if let shelf {
                ScrollViewReader { reader in
                    ScrollView {
                        LazyVStack(spacing: 1) {
                            ForEach(shelf.rows, id: \.self) { index in
                                row(shelf, side: side, index: index).id(index)
                            }
                        }
                    }
                    .onChange(of: state.reveal[side]) { _, slot in
                        if let slot { reader.scrollTo(slot) }
                    }
                }.id(shelf.directory)
            } else {
                VStack(spacing: 12) {
                    Image(systemName: "folder").font(.largeTitle).foregroundStyle(.secondary)
                    Button("Open External Project…") { choose(side) }
                    Button("New Local Project…") { newLocal(side) }
                }.frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }.frame(minWidth: 0, maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .contentShape(Rectangle()).simultaneousGesture(TapGesture().onEnded { state.active = side })
    }

    private func row(_ shelf: KitShelf, side: Int, index: Int) -> some View {
        let item = shelf.entries[index]
        let id = "\(state.token):\(side):\(index)"
        let picked = shelf.selection.contains(index)
        let free = shelf.target.free.contains(index)
        let conflict = shelf.folder.conflicts[index]
        let label = HStack(spacing: 9) {
            Text(index < 128 ? String(format: "%03d", index) : "—")
                .monospacedDigit().foregroundStyle(.secondary).frame(width: 32)
            if conflict != nil {
                Text("Conflict").foregroundStyle(.orange)
                Spacer()
                Text("Resolve…").foregroundStyle(.orange)
            } else {
                Text(item?.name ?? (free ? "Empty" : "Unavailable"))
                    .foregroundStyle(item == nil ? .secondary : .primary).lineLimit(1)
            }
            Spacer()
            if let item {
                if item.url == audio.currentFile?.url {
                    if audio.dirty { Text("*").foregroundStyle(LXRStyle.accent).help("Copy includes current edits") }
                    Image(systemName: "lock").help("Open in the editor")
                }
                Text(KitFile.nativeStock(item.data) == nil ? "FREAKIT" : "LXR ORIGINAL")
                    .font(.caption2).foregroundStyle(.secondary)
            }
        }.padding(.horizontal, 8).frame(height: 26)
        .background(picked ? LXRStyle.accent.opacity(active == side ? 0.30 : 0.13) :
                    Color.primary.opacity(index.isMultiple(of: 2) ? 0.045 : 0))
        .overlay { if state.hover == id { Rectangle().stroke(LXRStyle.accent, lineWidth: 1) } }
        .contentShape(Rectangle())
        .help(conflict?.joined(separator: "\n") ?? item?.url.lastPathComponent ?? (free ? "Drop a kit here" : "Original file protected"))
        return Group {
            if conflict != nil {
                Button { resolve(shelf, side: side, index: index) } label: { label }.buttonStyle(.plain)
            } else if item != nil {
                label.onTapGesture(count: 2) {
                    if !audio.editingScene, let item { load(item, from: shelf) }
                }
                    .onTapGesture { state.select(side, index) }
                    .contextMenu {
                        Button("Load") { if let item { load(item, from: shelf) } }.disabled(audio.editingScene)
                        Button("Copy   ⌘C") { selectContext(side, index); handle(.copy) }
                        if state.clip != nil && shelf.writable && index < 128 {
                            Button("Paste   ⌘V") { selectOne(side, index); handle(.paste) }
                        }
                        if let item, item.url != audio.currentFile?.url, shelf.writable, item.slot != nil {
                            Button("Cut   ⌘X") { selectContext(side, index); handle(.cut) }
                            Button("Move…") { selectOne(side, index); move() }.disabled(shelf.target.free.isEmpty)
                            Button("Rename…") { selectOne(side, index); rename() }
                            Button("Delete…   ⌘⌫", role: .destructive) { selectContext(side, index); handle(.trash) }
                        }
                    }
                    .draggable(id) {
                        let count = picked ? shelf.selection.count : 1
                        Text((item?.shortTitle ?? "") + (count > 1 ? "  ·  \(count) kits" : "")).padding(6)
                    }
            } else if free {
                label.onTapGesture { state.select(side, index) }
                    .contextMenu {
                        Button("Paste   ⌘V") { selectOne(side, index); handle(.paste) }.disabled(state.clip == nil)
                    }
            } else { label }
        }.dropDestination(for: String.self) { payload, _ in
            guard shelf.portable, index < 128, item != nil || free, let token = payload.first else { return false }
            return drop(token, side: side, slot: index)
        } isTargeted: { hovering in
            if hovering { state.hover = id } else if state.hover == id { state.hover = nil }
        }
    }

    private func restore() {
        guard !state.restored else { return }
        state.restored = true
        try? audio.reloadProjects()
        for side in 0...1 {
            let path = UserDefaults.standard.string(forKey: "kitManagerFolder\(side)")
            let saved = path.map { URL(fileURLWithPath: $0, isDirectory: true) }
            let url = side == 0 ? audio.preferredLocalFolder()?.source : audio.externalKitPath ?? saved
            if let url { try? state.open(url, side: side) }
        }
        if state.panes[1]?.local == true { state.panes[1] = nil }
        if state.panes[1] == nil, let url = manager.sides[1].root,
           FileManager.default.fileExists(atPath: url.appendingPathComponent("PROJ00").path) {
            try? state.open(url, side: 1)
        }
    }

    private func perform(_ body: () throws -> Void) {
        guard !manager.busy else { return }
        state.note = ""
        do { try body() } catch { state.note = error.localizedDescription }
    }

    private func newLocal(_ side: Int) {
        perform {
            if let folder = try audio.createLocalProject() { try state.open(folder.source, side: side) }
        }
    }

    private func trashProject(_ project: StoredProject, side: Int) {
        guard state.panes[side]?.folder.project == project, audio.kitFolder?.project?.id != project.id,
              KitConfirmation.ask("Move “\(project.name)” to Trash?",
                                  detail: "This moves the entire local project and all its kits to Trash. Shared samples stay in your library.",
                                  action: "Move to Trash") else { return }
        perform {
            try audio.trashLocalProject(project)
            state.undo.removeAll { $0.edits.contains { $0.directory == state.panes[side]?.directory } }
            state.redo.removeAll()
            if state.clip?.shelf.directory == state.panes[side]?.directory { state.clip = nil }
            for index in state.panes.indices where state.panes[index]?.folder.project?.id == project.id {
                state.panes[index] = nil
                state.reveal[index] = nil
                UserDefaults.standard.removeObject(forKey: "kitManagerFolder\(index)")
            }
            if let folder = audio.preferredLocalFolder(), folder.source != state.panes[1-side]?.directory {
                try state.open(folder.source, side: side)
            }
        }
    }

    private func choose(_ side: Int) {
        perform {
            guard let url = try KitProjectDestination.chooseExternal(allowLoose: true) else { return }
            try state.open(url, side: side)
            state.active = state.panes[1-side]?.selection.isEmpty == false ? 1-side : side
        }
    }

    private func exportProject() {
        guard let source, source.local else { return }
        let from = active
        perform {
            guard source.folder.skipped == 0 else {
                throw StockKit.Failure("Unsupported files in this project. Select the readable kits and use Copy.")
            }
            guard let url = try KitProjectDestination.chooseExternal(exporting: source.folder.projectTitle) else { return }
            try state.open(url, side: 1-from)
            guard state.panes[1-from]?.local == false else { throw SoundBank.Issue.changed }
            copy(from: from, items: source.rows.compactMap { source.entries[$0] })
        }
    }

    private func refresh(_ side: Int, slots: [Int] = []) throws {
        audio.refreshKitList()
        try state.rescan(side, select: Set(slots))
        if state.panes[side]?.directory == state.panes[1-side]?.directory { try state.rescan(1-side) }
        state.reveal[side] = slots.first
    }

    private func load() {
        guard let source, let item = selected.first else { return }
        load(item, from: source)
    }

    private func selectOne(_ side: Int, _ index: Int) {
        state.active = side
        state.panes[side]?.selection = [index]
        state.panes[side]?.anchor = index
    }

    private func load(_ item: KitFolder.Entry, from source: KitShelf) {
        perform {
            try source.verify(item)
            if try audio.loadManagedKit(item, folder: source.folder) { dismiss() }
        }
    }

    private func drop(_ token: String, side: Int, slot: Int?) -> Bool {
        let parts = token.split(separator: ":")
        guard parts.count == 3, parts[0] == state.token, let from = Int(parts[1]), (0...1).contains(from),
              let row = Int(parts[2]), let pane = state.panes[from], let item = pane.entries[row] else { return false }
        let items = pane.selection.contains(row) ? pane.rows.filter { pane.selection.contains($0) }.compactMap { pane.entries[$0] } : [item]
        guard let slot, let offset = items.firstIndex(where: { $0.url == item.url }) else { return false }
        let start = slot - offset
        guard start >= 0, start + items.count <= 128 else {
            state.note = "The whole selection must fit in slots 000–127."
            return false
        }
        let moving = pane.directory == state.panes[side]?.directory
        perform {
            let edit = try moving ? nil : editedItem(items)
            transfer(pane, items: items, edit: edit, to: side, start: start, moving: moving)
        }
        return true
    }

    private var pasteSlot: Int? {
        guard let source, source.selection.count == 1, let slot = source.selection.first, slot < 128 else { return nil }
        return slot
    }

    private var canPaste: Bool { source?.writable == true && pasteSlot != nil }

    private func selectContext(_ side: Int, _ row: Int) {
        if state.panes[side]?.selection.contains(row) == true { state.active = side }
        else { selectOne(side, row) }
    }

    private func editedItem(_ items: [KitFolder.Entry]) throws -> KitFolder.Entry? {
        try items.contains(where: { $0.url == audio.currentFile?.url }) ? audio.editedKitForTransfer() : nil
    }

    func handle(_ command: ManagerClipboardKeys.Command) {
        guard !manager.busy else { return }
        switch command {
        case .all: state.selectAll()
        case .undo: history()
        case .redo: history(redo: true)
        case .trash:
            if editable { trash() }
            else { state.note = "Select saved kits. The open kit is protected." }
        case .copy, .cut:
            guard let source, !selected.isEmpty else { state.note = "Select kits to copy."; return }
            let cut = command == .cut
            guard !cut || editable else { state.note = "Open kits and loose files can only be copied."; return }
            perform {
                let items = selected
                state.clip = KitWorkspace.Clip(shelf: source, items: items, edit: try editedItem(items), cut: cut)
                state.note = "\(items.count) selected · Choose a destination slot and press ⌘V."
            }
        case .paste, .move:
            guard let clip = state.clip else { state.note = "Copy kits first with ⌘C."; return }
            guard canPaste, let slot = pasteSlot else { state.note = "Select one destination slot."; return }
            transfer(clip.shelf, items: clip.items, edit: clip.edit, to: active, start: slot,
                     moving: clip.cut || command == .move, fromClipboard: true)
        case .folder: break
        }
    }

    private func history(redo: Bool = false) {
        guard let action = redo ? state.redo.last : state.undo.last else {
            state.note = redo ? "Nothing to redo." : "Nothing to undo."
            return
        }
        perform {
            try action.apply(reverse: !redo, protecting: audio.currentFile?.url)
            if redo { state.undo.append(state.redo.removeLast()) }
            else { state.redo.append(state.undo.removeLast()) }
            audio.refreshKitList()
            for side in state.panes.indices {
                guard let edit = action.edits.first(where: { $0.directory == state.panes[side]?.directory }) else { continue }
                let slots = (redo ? edit.after : edit.before).compactMap(\.slot)
                try state.rescan(side, select: Set(slots))
                state.reveal[side] = slots.first
            }
            state.note = (redo ? "Redone · " : "Undone · ") + action.name
        }
    }

    private func copy(from: Int, items: [KitFolder.Entry]) {
        guard let pane = state.panes[from] else { return }
        perform { transfer(pane, items: items, edit: try editedItem(items), to: 1-from, start: nil, moving: false) }
    }

    private func transfer(_ pane: KitShelf, items: [KitFolder.Entry], edit: KitFolder.Entry?,
                          to side: Int, start: Int?, moving: Bool, fromClipboard: Bool = false) {
        guard !manager.busy, !items.isEmpty, let target = state.panes[side] else { return }
        let transfer = KitTransfer(source: pane, destination: target, protectedFile: audio.currentFile?.url,
                                   edited: edit, moving: moving)
        let resolver = PresetConflict.onMain(audio.presetResolver(items.count > 1, kits: true))
        manager.busy = true
        manager.progress = (moving ? "Moving" : "Copying") + " kits and referenced WAVs…"
        state.note = ""
        state.reveal[side] = nil
        Task {
            defer { manager.busy = false; manager.progress = "" }
            do {
                let result = try await Task.detached(priority: .userInitiated) {
                    try transfer.transfer(items, startingAt: start, resolve: resolver)
                }.value
                guard let action = result, let destination = action.edits.first else { state.note = "No kits transferred."; return }
                state.record(action)
                if moving && fromClipboard { state.clip = nil }
                let slots = destination.after.compactMap(\.slot)
                try refresh(side, slots: slots)
                if moving && state.panes[1-side]?.directory == pane.directory && pane.directory != target.directory {
                    try state.rescan(1-side)
                }
                state.active = fromClipboard || moving ? side : 1-side
                state.note = (moving ? "Moved" : "Copied") + " \(slots.count) of \(items.count) to " + target.folder.projectTitle
            } catch {
                try? refresh(side)
                state.note = error.localizedDescription
            }
        }
    }

    private func resolve(_ shelf: KitShelf, side: Int, index: Int) {
        perform {
            let items = shelf.conflictItems(index)
            guard !items.isEmpty else { throw StockKit.Failure("No readable kits in this slot. Check the files in Finder.") }
            let full = shelf.target.free.isEmpty
            let alert = NSAlert()
            alert.messageText = String(format: "Slot %03d · Conflict", index)
            alert.informativeText = full
                ? "All 128 slots are occupied. Choose one conflicting kit to move to Trash."
                : "Choose a kit to move to an empty slot. The other files stay here."
            let files = NSPopUpButton()
            for item in items { files.addItem(withTitle: "\(item.name) · \(item.url.lastPathComponent)") }
            let slots = NSPopUpButton()
            for slot in shelf.target.free {
                slots.addItem(withTitle: String(format: "To slot %03d", slot))
                slots.lastItem?.tag = slot
            }
            let stack = NSStackView(views: full ? [files] : [files, slots])
            stack.orientation = .vertical
            stack.alignment = .leading
            for view in stack.arrangedSubviews { view.widthAnchor.constraint(equalToConstant: 290).isActive = true }
            stack.setFrameSize(stack.fittingSize)
            alert.accessoryView = stack
            alert.addButton(withTitle: full ? "Move to Trash…" : "Move")
            alert.addButton(withTitle: "Cancel")
            guard alert.runModal() == .alertFirstButtonReturn, items.indices.contains(files.indexOfSelectedItem) else { return }
            let item = items[files.indexOfSelectedItem]
            if full && !KitConfirmation.ask("Move “\(item.url.lastPathComponent)” to Trash?",
                detail: "The other files will be kept.", action: "Move to Trash") { return }
            let destination = full ? nil : slots.selectedItem?.tag
            let action = try shelf.resolveConflict(item, to: destination)
            try action.apply(reverse: false, protecting: audio.currentFile?.url)
            state.record(action)
            state.active = side
            try refresh(side, slots: [destination ?? index])
        }
    }

    private func move() {
        guard let source, let item = selected.first else { return }
        let popup = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 240, height: 26), pullsDown: false)
        for slot in source.target.free {
            popup.addItem(withTitle: String(format: "%03d · Empty", slot))
            popup.lastItem?.tag = slot
        }
        let alert = NSAlert()
        alert.messageText = "Move “\(item.name)” to slot"
        alert.accessoryView = popup
        alert.addButton(withTitle: "Move")
        alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn, let slot = popup.selectedItem?.tag else { return }
        perform {
            transfer(source, items: [item], edit: nil, to: active, start: slot, moving: true)
        }
    }

    private func rename() {
        guard let source, let item = selected.first else { return }
        let alert = NSAlert()
        alert.messageText = "Rename kit · \(item.shortTitle)"
        let field = NSTextField(frame: NSRect(x: 0, y: 0, width: 240, height: 24))
        field.stringValue = item.name
        field.formatter = DisplayNameFormatter(8)
        let hint = NSTextField(labelWithString: "1–8 characters · ASCII only, no accents")
        hint.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        hint.textColor = .secondaryLabelColor
        let accessory = NSStackView(views: [field, hint])
        accessory.orientation = .vertical
        accessory.alignment = .leading
        accessory.spacing = 4
        field.widthAnchor.constraint(equalToConstant: 240).isActive = true
        accessory.setFrameSize(accessory.fittingSize)
        alert.accessoryView = accessory
        alert.addButton(withTitle: "Rename")
        alert.addButton(withTitle: "Cancel")
        alert.window.initialFirstResponder = field
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        perform {
            let renamed = try source.rename(item, to: field.stringValue.trimmingCharacters(in: .whitespaces), protecting: audio.currentFile?.url)
            state.record(KitAction(name: "Rename", edits: [KitEdit(source, before: [item], after: [renamed])]))
            try refresh(active, slots: item.slot.map { [$0] } ?? [])
        }
    }

    private func trash() {
        guard let source, editable else { return }
        let items = selected
        let detail = items.prefix(5).map(\.shortTitle).joined(separator: "\n") + (items.count > 5 ? "\n…" : "")
        let title = items.count == 1 ? "Move kit to Trash?" : "Move \(items.count) kits to Trash?"
        guard KitConfirmation.ask(title,
            detail: (source.local ? source.folder.projectTitle : source.directory.path) + "\n\n" + detail + "\n\nWAV files will be kept.", action: "Move to Trash") else { return }
        perform {
            var removed: [KitFolder.Entry] = []
            defer {
                if !removed.isEmpty {
                    state.record(KitAction(name: "Delete", edits: [KitEdit(source, before: removed, after: [])]))
                }
                try? refresh(active)
            }
            try StockSaveDestination.withDirectoryLock(source.directory) {
                for item in items { try source.editable(item, protecting: audio.currentFile?.url) }
                for item in items {
                    try FileManager.default.trashItem(at: item.url, resultingItemURL: nil)
                    removed.append(item)
                }
            }
        }
    }
}
