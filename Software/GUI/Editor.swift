import SwiftUI
import AVFoundation
import AppKit
import UniformTypeIdentifiers

struct FirmwareKitExport {
    let fileName: String
    let kit: Data
    let requiredModules: [String]
    func includeSamples(in folder: URL) throws {
        let loaded = try KitFile(data: kit, parameterCount: Int(lxr_mac_kit_count()))
        let lib = SampleLibrary(try VirtualSD.userRoot())
        let plan = SampleTransfer(folder)
        for key in Set(SampleLibrary.voices(loaded).values) {
            _ = try plan.add(lib.resolve(key, external: true), preferred: key, exact: true)
        }
        try plan.install {}
    }
}

struct SoundParameter: Identifiable, Equatable {
    let id: Int
    let section: Int
    let label: String
    let maximum: Int
    let options: [String]
    var technoIndex: Int? = nil
    var modularHatIndex: Int? = nil
    var hatEQ: UInt32 = UInt32(MH_EQ_CONTINUOUS)
    var clapIndex: Int? = nil
    var optionValues: [Int]? = nil
    var displayCenter: Int? = nil
    var displaysPercent = false
    var displayScale = 1.0
    var delayModeID: Int? = nil
    var minimum = 0
}

struct MasterFXSlot: Identifiable {
    let id: Int
    let type: UInt32
    let amount: SoundParameter?
}

struct LFOParameters {
    let frequency: SoundParameter
    let waveform: SoundParameter
    let phaseOffset: SoundParameter
    let retrigger: SoundParameter
}

enum SoundEditSection: Int {
    case oscillator, amplitude, modulation, fm, click, filter, mix
}

private final class RandomizerSession {
    let state: OpaquePointer

    init?() {
        guard let state = lxr_randomizer_create(UInt32.random(in: 1...UInt32.max)) else { return nil }
        self.state = state
    }

    deinit { lxr_randomizer_destroy(state) }
}

@MainActor
final class DrumAudio: ObservableObject {
#if FREAKIT_EURO_STANDARD
    private static let highestEngine = Int(ASB_ENGINE)
#else
    private static let highestEngine = Int(ACP_ENGINE)
#endif
    let names = (0...DrumAudio.highestEngine).map { id in
        rack_instrument(UInt32(id)).map { String(cString: $0.pointee.name) } ?? ""
    }
    let plugin: PluginSession?
    private var pluginRevision: UInt32?
    private let nativeParameters: [[SoundParameter]]
    let lfos: [LFOParameters]
    private let legacyPerformanceFX: [SoundParameter] = ["DJ Filter", "Resonance (DJ)", "Drive", "Crush"].enumerated().map { index, label in
        let id = lxr_mac_performance_fx_parameter(Int32(index))
        return SoundParameter(id: Int(id), section: 6, label: label, maximum: Int(lxr_mac_max(id)),
                              options: [], displayCenter: index == 0 ? 100 : nil)
    }
    var cpuWarning: Bool {
        (plugin?.parameter(PluginSession.cpuWarning) ?? lxr_mac_cpu_warning()) != 0
    }
    private static let sampleRateReducerType = UInt32(LXR_MASTER_SAMPLE_RATE_REDUCER)
    private let masterFXTypes: [(UInt32, String)] = (0..<UInt32(LXR_MASTER_TYPE_COUNT)).compactMap { type in
        guard let name = lxr_master_fx_definition(type)?.pointee.name else { return nil }
        return (type, String(cString: name))
    }
    var sampleRateReducer: SoundParameter {
        let parameter = master[0]
        return SoundParameter(id: parameter.id, section: parameter.section, label: "Sample Rate Reducer",
                              maximum: parameter.maximum, options: [])
    }
    var masterFXSlots: [MasterFXSlot] { masterFXSlots(in: kit.parameters) }
    var hasSampleRateReducerSlot: Bool { masterFXSlots.contains { $0.type == Self.sampleRateReducerType } }

    func masterFXTypes(for slot: MasterFXSlot) -> [(UInt32, String)] {
        var choices = masterFXTypes.filter {
            $0.0 == slot.type || ($0.0 != UInt32(LXR_MASTER_DRIVE) &&
                MasterFxKit_panel_can_assign(kit.parameters, UInt32(slot.id), $0.0) != 0)
        }
        if MasterFxKit_duplicate(kit.parameters, UInt32(slot.id)) != 0,
           let index = choices.firstIndex(where: { $0.0 == slot.type }) {
            choices[index].1 += " (duplicate, bypassed)"
        }
        // Retain the old assignment only for existing projects. On the module
        // sample rate is global and does not occupy a Master FX slot.
        if slot.type == Self.sampleRateReducerType {
            choices.append((Self.sampleRateReducerType, sampleRateReducer.label))
        } else if lxr_master_fx_definition(slot.type) == nil {
            choices.append((slot.type, "N/A (bypassed)"))
        }
        return choices
    }

    private func masterFXSlots(in bytes: [UInt8]) -> [MasterFXSlot] {
        let custom = MasterFxKit_has(bytes) != 0
        return (0..<Int(LXR_MASTER_SLOTS)).compactMap { column -> MasterFXSlot? in
            let slot = Int(MasterFxKit_panel_slot(bytes, UInt32(column)))
            guard slot < Int(LXR_MASTER_SLOTS) else { return nil }
            let type = MasterFxKit_type(bytes, UInt32(slot))
            if type == Self.sampleRateReducerType {
                return MasterFXSlot(id: slot, type: type, amount: sampleRateReducer)
            }
            if !custom {
                let enabled = type != UInt32(LXR_MASTER_OFF) && lxr_master_fx_definition(type) != nil
                return MasterFXSlot(id: slot, type: type, amount: enabled ? legacyPerformanceFX[slot] : nil)
            }
            guard type != UInt32(LXR_MASTER_OFF), MasterFxKit_duplicate(bytes, UInt32(slot)) == 0,
                  let label = lxr_master_fx_definition(type)?.pointee.name else {
                return MasterFXSlot(id: slot, type: type, amount: nil)
            }
            let id = lxr_mac_master_fx_parameter(Int32(slot))
            let bipolar = lxr_master_fx_bipolar(type) != 0
            let amount = SoundParameter(id: Int(id), section: 6, label: String(cString: label),
                                        maximum: Int(lxr_mac_max(id)), options: [],
                                        displayCenter: bipolar ? 100 : nil,
                                        displayScale: bipolar ? 1 : 0.5)
            return MasterFXSlot(id: slot, type: type, amount: amount)
        }
    }

    func setMasterFXType(_ type: UInt32, slot: Int) {
        guard !editingScene, (0..<Int(LXR_MASTER_SLOTS)).contains(slot),
              MasterFxKit_type(kit.parameters, UInt32(slot)) != type else { return }
        guard MasterFxKit_panel_can_assign(kit.parameters, UInt32(slot), type) != 0 else { return }
        let previousKit = kit
        let wasDirty = dirty
        kit.setMasterFXType(type, slot: slot)
        refreshValues()
        dirty = true
        if plugin == nil {
            lxr_mac_publish_master_fx(kit.parameters)
            persist(nativeWorking: true)
        } else if !persist(nativeWorking: true) {
            kit = previousKit
            dirty = wasDirty
            refreshValues()
            status = "Could not apply the Master FX slot to this VST3 instance"
        }
    }
    @Published private(set) var engines = Array(0..<6)
    @Published private var fxSelections: [Int: ComponentLibrary.Entry] = [:]

    @Published private(set) var soundBank = "A"
    // Historical .fkbank labels are round-trip metadata only. Never change legacy preferences.
    private func archiveLabel(_ bank: String) -> String {
        UserDefaults.standard.string(forKey: "FreakitArchiveLabel." + bank)
            ?? (UserDefaults.standard.dictionary(forKey: "FreakitSoundBankNames")?[bank] as? String) ?? ""
    }

    func selectSoundBank(_ bank: String) {
        guard ComponentLibrary.banks.contains(bank), bank != soundBank else { return }
        soundBank = bank
        soundSelections.removeAll()
    }

    private func pickBank(_ title: String, detail: String) -> String? {
        let dialog = NSAlert()
        dialog.messageText = title
        dialog.informativeText = detail
        let picker = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 280, height: 26), pullsDown: false)
        for bank in ComponentLibrary.banks {
            picker.addItem(withTitle: bank)
        }
        picker.selectItem(at: ComponentLibrary.banks.firstIndex(of: soundBank) ?? 0)
        dialog.accessoryView = picker
        dialog.addButton(withTitle: "Continue")
        dialog.addButton(withTitle: "Cancel")
        guard dialog.runModal() == .alertFirstButtonReturn else { return nil }
        return ComponentLibrary.banks[picker.indexOfSelectedItem]
    }

    private func localBank() throws -> SoundBank {
        guard let root = sharedPresets?.root else { throw SoundBank.Issue.invalid }
        var snapshot = try LibraryTransaction.withLock(root: root) { try SoundBank.read(root: root, bank: soundBank) }
        guard snapshot.count > 0 else { throw StockKit.Failure("Bank \(soundBank) is empty. Save a sound first.") }
        snapshot.name = archiveLabel(soundBank)
        return snapshot
    }

    func exportAllSoundBanks() {
        guard let library = sharedPresets?.root else { return }
        let dialog = NSOpenPanel()
        dialog.title = "Export All Sound Banks"
        dialog.message = "Choose a folder or the SD card root. FREAKIT reads FKPRESET. The original LXR firmware only reads complete kits."
        dialog.prompt = "Choose Destination"
        dialog.canChooseFiles = false
        dialog.canChooseDirectories = true
        dialog.canCreateDirectories = true
        guard dialog.runModal() == .OK, let chosen = dialog.url else { return }
        do {
            let dest = try SoundBankExport.Destination(chosen, library: library)
            if dest.pending {
                try offerBankRecovery(dest)
                return
            }
            let plan = try SoundBankExport(dest)
            let summary = NSAlert()
            summary.messageText = plan.changes.isEmpty && plan.samples.count == 0 ? "All sounds are already up to date" : "Export all sound banks?"
            summary.informativeText = """
            \(plan.bankCount) nonempty banks · \(plan.total) sounds
            New: \(plan.changes.count - plan.conflicts.count)    Conflicts: \(plan.conflicts.count)    Identical: \(plan.skipped)

            \(dest.presets.path)

            Each replacement requires confirmation. Other presets stay in place. Referenced WAV files are included in SAMPLES.
            """
            guard !plan.changes.isEmpty || plan.samples.count > 0 else { summary.addButton(withTitle: "OK"); summary.runModal(); return }
            summary.addButton(withTitle: plan.conflicts.isEmpty ? "Export" : "Review Replacements…")
            summary.addButton(withTitle: "Cancel")
            guard summary.runModal() == .alertFirstButtonReturn else { return }
            var approved = Set<URL>()
            for item in plan.conflicts {
                guard let original = item.original else { continue }
                let old = try item.label(original)
                let new = try item.label(item.incoming)
                let url = item.url(dest.root)
                guard KitConfirmation.ask("Replace “\(old)” with “\(new)”?",
                    detail: "Bank \(item.bank) · \(item.id) · \(item.filename)\n\n\(url.path)\n\nCancel stops the entire export before any files are written.") else { return }
                approved.insert(url)
            }
            do {
                try plan.write(approved: approved)
            } catch {
                let alert = NSAlert()
                alert.messageText = "Export did not finish"
                alert.informativeText = "\(error.localizedDescription)\n\nSome files may have changed. Reconnect the same card and choose Export → All sound banks again to check for recovery.\n\n\(dest.presets.path)"
                alert.runModal()
                if dest.pending { try offerBankRecovery(dest) }
                return
            }
            let result = NSAlert()
            result.messageText = "Sound banks exported and verified"
            result.informativeText = "Written: \(plan.changes.count)    Skipped: \(plan.skipped)\n\n\(dest.presets.path)\n\nReferenced WAV files are included in SAMPLES."
            result.runModal()
        } catch { NSAlert(error: error).runModal() }
    }

    private func offerBankRecovery(_ destination: SoundBankExport.Destination) throws {
        guard KitConfirmation.ask("Recover an interrupted export?",
             detail: "Restore replaced sounds and remove new sounds from the interrupted transfer. If a sound has since changed, recovery will stop.\n\n\(destination.presets.path)", action: "Restore") else { return }
        try SoundBankExport.recover(destination) { item in
            KitConfirmation.ask(item.original == nil ? "Remove exported preset?" : "Restore previous preset?", detail: item.output(destination.root).path)
        }
        let result = NSAlert()
        result.messageText = "Previous sounds restored"
        result.informativeText = "Run Export → All sound banks again to start a new transfer."
        result.runModal()
    }

    func exportPresets(_ manager: ManagerSession) {
        let dialog = NSAlert()
        dialog.messageText = "Export"
        let picker = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 405, height: 26), pullsDown: false)
        var actions: [() -> Void] = []
        func add(_ title: String, _ action: @escaping () -> Void) {
            picker.addItem(withTitle: title)
            actions.append(action)
        }
        add("All sound banks → Folder or SD", exportAllSoundBanks)
        if virtualSDAvailable { add("Entire library → New folder…") { self.exportLibrary(manager) } }
        add("Sound bank " + soundBank + " → .fkbank", exportSoundBank)
        if let sound = soundSelections[selected], sound.bank == soundBank, soundTitle != "LOAD SOUND" {
            add("Saved sound · " + sound.name + " → .CMP") { self.exportComponent(sound) }
        }
        if stockKit == nil {
            for (bus, fx) in fxSelections.sorted(by: { $0.key < $1.key }) {
                add("Saved FX " + String(bus + 1) + " · " + fx.name + " → .CMP") { self.exportComponent(fx) }
            }
        }
        add("Sound bank " + soundBank + " → SD", exportBankToSD)
        if actions.count == 1 { actions[0](); return }
        dialog.accessoryView = picker
        dialog.addButton(withTitle: "Continue")
        dialog.addButton(withTitle: "Cancel")
        if dialog.runModal() == .alertFirstButtonReturn { actions[picker.indexOfSelectedItem]() }
    }

    func exportComponent(_ entry: ComponentLibrary.Entry) {
        do {
            let dialog = NSSavePanel()
            dialog.title = "Export saved preset"
            dialog.allowedContentTypes = [UTType(filenameExtension: "cmp") ?? .data]
            dialog.nameFieldStringValue = entry.name.replacingOccurrences(of: "/", with: "_") + ".cmp"
            guard dialog.runModal() == .OK, let url = dialog.url else { return }
            guard SDName.slot(url.lastPathComponent, LXR_SD_PRESET) == nil else {
                throw StockKit.Failure("Use a name without a slot number for a separate preset. Bank exports assign filenames automatically.")
            }
            try VirtualSD.ensureLocalExport(url)
            let plan = SampleTransfer(url.deletingLastPathComponent())
            let data = try plan.preset(entry.checkedBytes(), from: VirtualSD.userRoot(), external: true)
            try plan.install { try data.write(to: url, options: .atomic) }
        } catch { NSAlert(error: error).runModal() }
    }

    func exportSoundBank() {
        do {
            let bank = try localBank()
            let dialog = NSSavePanel()
            dialog.title = "Export One Bank for Freakit Editor"
            dialog.message = "\(soundBank) · \(bank.count) sounds across all instruments. Referenced WAV files are included in SAMPLES."
            dialog.allowedContentTypes = [UTType(filenameExtension: "fkbank") ?? .data]
            dialog.nameFieldStringValue = "Freakit Bank \(soundBank).fkbank"
            guard dialog.runModal() == .OK, let url = dialog.url else { return }
            try VirtualSD.ensureLocalExport(url)
            let plan = SampleTransfer(url.deletingLastPathComponent())
            let portable = try plan.bank(bank, from: VirtualSD.userRoot(), external: true)
            try plan.install { try JSONEncoder().encode(portable).write(to: url, options: .atomic) }
        } catch { NSAlert(error: error).runModal() }
    }

    var presetRoot: URL? { sharedPresets?.root }

    func importManagedPreset(_ entry: ComponentLibrary.Entry) throws {
        guard let root = presetRoot, let bank = pickBank("Import preset", detail: entry.name) else { return }
        _ = try entry.checkedBytes()
        if try ComponentLibrary.importFile(entry.url, root: root, bank: bank, allowFX: stockKit == nil, resolve: resolvePresetSlot,
                approve: { KitConfirmation.ask("Replace saved preset?", detail: $0.path) }) {
            selectSoundBank(bank)
            soundSelections.removeAll()
            fxSelections.removeAll()
            status = "Imported " + entry.name + " into bank " + bank
        }
    }

    func resolvePresetSlot(_ existing: URL, _ incoming: URL, _ free: Int?) -> VirtualSD.SlotChoice {
        presetResolver(false)(existing, incoming, free)
    }

    func presetResolver(_ multiple: Bool) -> VirtualSD.ResolveSlot {
        presetResolver(multiple, kits: false)
    }

    func presetResolver(_ multiple: Bool, kits: Bool) -> VirtualSD.ResolveSlot {
        PresetConflict.batch { existing, incoming, free, apply in
            let dialog = NSAlert()
            dialog.messageText = kits ? "This kit slot is occupied" : "This preset slot is occupied"
            dialog.informativeText = "Destination: " + existing.pathComponents.suffix(3).joined(separator: "/")
                + "\nIncoming: " + incoming.lastPathComponent
            if multiple {
                dialog.showsSuppressionButton = true
                dialog.suppressionButton?.title = kits ? "Apply to all remaining kit conflicts" : "Apply to all remaining preset conflicts"
                dialog.suppressionButton?.state = .off
            }
            dialog.addButton(withTitle: "Skip")
            dialog.addButton(withTitle: "Replace")
            dialog.addButton(withTitle: "Cancel transfer")
            if let free { dialog.addButton(withTitle: "Keep both · slot " + String(free)) }
            let response = dialog.runModal()
            apply = multiple && dialog.suppressionButton?.state == .on
            switch response {
            case .alertFirstButtonReturn: return .skip
            case .alertSecondButtonReturn: return .replace
            case .alertThirdButtonReturn: return .cancel
            default: return response.rawValue == NSApplication.ModalResponse.alertFirstButtonReturn.rawValue + 3 && free != nil ? .keepBoth : .cancel
            }
        }
    }

    func managedSoundPreview(_ bytes: Data?) {
        var packet = Data()
        if let bytes {
            guard let (library, _) = component(nil), let preset = try? library.decode(bytes),
                  stockKit == nil || applyingStockSound(preset) != nil else { return }
            packet = Data([UInt8(selected)]) + bytes
        }
        if let plugin { _ = plugin.write(PluginSession.soundPreview, packet) }
        else { _ = lxr_mac_preview_sound(Array(packet), UInt32(packet.count)) }
    }

    func refreshManagedPresets() {
        soundSelections.removeAll()
        fxSelections.removeAll()
        soundChoices.removeAll()
    }

    func importSoundBank(_ manager: ManagerSession) {
        guard let root = sharedPresets?.root else { return }
        let dialog = NSOpenPanel()
        dialog.title = "Import"
        dialog.prompt = "Continue"
        dialog.canChooseDirectories = true
        dialog.canChooseFiles = true
        dialog.message = "Choose an entire library folder, a bank folder or .fkbank for all engines, or a .CMP for one preset."
        dialog.allowedContentTypes = ["fkbank", "cmp"].compactMap { UTType(filenameExtension: $0) }
        guard dialog.runModal() == .OK, let url = dialog.url else { return }
        do {
            if try url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory == true {
                if let archive = VirtualSD.libraryArchive(at: url) {
                    try importManagedLibrary(archive, manager: manager)
                    return
                }
                let folder = try SoundBank.importFolder(url, library: root)
                let letter: String
                if let selected = folder.bank {
                    letter = selected
                } else {
                    guard let selected = pickBank("Import a whole bank", detail: "Choose the source bank across all engines.\n" + folder.root.path) else { return }
                    letter = selected
                }
                let incoming = try SoundBank.read(root: folder.root, bank: letter)
                try transferBank(incoming, from: folder.root, to: root, onCard: false, source: "Bank " + letter)
            } else if url.pathExtension.lowercased() == "cmp" {
                guard let bank = pickBank("Import preset", detail: url.lastPathComponent) else { return }
                let loaded = try ComponentLibrary.importFile(url, root: root, bank: bank, allowFX: stockKit == nil, resolve: resolvePresetSlot) { old in
                    KitConfirmation.ask("Replace saved preset?", detail: old.path)
                }
                if loaded { selectSoundBank(bank); soundSelections.removeAll(); fxSelections.removeAll() }
            } else {
                try transferBank(SoundBank.readFile(url), from: url.deletingLastPathComponent(), to: root, onCard: false, source: url.lastPathComponent)
            }
        }
        catch { NSAlert(error: error).runModal() }
    }

    func exportBankToSD() {
        guard let root = sharedPresets?.root else { return }
        let dialog = NSOpenPanel()
        dialog.title = "Export Sounds to SD"
        dialog.message = "Choose the card root or FKPRESET folder. Referenced WAV files are included in SAMPLES."
        dialog.canChooseFiles = false
        dialog.canChooseDirectories = true
        guard dialog.runModal() == .OK, let selected = dialog.url?.resolvingSymlinksInPath() else { return }
        let card = ["FKPRESET", "PROJ00"].contains(selected.lastPathComponent.uppercased()) ? selected.deletingLastPathComponent() : selected
        do {
            guard card.path != root.resolvingSymlinksInPath().path else { throw StockKit.Failure("Choose a separate card or transfer folder.") }
            if FileManager.default.fileExists(atPath: card.appendingPathComponent(".freakit-bank-export").path) {
                throw StockKit.Failure("An export was interrupted. Choose Export → All sound banks to recover it first.")
            }
            try transferBank(localBank(), from: root, to: card, onCard: true, source: "Bank " + soundBank)
        } catch { NSAlert(error: error).runModal() }
    }

    private func transferBank(_ original: SoundBank, from origin: URL, to root: URL, onCard: Bool, source: String) throws {
        let plan = SampleTransfer(root, privateLibrary: !onCard)
        let incoming = try plan.bank(original, from: origin, external: onCard)
        guard incoming.count > 0 else { throw StockKit.Failure("No sounds found in this bank.") }
        let location = onCard ? root.appendingPathComponent("FKPRESET").path : "Local sound library"
        let breakdown = incoming.sounds.keys.sorted().map { id in
            let engine = lxr_component_folder(id).map { String(cString: $0) } ?? id
            return engine + " " + String(incoming.sounds[id]?.count ?? 0)
        }.joined(separator: " · ")
        var detail = "\(source) · \(incoming.count) sounds across \(incoming.sounds.count) engines\n\(breakdown)\nDestination: \(location)\nReferenced WAV files are included in SAMPLES."
        while let bank = pickBank("Choose Destination Bank", detail: detail) {
            let before = try SoundBank.read(root: root, bank: bank)
            var approved: [String: Set<Int>] = [:]
            var next = incoming
            var merged = false
            if before.count > 0 {
                let mode = NSAlert()
                mode.messageText = "Bank \(bank) contains \(before.count) sounds"
                mode.informativeText = "Merge appends new sounds and skips duplicates. Replace removes the entire sound bank across all instruments. Existing effects and WAV files stay in place."
                mode.addButton(withTitle: "Merge")
                mode.addButton(withTitle: "Replace…")
                mode.addButton(withTitle: "Cancel")
                switch mode.runModal() {
                case .alertFirstButtonReturn:
                    do { next = try before.merging(incoming) }
                    catch SoundBank.Issue.full {
                        detail = "Bank \(bank) is full for at least one instrument. No files changed. Choose a different bank.\n\(location)"
                        continue
                    }
                    merged = true
                case .alertSecondButtonReturn:
                    for id in before.sounds.keys.sorted() {
                        for (slot, bytes) in before.sounds[id]!.sorted(by: { $0.key < $1.key }) where incoming.sounds[id]?[slot] != bytes {
                            let remove = incoming.sounds[id]?[slot] == nil
                            guard KitConfirmation.ask(remove ? "Remove saved preset?" : "Replace saved preset?",
                                detail: try before.owner(id, slot, root: root, bank: bank).path) else { return }
                            approved[id, default: []].insert(slot)
                        }
                    }
                default: return
                }
            }
            let added = next.count - (merged ? before.count : 0)
            let write = {
                try plan.install {
                    if added > 0 { try next.store(root: root, bank: bank, previous: before, onCard: onCard, approved: approved) }
                }
            }
            if onCard { try write() } else { try LibraryTransaction.withLock(root: root, write) }
            if !onCard {
                selectSoundBank(bank)
                soundChoices.removeAll()
                soundSelections.removeAll()
                if !incoming.name.isEmpty || !merged {
                    UserDefaults.standard.set(incoming.name, forKey: "FreakitArchiveLabel." + bank)
                }
            }
            let summary = NSAlert()
            summary.messageText = "Bank \(bank) · Transfer complete"
            summary.informativeText = "Added: \(added)\nSkipped: \(incoming.count - added)\n\(location)"
            summary.addButton(withTitle: "OK")
            summary.runModal()
            return
        }
    }

    @Published private var soundSelections: [Int: ComponentLibrary.Entry] = [:]
    var soundTitle: String {
        guard let entry = soundSelections[selected], let (library, captured) = component(nil),
              let saved = try? library.decode(entry.bytes) else { return "LOAD SOUND" }
        var current = captured
        if saved.hasEdit == 0 { current.hasEdit = 0 }
        let edited = (try? ComponentLibrary.encode(current, name: entry.name)) != (try? ComponentLibrary.encode(saved, name: entry.name))
        return entry.name + (edited ? " *" : "")
    }

    // Only copy native voice fields. Never materialize rack or FX extensions in an SND.
    private func applyingStockSound(_ preset: LxrComponentPreset) -> StockKit? {
        guard var native = stockKit else { return nil }
        var preset = preset
        let baseline = kit.parameters
        var bytes = baseline
        let slot = UInt32(selected)
        guard lxr_component_apply(&bytes, LXR_COMPONENT_SOUND, slot, &preset) != 0 else { return nil }
        var ids = [UInt16](repeating: 0, count: Int(LXR_COMPONENT_MAX_CONTROLS))
        let count = lxr_component_controls(bytes, LXR_COMPONENT_SOUND, slot, &ids)
        // Filter envelope and offset fields also exist in the shared LXCP layout.
        // They are compatible only when applying them leaves the extension untouched.
        let stockCount = StockKit.fullSize - 8
        guard bytes.dropFirst(stockCount).elementsEqual(baseline.dropFirst(stockCount)) else { return nil }
        for raw in ids.prefix(Int(count)) {
            let id = Int(raw)
            guard id < stockCount else { continue }
            let value = Int(bytes[id])
            if let control = StockKit.editorControls[id] {
                native.set(control, value)
            }
            guard native.value(id) == value else { return nil }
        }
        return native
    }

    private func compatibleSounds(_ library: ComponentLibrary, bank: String) throws -> [ComponentLibrary.Entry] {
        let entries = try library.entries(bank, browsing: true)
        guard stockKit != nil else { return entries }
        return entries.filter {
            guard let preset = try? library.decode($0.bytes) else { return false }
            return applyingStockSound(preset) != nil
        }
    }

    func stepSound(_ delta: Int) {
        guard !editingScene, let (library, _) = component(nil) else { return }
        do {
            let items = try compatibleSounds(library, bank: soundBank)
            guard !items.isEmpty else {
                throw StockKit.Failure("No compatible sounds in this bank. Select another bank or use Save Sound.")
            }
            let index = items.firstIndex { $0.url == soundSelections[selected]?.url } ?? (delta > 0 ? -1 : 0)
            applyComponent(items[(index + delta + items.count) % items.count], bus: nil)
        } catch { NSAlert(error: error).runModal() }
    }

    private func component(_ bus: Int?, type: Int32? = nil) -> (ComponentLibrary, LxrComponentPreset)? {
        guard let sharedPresets else { return nil }
        var preset = LxrComponentPreset()
        var bytes = kit.parameters
        if let bus, let type, lxr_component_select_fx(&bytes, UInt32(bus), UInt32(type)) == 0 { return nil }
        guard lxr_component_capture(bytes, bus == nil ? LXR_COMPONENT_SOUND : LXR_COMPONENT_FX,
                                    UInt32(bus ?? selected), &preset) != 0 else { return nil }
        return (ComponentLibrary(root: sharedPresets.root, id: ComponentLibrary.identifier(preset)), preset)
    }

    func fxPresetTitle(_ bus: Int) -> String? {
        guard let (library, current) = component(bus) else { return nil }
        guard let entry = fxSelections[bus], (try? library.decode(entry.bytes)) != nil else { return "Select preset" }
        let bytes = try? ComponentLibrary.encode(current, name: entry.name)
        return entry.bank + " · " + entry.name + (bytes == entry.bytes ? "" : " *")
    }

    private func applyComponent(_ entry: ComponentLibrary.Entry, bus: Int?, type: Int32? = nil) {
        guard !editingScene, let (library, _) = component(bus, type: type) else { return }
        do {
            let contents = try entry.checkedBytes()
            guard contents == entry.bytes else { throw VirtualSD.Failure.message("Preset changed. Select it again.") }
            var preset = try library.decode(contents)
            if bus == nil, stockKit != nil {
                guard let next = applyingStockSound(preset) else {
                    throw StockKit.Failure("This sound requires FREAKIT firmware.")
                }
                editStock { $0 = next }
                if stockKit?.data == next.data { soundSelections[selected] = entry }
                return
            }
            var bytes = kit.parameters
            let kind = bus == nil ? LXR_COMPONENT_SOUND : LXR_COMPONENT_FX
            let slot = UInt32(bus ?? selected)
            var ids = [UInt16](repeating: 0, count: Int(LXR_COMPONENT_MAX_CONTROLS))
            if let type, bus != nil, lxr_component_select_fx(&bytes, slot, UInt32(type)) == 0 { return }
            let count = lxr_component_controls(bytes, kind, slot, &ids)
            guard lxr_component_apply(&bytes, kind, slot, &preset) != 0 else {
                throw VirtualSD.Failure.message("Preset does not match the selected module.")
            }
            let previous = kit
            let wasDirty = dirty
            let sameFX = bus.map { bytes[Int(lxr_mac_fx_header(Int32($0), LXR_FX_TYPE))] ==
                kit.parameters[Int(lxr_mac_fx_header(Int32($0), LXR_FX_TYPE))] } ?? false
            let controls = ids.prefix(Int(count)).map(Int.init)
            if sameFX {
                for id in controls { kit.set(id, bytes[id]) }
            } else {
                kit.assignRack(bytes)
            }
            for id in controls { forgetRandomizerEdit(id) }
            if sameFX && plugin == nil {
                for id in controls {
                    values[id] = Double(bytes[id])
                    lxr_mac_set(Int32(id), Int32(bytes[id]))
                }
                dirty = true
            } else if !publishWorkingKit() {
                kit = previous
                dirty = wasDirty
                refreshValues()
                throw StockKit.Failure("Could not apply the preset to the current kit.")
            }
            // The host stores a full kit. Automation mirrors only assigned controls.
            if let plugin {
                for id in controls { plugin.setParameter(Int32(id), Int32(bytes[id])) }
            }
            if let bus { fxSelections[bus] = entry }
            if bus == nil { soundSelections[selected] = entry }
            status = "Loaded " + entry.name
        } catch { NSAlert(error: error).runModal() }
    }

    func stepFX(_ bus: Int, by delta: Int) {
        guard let (library, _) = component(bus) else { return }
        let selection = fxSelections[bus].flatMap { (try? library.decode($0.bytes)) == nil ? nil : $0 }
        do {
            let bank = selection?.bank ?? "A"
            for candidate in [bank] + ComponentLibrary.banks.filter({ $0 != bank }) {
                let items = try library.entries(candidate, browsing: true)
                if items.isEmpty { continue }
                let index = items.firstIndex { $0.url == selection?.url } ?? (delta > 0 ? -1 : 0)
                applyComponent(items[(index + delta + items.count) % items.count], bus: bus)
                return
            }
            status = "No presets yet. Use Save FX."
        } catch { status = error.localizedDescription }
    }

    @Published private(set) var soundChoices: [ComponentLibrary.Entry] = []
    private let soundMenu = ComponentMenuTarget()
    private var hoveredSound: URL?
    var selectedSoundURL: URL? { soundSelections[selected]?.url }

    func prepareSounds() -> Bool {
        guard !editingScene, let (library, _) = component(nil) else { return false }
        do {
            let entries = try compatibleSounds(library, bank: soundBank)
            if !entries.contains(where: { $0.url == selectedSoundURL }) { soundSelections[selected] = nil }
            guard !entries.isEmpty else {
                throw StockKit.Failure("No compatible sounds in this bank. Select another bank or use Save Sound.")
            }
            soundMenu.bus = UInt8(selected)
            soundMenu.preview = { [plugin] packet in
                if let plugin { _ = plugin.write(PluginSession.soundPreview, packet) }
                else { _ = lxr_mac_preview_sound(Array(packet), UInt32(packet.count)) }
            }
            soundChoices = entries
            return true
        } catch { NSAlert(error: error).runModal(); return false }
    }

    func previewSound(_ url: URL?, inside: Bool) {
        if !inside {
            if hoveredSound == url { endSoundPreview() }
            return
        }
        guard let entry = soundChoices.first(where: { $0.url == url }) else { return }
        hoveredSound = url
        soundMenu.schedule(Data([soundMenu.bus]), entry: entry, mode: .common)
    }

    func endSoundPreview() {
        hoveredSound = nil
        soundMenu.stopPreview()
    }

    func selectSound(_ url: URL?) {
        guard let entry = soundChoices.first(where: { $0.url == url }),
              entry.bank == soundBank, Int(soundMenu.bus) == selected else { return }
        applyComponent(entry, bus: nil)
    }

    @MainActor func chooseComponent(_ bus: Int) {
        guard !editingScene else { return }
        let menu = NSMenu()
        let target = ComponentMenuTarget()
        func addBanks(_ menu: NSMenu, _ type: Int32?) throws {
            guard let (library, _) = component(bus, type: type) else { return }
            for bank in ComponentLibrary.banks {
                let entries = try library.entries(bank, browsing: true)
                let group = menu.addItem(withTitle: bank, action: nil, keyEquivalent: "")
                guard !entries.isEmpty else { continue }
                let submenu = NSMenu()
                group.submenu = submenu
                submenu.delegate = target
                for entry in entries {
                    let item = submenu.addItem(withTitle: entry.name, action: #selector(ComponentMenuTarget.pick(_:)), keyEquivalent: "")
                    item.target = target
                    item.tag = target.items.count
                    target.items.append((entry, type))
                    if entry.url == fxSelections[bus]?.url { item.state = .on }
                }
            }
        }
        do {
            var current: NSMenuItem?
            let id = lxr_mac_fx_header(Int32(bus), LXR_FX_TYPE)
            for type in 1...lxr_mac_max(id) {
                guard outputAllowed(Int(id), Int(type)), let effect = Self.effectModule(type) else { continue }
                let item = menu.addItem(withTitle: effect.name, action: nil, keyEquivalent: "")
                let banks = NSMenu()
                item.submenu = banks
                try addBanks(banks, type)
                if type == Int32(kit.parameters[Int(id)]) { item.state = .on; current = item }
            }
            target.preview = { [plugin] packet in
                if let plugin { _ = plugin.write(PluginSession.fxPreview, packet) }
                else { _ = lxr_mac_preview_fx(Array(packet), UInt32(packet.count)) }
            }
            target.bus = UInt8(bus)
            menu.popUp(positioning: current, at: NSEvent.mouseLocation, in: nil)
            target.stopPreview()
            if let choice = target.chosen { applyComponent(choice.entry, bus: bus, type: choice.type) }
        } catch { NSAlert(error: error).runModal() }
    }

    func checkStockSoundExport(_ preset: LxrComponentPreset) throws {
        guard let native = stockKit else { return }
        guard let restored = applyingStockSound(preset) else {
            throw StockKit.Failure("This voice cannot be saved as an LXCP sound without changes. Save the complete kit instead.")
        }
        if let offset = native.data.indices.first(where: { native.data[$0] != restored.data[$0] }) {
            let id = offset - 8
            let label = StockKit.editorControls[id]?.label ?? "Parameter \(id)"
            throw StockKit.Failure("\(label) is set to \(native.value(id)). Saving this sound would change it to \(restored.value(id)). Choose a supported value or save the complete kit.")
        }
    }

    func saveComponent(_ bus: Int?) {
        guard !editingScene, let (library, preset) = component(bus) else { return }
        let alert = NSAlert()
        if bus == nil {
            do { try checkStockSoundExport(preset) }
            catch { NSAlert(error: error).runModal(); return }
        }
        alert.messageText = bus == nil ? "Save Sound" : "Save FX"
        alert.informativeText = "Choose a bank and a name (1–16 ASCII characters)."
        let bank = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 70, height: 26))
        bank.addItems(withTitles: ComponentLibrary.banks)
        if bus == nil { bank.selectItem(withTitle: soundBank) }
        let field = NSTextField(frame: NSRect(x: 80, y: 0, width: 200, height: 24))
        field.placeholderString = "Preset name"
        field.formatter = DisplayNameFormatter(16)
        let selection = bus == nil ? soundSelections[selected] : bus.flatMap { fxSelections[$0] }
        let source = selection.flatMap { (try? library.decode($0.bytes)) == nil ? nil : $0 }
        if let source {
            bank.selectItem(withTitle: source.bank)
            field.stringValue = source.name
            alert.informativeText = "Save updates \(source.bank)/\(source.url.lastPathComponent). Choose another bank or Save Copy for a free slot."
        }
        if bus == nil {
            alert.informativeText += "\nIncludes voice mix and modulation. On the module, use firmware with LXCP 3 support (after Beta 4)."
        }
        let view = NSView(frame: NSRect(x: 0, y: 0, width: 280, height: 26))
        view.addSubview(bank)
        view.addSubview(field)
        alert.accessoryView = view
        alert.window.initialFirstResponder = field
        alert.addButton(withTitle: "Save")
        alert.addButton(withTitle: "Cancel")
        if source != nil { alert.addButton(withTitle: "Save Copy") }
        let response = alert.runModal()
        guard response == .alertFirstButtonReturn || response == .alertThirdButtonReturn,
              let key = bank.titleOfSelectedItem else { return }
        let name = field.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        do {
            let old = response == .alertFirstButtonReturn && source?.bank == key ? source : nil
            if let old {
                _ = try old.checkedBytes()
                guard KitConfirmation.ask("Replace “\(old.name)” with “\(name)”?", detail: old.url.path) else { return }
            }
            let saved = try library.save(preset, name: name, bank: key, replacing: old)
            if let bus { fxSelections[bus] = saved } else { selectSoundBank(key); soundSelections[selected] = saved }
            status = "Saved " + name
        } catch { NSAlert(error: error).runModal() }
    }

    func controls(for channel: Int, includeFixedMix: Bool = false) -> [SoundParameter] {
        var envelope = ["Env Attack", "Env Decay", "Env Amount"].enumerated().map { index, label in
            let id = lxr_mac_filter_env_parameter(Int32(channel), Int32(index))
            return SoundParameter(id: Int(id), section: SoundEditSection.filter.rawValue, label: label,
                                  maximum: Int(lxr_mac_max(id)), options: [])
        }
        let offset = lxr_mac_cutoff_offset_parameter(Int32(channel))
        envelope.append(SoundParameter(id: Int(offset), section: SoundEditSection.filter.rawValue,
                                       label: "Cutoff Offset", maximum: Int(lxr_mac_max(offset)), options: []))
        let engine = engines[channel]
        if engine == channel { return nativeParameters[channel] + envelope }
        if techno_kick_is_engine(UInt32(engine)) != 0 {
            let synth = (0..<Int(techno_kick_parameter_count(UInt32(engine)))).compactMap { index -> SoundParameter? in
                guard techno_kick_has_parameter(UInt32(engine), UInt32(index)) != 0 else { return nil }
#if FREAKIT_EURO_STANDARD
                let pitchCenter: Int? = engine == Int(ASB_ENGINE) && index == Int(TK_TUNE.rawValue) ? 64 : nil
                let display = engine == Int(ASB_ENGINE) ? Int(asb_display_index(UInt32(index))) : index
#else
                let pitchCenter: Int? = nil
                let display = index
#endif
                guard let control = techno_kick_control(UInt32(display))?.pointee else { return nil }
                let id = lxr_mac_rack_parameter(UInt32(channel), UInt32(engine), UInt32(index))
                let options = (0...Int(control.maximum)).compactMap { value in
                    techno_kick_option(UInt32(display), UInt32(value)).map { String(cString: $0) }
                }
                return SoundParameter(id: Int(id), section: Int(control.section), label: String(cString: control.label),
                                      maximum: Int(control.maximum), options: options, technoIndex: display, displayCenter: pitchCenter)
            }
            return synth + customChannelControls(for: channel, engine: engine) + envelope
        }
        if engine == Int(ACP_ENGINE) {
            let base = Int(lxr_mac_rack_parameter(UInt32(channel), UInt32(engine), 0))
            let synthesis = (0..<Int(ACP_COUNT)).compactMap { index -> SoundParameter? in
                // Presets retain both layers. Only the active one appears in the editor.
                if !includeFixedMix && rack_acp_control_active(kit.parameters, UInt32(channel), UInt32(index)) == 0 { return nil }
                guard let control = acp_control(UInt32(index))?.pointee else { return nil }
                let position = rack_acp_panel_position(UInt32(index))
                let section = position < 0 || includeFixedMix ? Int(control.section) : Int(position / 4)
                return SoundParameter(id: base + index, section: section,
                                      label: String(cString: control.label), maximum: 100, options: [],
                                      clapIndex: index, displayCenter: control.bipolar != 0 ? 50 : nil)
            }
            return synthesis + customChannelControls(for: channel, engine: engine) + envelope
        }
        if engine == Int(ASP_ENGINE) {
            let names = ["Pitch", "Start", "End", "Attack", "Decay", "Pitch amount", "Pitch decay"]
            let sections = [0, 0, 0, 1, 1, 2, 2]
            let base = Int(lxr_mac_rack_parameter(UInt32(channel), UInt32(engine), 0))
            let synthesis = names.enumerated().map { index, label in
                let bipolar = index == Int(ASP_PITCH) || index == Int(ASP_PITCH_AMOUNT)
                return SoundParameter(id: base + index, section: sections[index], label: label,
                                      maximum: 127, options: [], displayCenter: bipolar ? 64 : nil,
                                      displayScale: bipolar ? 0.375 : 1)
            }
            return synthesis + customChannelControls(for: channel, engine: engine) + envelope
        }
        if engine == Int(MH_ENGINE) {
            let base = Int(lxr_mac_rack_parameter(UInt32(channel), UInt32(engine), 0))
            let eq = UInt32(kit.parameters[base + Int(MH_EQ_BYTE)])
            var hatIndices = Array(0..<Int(MH_PARAM_COUNT.rawValue)) + [Int(MH_OPEN_DECAY.rawValue)]
#if FREAKIT_EURO_STANDARD
            hatIndices += [Int(MH_OPEN_VOL.rawValue), Int(MH_CLOSED_VOL.rawValue)]
#endif
            let controls = hatIndices.compactMap { index -> SoundParameter? in
                guard let control = modular_hat_control(UInt32(index))?.pointee else { return nil }
                let id = lxr_mac_rack_parameter(UInt32(channel), UInt32(engine), UInt32(index))
                let options = index == Int(MH_SOURCE.rawValue) ? ["808", "909"] : []
                return SoundParameter(id: Int(id), section: Int(control.section), label: String(cString: control.label),
                                      maximum: Int(control.maximum), options: options, modularHatIndex: index, hatEQ: eq)
            }
            return controls + customChannelControls(for: channel, engine: engine) + envelope
        }
        let sound = nativeParameters[engine].filter { $0.section < 7 }.enumerated().compactMap { index, source -> SoundParameter? in
            let id = lxr_mac_rack_parameter(UInt32(channel), UInt32(engine), UInt32(index))
            guard id >= 0 else { return nil }
            return SoundParameter(id: Int(id), section: source.section, label: source.label,
                                  maximum: source.maximum, options: source.options)
        }
        return sound + nativeParameters[channel].filter { $0.section >= 7 } + envelope
    }

    private func customChannelControls(for channel: Int, engine: Int) -> [SoundParameter] {
        let drive = rack_mixer_drive_parameter(UInt32(channel), UInt32(engine))
        return nativeParameters[channel].compactMap { parameter in
            guard parameter.section >= 5, parameter.label != "Filter drive" else { return nil }
            guard parameter.label == "Drive" else { return parameter }
            guard drive >= 0 else { return nil }
            return SoundParameter(id: Int(drive), section: parameter.section, label: parameter.label,
                                  maximum: parameter.maximum, options: parameter.options)
        }
    }

    func soundEditSections(for channel: Int) -> [SoundEditSection: [SoundParameter]] {
        let parameters = controls(for: channel).filter { $0.section < 7 }
        return Dictionary(grouping: parameters) { parameter in
            // The custom engines use the same physical EDIT buttons as the stock pages.
            if let index = parameter.technoIndex {
#if FREAKIT_EURO_STANDARD
                if engines[channel] == Int(ASB_ENGINE) {
                    if index == Int(TK_DIRECTION.rawValue) { return .modulation }
                    return SoundEditSection(rawValue: parameter.section) ?? .oscillator
                }
#endif
                switch UInt32(index) {
                case TK_DEPTH.rawValue...TK_PITCH_CURVE.rawValue:
                    return engines[channel] == Int(TKC_ENGINE) ? .modulation : .oscillator
                case TK_TUNE.rawValue, TK_WAVE.rawValue, TK_DIRECTION.rawValue: return .oscillator
                case TK_DECAY.rawValue...TK_RELEASE.rawValue, TK_FAT.rawValue, TK_TRANSIENT.rawValue: return .amplitude
                case TK_ATTACK.rawValue...TK_BODY.rawValue: return .click
                case TK_DRIVE.rawValue...TK_SATURATION.rawValue: return .fm
                case TK_CLIP.rawValue...TK_WET_GAIN.rawValue: return .click
                default: break
                }
            }
            return SoundEditSection(rawValue: parameter.section) ?? .oscillator
        }
    }

    private func sampleFolder() throws -> URL {
        let folder = try VirtualSD.userRoot().appendingPathComponent("SAMPLES", isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        return folder
    }

    var sampleLabel: String {
        var name = [CChar](repeating: 0, count: Int(ASP_ROOT_LENGTH))
        guard av_sample_kit_name(kit.parameters, UInt32(selected), &name) != 0 else { return "Choose WAV…" }
        let filename = String(cString: name)
        guard let file = try? SampleLibrary(VirtualSD.userRoot()).resolve(filename, external: true) else { return "Missing · " + filename }
        return file.lastPathComponent
    }

    var activeSamples: Set<String> { Set(SampleLibrary.voices(kit).values) }
    func reloadSample(_ name: String) throws {
        guard activeSamples.contains(name) else { return }
        let ok = plugin.map { $0.write(PluginSession.samplePreload, Data(name.utf8)) } ?? (av_sample_host_load(kit.parameters, name) == ASP_OK)
        if !ok { throw StockKit.Failure("Unable to load WAV: " + name) }
    }

    func chooseSample() {
        guard !editingScene, engines[selected] == Int(ASP_ENGINE) else { return }
        let voice = selected
        do {
            let folder = try sampleFolder()
            let browser = SampleBrowser()
            guard let url = browser.choose(folder) else { return }
            guard selected == voice, engines[voice] == Int(ASP_ENGINE), !editingScene else {
                throw StockKit.Failure("The selected voice changed. Choose the WAV again.")
            }
            try LibraryTransaction.withLock(root: folder.deletingLastPathComponent()) {
                try SampleLibrary(folder.deletingLastPathComponent()).load(url) { name in
                    var bytes = kit.parameters
                    if let plugin {
                        guard plugin.write(PluginSession.samplePreload, Data(name.utf8)) else {
                            throw StockKit.Failure("Cannot load this WAV. Check format and available sample memory.")
                        }
                    } else {
                        let result = av_sample_host_load(bytes, name)
                        guard result == ASP_OK else { throw StockKit.Failure(String(cString: av_sample_error(result))) }
                    }
                    guard av_sample_set_name(&bytes, UInt32(voice), name) != 0 else { throw SoundBank.Issue.invalid }
                    let previous = kit, wasDirty = dirty
                    kit.assignRack(bytes)
                    guard publishWorkingKit() else {
                        kit = previous
                        dirty = wasDirty
                        refreshValues()
                        throw StockKit.Failure("Could not apply the sample to the current kit.")
                    }
                    status = "Loaded " + name
                }
            }
        } catch {
            status = "Sample library · " + error.localizedDescription
            let alert = NSAlert()
            alert.messageText = error.localizedDescription
            alert.informativeText = "Choose a mono or stereo WAV at 44.1 or 48 kHz, 16/24-bit PCM or 32-bit float."
            alert.runModal()
        }
    }

    func voiceName(_ channel: Int) -> String {
        let engine = engines[channel]
        if rack_flexible_layout() != 0 && engine == Int(ACP_ENGINE) {
            return rack_choice(kit.parameters, UInt32(channel)) == UInt32(ACP_ENGINE) ? "AV Snare" : "AV Clap"
        }
        return names[engine]
    }

    var selectedEngineChoice: Int { Int(rack_choice(kit.parameters, UInt32(selected))) }

    func engineChoices(_ order: [Int]) -> [Int] {
        let bytes = kit.parameters
        return (order + [Int(RACK_CHOICE_CLAP4)]).filter {
            ($0 == Int(RACK_CHOICE_CLAP4) || (names.indices.contains($0) && !names[$0].isEmpty)) &&
            rack_can_assign(bytes, UInt32(selected), UInt32($0)) != 0 }
    }

    func chooseEngine(_ engineID: Int) {
        guard !editingScene, rack_can_assign(kit.parameters, UInt32(selected), UInt32(clamping: engineID)) != 0,
              engineID == Int(RACK_CHOICE_CLAP4) || (names.indices.contains(engineID) && !names[engineID].isEmpty),
              engineID != Int(TKL_ENGINE), selectedEngineChoice != engineID else { return }
        var bytes = kit.parameters
        if let state = randomizerState {
            lxr_randomizer_forget_voice(state, bytes, UInt32(selected))
        }
        soundSelections[selected] = nil
        lxr_mac_assign(&bytes, UInt32(selected), UInt32(engineID))
        kit.assignRack(bytes)
        engines[selected] = Int(rack_engine(bytes, UInt32(selected)))
        publishWorkingKit()
    }
    @discardableResult private func publishWorkingKit() -> Bool {
        refreshValues()
        if plugin != nil {
            dirty = true
            return persist(nativeWorking: true)
        }
        av_sample_host_sync(kit.parameters)
        let running = engine.isRunning
        if running { engine.pause() }
        kit.parameters.withUnsafeBufferPointer { lxr_mac_publish_kit($0.baseAddress!) }
        var audioError: Error?
        if running { do { try engine.start() } catch { audioError = error } }
        dirty = true
        guard persist(nativeWorking: true) else { return false }
        if let audioError { status = "Could not start audio · \(audioError.localizedDescription)"; return false }
        return true
    }
    let master: [SoundParameter]
    private var sharedPresets: SharedPresetLibrary?
    private var kit: KitFile
    private var duckKitBytes: [UInt8] = []
    private var referenceKit: KitFile
    private var randomizer: RandomizerSession?
    @Published private(set) var randomUndoMask: UInt32 = 0
    @Published private(set) var randomRevertMask: UInt32 = 0
    private var pluginRandomizerReference: [UInt8] = []
    @Published private(set) var sceneBank = SceneBank()
    @Published private(set) var activeScene = 0
    @Published private(set) var pendingScene: Int?
    @Published private(set) var morphAmount = 0.0
    @Published private(set) var kitMorphDocument = Data()
    var kitMorphSlot: Int? { kitMorphDocument.first.map(Int.init) }
    var kitMorphAmount: Int { kitMorphDocument.count > 1 ? Int(kitMorphDocument[1]) : 0 }

    private func publishKitMorph(_ document: Data) {
        if let plugin {
            guard plugin.write(PluginSession.kitMorph, document) else {
                status = "Could not update Kit Morph."
                return
            }
        } else {
            document.withUnsafeBytes {
                lxr_mac_kit_morph(document.isEmpty ? nil : $0.bindMemory(to: UInt8.self).baseAddress)
            }
        }
        kitMorphDocument = document
    }

    func chooseKitMorphSlot(_ target: Int) {
        guard !editingScene, let entry = kitFolder?.entries.first(where: { $0.slot == target }) else { return }
        do {
            guard try Data(contentsOf: entry.url) == entry.data else { throw SoundBank.Issue.changed }
            let targetKit = try KitFile(data: entry.data, parameterCount: kit.parameterCount)
            var document = Data([UInt8(target), UInt8(kitMorphAmount)])
            document.append(contentsOf: targetKit.parameters.prefix(Int(LXR_KIT_MORPH_BYTES) - 2))
            publishKitMorph(document)
        } catch { status = "Kit Morph · \(error.localizedDescription)" }
    }

    func setKitMorphAmount(_ amount: Double) {
        guard !editingScene, !kitMorphDocument.isEmpty else { return }
        var document = kitMorphDocument
        document[1] = UInt8(clamping: Int(amount.rounded()))
        publishKitMorph(document)
    }
    @Published private var manualOverrides: [Int: Double] = [:]
    private var overrideGeneration: UInt32 = 0
    @Published private(set) var muteMask: UInt32 = 0
    @Published private(set) var soloMask: UInt32 = 0
    @Published private var fxMuteMask: UInt32 = 0
    @Published private var fxSoloMask: UInt32 = 0
    @Published private(set) var performanceConfig = PerformanceConfig()
    @Published private(set) var sceneNotice = ""
    @Published private var sceneDraft: LxrScene?
    @Published private(set) var sceneClipboard: LxrScene?
    @Published private(set) var bankClipboard: SceneBank?
    private var morphBeforeSceneEdit = 0.0
    private var sceneEditModules: [Int8] = []
    var editingScene: Bool { sceneDraft != nil }
    @Published var kitName = "Initkit"
    @Published private(set) var stockKit: StockKit?
    @Published private(set) var stockSlot = 0
    private var openProjectLock: FileHandle?
    @Published private(set) var kitFolder: KitFolder? {
        didSet {
            if kitFolder?.project != oldValue?.project || openProjectLock == nil {
                openProjectLock = kitFolder?.project.flatMap { try? library?.projectLock($0) }
            }
            if let id = kitFolder?.project?.id, lastLocalID != id {
                lastLocalID = id
                if plugin == nil { UserDefaults.standard.set(id, forKey: "lastKitProject") }
            }
        }
    }
    @Published private(set) var currentFile: KitFolder.Entry?
    var folderSelection: URL? { currentFile?.url }
    var usingEditorKits: Bool { kitFolder?.local ?? true }
    var externalKitPath: URL? {
        guard !usingEditorKits else { return nil }
        return kitFolder?.source ?? currentFile?.url.deletingLastPathComponent()
    }
    @Published private(set) var kitOffline = false

    func updateKitAvailability() {
        let offline = externalKitPath.map { !FileManager.default.fileExists(atPath: $0.path) } ?? false
        if offline != kitOffline { kitOffline = offline }
    }
    // Browsing never changes the sound, its save target or the slots used by Kit Morph.
    @Published var browsingKits: KitFolder?
    @Published private(set) var localProjects: [StoredProject] = []
    private var lastLocalID: String?

    private func prepareLocalProjects() throws {
        guard let library else { throw StockKit.Failure("Local project library is unavailable.") }
        let (preferred, skipped) = try LocalProjects.prepare(library)
        localProjects = library.index.projects
        if skipped > 0 { startupWarning = "\(skipped) unsupported kits were left in Shared Kits." }
        if kitFolder == nil {
            let recent = UserDefaults.standard.string(forKey: "lastKitProject")
            let project = localProjects.first(where: { $0.id == recent }) ?? preferred
            kitFolder = try localFolder(project)
        }
    }

    func reloadProjects() throws {
        guard let library else { throw StockKit.Failure("Local project library is unavailable.") }
        try library.reloadIndex()
        localProjects = library.index.projects
    }

    func localFolder(_ project: StoredProject) throws -> KitFolder {
        guard let library, localProjects.contains(project) else { throw SoundBank.Issue.changed }
        let folder = try KitFolder(library.kitFolder(project.id), allowEmpty: true)
        guard folder.project == project else { throw SoundBank.Issue.changed }
        return folder
    }

    func preferredLocalFolder() -> KitFolder? {
        let id = lastLocalID ?? UserDefaults.standard.string(forKey: "lastKitProject")
        guard let project = localProjects.first(where: { $0.id == id }) ?? localProjects.first else { return nil }
        return try? localFolder(project)
    }

    func openLocalProject(_ project: StoredProject) {
        do { browsingKits = try localFolder(project) }
        catch { stockError(error) }
    }

    func browseCurrentKits() {
        if browsingKits != nil { browsingKits = nil; return }
        guard let folder = kitFolder, !kitOffline else { return }
        do { browsingKits = try KitFolder(folder.source, allowEmpty: true) }
        catch { stockError(error) }
    }

    func createLocalProject() throws -> KitFolder? {
        guard let library else { throw StockKit.Failure("Local project library is unavailable.") }
        let alert = NSAlert()
        alert.messageText = "New Local Project"
        alert.informativeText = "128 kit slots on this Mac"
        let field = NSTextField(frame: NSRect(x: 0, y: 0, width: 280, height: 24))
        field.placeholderString = "Project name"
        alert.accessoryView = field
        alert.window.initialFirstResponder = field
        alert.addButton(withTitle: "Create")
        alert.addButton(withTitle: "Cancel")
        while alert.runModal() == .alertFirstButtonReturn {
            let title = field.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            try reloadProjects()
            guard !title.isEmpty, !localProjects.contains(where: { $0.name.localizedCaseInsensitiveCompare(title) == .orderedSame }) else {
                alert.informativeText = "Enter a unique project name."
                field.selectText(nil)
                continue
            }
            let project = try library.addKitProject(title)
            try reloadProjects()
            return try localFolder(project)
        }
        return nil
    }

    func newProject() {
        do { if let folder = try createLocalProject() { startKit(in: folder, original: true) } }
        catch { stockError(error) }
    }

    func trashLocalProject(_ project: StoredProject) throws {
        guard let library, kitFolder?.project?.id != project.id else {
            throw StockKit.Failure("Open another project first.")
        }
        try library.trashProject(project, protecting: kitFolder?.project?.id)
        localProjects = library.index.projects
        if lastLocalID == project.id { lastLocalID = nil }
        if UserDefaults.standard.string(forKey: "lastKitProject") == project.id {
            UserDefaults.standard.removeObject(forKey: "lastKitProject")
        }
        if browsingKits?.project?.id == project.id { browsingKits = nil }
    }

    func startKit(in folder: KitFolder, original: Bool) {
        browsingKits = nil
        if original { newStock() } else { newFreakit() }
        guard currentFile == nil, !dirty, (stockKit != nil) == original else { return }
        kitFolder = folder
        updateKitAvailability()
    }

    var kitTitles: [Int: String] {
        var titles: [Int: String] = [:]
        for entry in kitFolder?.entries ?? [] {
            if let number = entry.slot, titles[number] == nil { titles[number] = entry.name }
        }
        return titles
    }

    private var stockHostGeneration: Int32?

    func selectStockSlot(_ slot: Int) {
        guard (0..<128).contains(slot) else { return }
        if let plugin, !plugin.write(PluginSession.stockSlot, Data([UInt8(slot)])) { return }
        stockSlot = slot
    }

    @discardableResult private func replaceWithStock(_ document: StockKit, slot targetSlot: Int) throws -> Bool {
        let loaded = try KitFile(data: document.data, parameterCount: Int(lxr_mac_kit_count()), stock: true)
        let empty = SceneBank()
        if let plugin {
            guard try plugin.replacePreset(kit: document.data, scenes: empty.encode(), stockSlot: UInt8(targetSlot)) else {
                throw StockKit.Failure("Could not load the LXR Original kit into this instance.")
            }
            pluginRevision = nil
            syncPlugin()
        } else {
            var defaults = [UInt8](repeating: 0, count: Int(lxr_mac_globals_count()))
            lxr_mac_globals_defaults(&defaults)
            let globals = editorGlobals.isEmpty ? Data(defaults) : editorGlobals
            publishKitMorph(Data())
            morphAmount = 0
            activeScene = 0
            pendingScene = nil
            sceneBank = empty
            install(loaded, globals: globals, resumeAudio: true)
            lxr_mac_scene_amount(0)
            publishScene()
            referenceKit = loaded
        }
        panel = 0
        currentFile = nil
        kitFolder = nil
        stockKit = document
        stockSlot = targetSlot
        dirty = false
        status = "LXR ORIGINAL · \(document.name)"
        return true
    }

    private func stockError(_ error: Error) {
        status = error.localizedDescription
        let alert = NSAlert()
        alert.messageText = "Eurorack kit"
        alert.informativeText = status
        alert.runModal()
    }

    func openKitFolder() {
        do {
            guard let url = try KitProjectDestination.chooseExternal() else { return }
            try loadKitFolder(url)
        } catch { stockError(error) }
    }

    func loadKitFolder(_ url: URL) throws {
        let folder = try KitFolder(url, allowEmpty: true)
        guard folder.isProject, !folder.local else {
            throw StockKit.Failure("Select an external project folder or card containing PROJ00.")
        }
        browsingKits = nil
        if let first = folder.entries.first {
            if first.url != currentFile?.url || first.data != currentFile?.data {
                try openEntry(first, in: folder)
            } else {
                kitFolder = folder
                updateKitAvailability()
            }
            return
        }
        if !folder.conflicts.isEmpty {
            throw StockKit.Failure("Resolve kit slot conflicts in Library Manager → KITS first.")
        }
        let alert = NSAlert()
        alert.messageText = "No supported kits in this project."
        alert.addButton(withTitle: "New FREAKIT Kit")
        alert.addButton(withTitle: "New LXR Original Kit")
        alert.addButton(withTitle: "Cancel").keyEquivalent = "\u{1b}"
        switch alert.runModal() {
        case .alertFirstButtonReturn: startKit(in: folder, original: false)
        case .alertSecondButtonReturn: startKit(in: folder, original: true)
        default: break
        }
    }

    private func openEntry(_ entry: KitFolder.Entry, in folder: KitFolder) throws {
        guard folder.isProject, entry.slot != nil, entry.url.deletingLastPathComponent().path == folder.source.path else {
            throw StockKit.Failure("Copy this kit to a project in Library first.")
        }
        guard finishSceneEdit() else { return }
        if dirty {
            guard confirmLoadKit() else { return }
            // Save can rename a project file or write the slot we were about to load.
            if !dirty {
                if currentFile?.url == entry.url { return }
                _ = try loadManagedKit(entry, folder: folder)
                return
            }
        }
        let previousPanel = panel
        let target = entry.slot ?? 0
        if entry.slot != nil {
            let listing = try KitSaveTarget(directory: entry.url.deletingLastPathComponent(), original: entry)
            guard listing.original != nil else { throw StockKit.Failure("Kit moved or slot duplicated. Reload the folder.") }
        }
        if let native = KitFile.nativeStock(entry.data) {
            guard try replaceWithStock(native, slot: target) else { return }
        } else {
            var loaded = try KitFile(data: entry.data, parameterCount: kit.parameterCount)
            let bank = try loaded.embeddedScenes.map(SceneBank.init(data:)) ?? SceneBank()
            if folder.local || SampleLibrary.voices(loaded).isEmpty {
                try openFreakitWorkingCopy(loaded, bank: bank)
            } else {
                let root = try VirtualSD.userRoot()
                let dir = entry.url.deletingLastPathComponent()
                let origin = SampleLibrary.base(dir)
                let portable = origin.path != dir.path || SampleLibrary.onCard(entry.url)
                try LibraryTransaction.withLock(root: root) {
                    let plan = SampleTransfer(root, privateLibrary: true)
                    let known = try SampleLibrary(root).knows(entry.url)
                    if portable || !known {
                        loaded = try plan.kit(loaded, from: origin, allowLocal: !portable)
                    }
                    try plan.install { try openFreakitWorkingCopy(loaded, bank: bank) }
                }
            }
        }
        slot = target
        currentFile = entry
        kitFolder = folder
        dirty = false
        panel = stockKit != nil && previousPanel == 4 ? 0 : previousPanel
        updateKitAvailability()
        status = "Loaded · \(folder.projectTitle) · \(entry.shortTitle)"
        if folder.skipped > 0 { status += " · Skipped \(folder.skipped) unsupported files" }
    }

    func refreshKitList() {
        try? reloadProjects()
        if let source = kitFolder?.source, let fresh = try? KitFolder(source, allowEmpty: true) {
            kitFolder = fresh
        }
    }

    func loadManagedKit(_ item: KitFolder.Entry, folder: KitFolder) throws -> Bool {
        let fresh = try KitFolder(folder.source, allowEmpty: true)
        guard fresh.entries.contains(where: { $0.url == item.url && $0.data == item.data }) else {
            throw StockKit.Failure("The kit changed. Refresh the project.")
        }
        try openEntry(item, in: fresh)
        return currentFile?.url == item.url && !dirty
    }

    func selectFolderKit(_ url: URL?) {
        guard let url, let source = kitFolder?.source else { return }
        do {
            let fresh = try KitFolder(source, allowEmpty: true)
            kitFolder = fresh
            if let currentFile, !fresh.entries.contains(where: { $0.url == currentFile.url }) {
                self.currentFile = nil
            }
            guard let entry = fresh.entries.first(where: { $0.url == url }) else {
                throw StockKit.Failure("The file moved or was deleted. Select a kit from the refreshed list.")
            }
            if entry.url != currentFile?.url || entry.data != currentFile?.data { try openEntry(entry, in: fresh) }
        } catch { stockError(error) }
    }

    func chooseKit(_ item: KitFolder.Entry, in folder: KitFolder) {
        browsingKits = nil
        guard currentFile?.url != item.url || currentFile?.data != item.data else { return }
        do { _ = try loadManagedKit(item, folder: folder) }
        catch { stockError(error) }
    }

    func revertKit() {
        guard let file = currentFile, dirty, !kitOffline else { return }
        do {
            guard let source = kitFolder?.source else { return }
            let folder = try KitFolder(source, allowEmpty: true)
            guard let entry = folder.entries.first(where: { $0.url == file.url }) else { throw SoundBank.Issue.changed }
            guard KitConfirmation.ask("Revert to “\(entry.name)”?", detail: "Discard edits and reload the saved kit.", action: "Revert") else { return }
            dirty = false
            do { try openEntry(entry, in: folder) }
            catch { dirty = true; throw error }
        } catch { stockError(error) }
    }

    private func openFreakitWorkingCopy(_ loaded: KitFile, bank: SceneBank) throws {
        if plugin != nil {
            try loadPluginPreset(loaded, bank: bank)
        } else {
            var defaults = [UInt8](repeating: 0, count: Int(lxr_mac_globals_count()))
            lxr_mac_globals_defaults(&defaults)
            let globals = editorGlobals.isEmpty ? Data(defaults) : editorGlobals
            let copy = normalizedKit(loaded)
            publishKitMorph(Data())
            morphAmount = 0
            activeScene = 0
            pendingScene = nil
            sceneBank = bank
            referenceKit = copy
            install(copy, globals: globals, resumeAudio: true)
            lxr_mac_scene_amount(0)
            publishScene()
        }
        stockKit = nil
        currentFile = nil
        kitFolder = nil
        dirty = true
        status = "FREAKIT working copy · Choose Save to create a kit file"
    }

    private func confirmLoadKit() -> Bool {
        let alert = NSAlert()
        alert.messageText = "Save changes to “\(kitName)”?"
        alert.informativeText = "Unsaved kit changes will be lost."
        alert.addButton(withTitle: "Save")
        alert.addButton(withTitle: "Don’t Save")
        alert.addButton(withTitle: "Cancel").keyEquivalent = "\u{1b}"
        switch alert.runModal() {
        case .alertFirstButtonReturn: return saveFile(saveAs: false)
        case .alertSecondButtonReturn: return true
        default: return false
        }
    }

    func newStock() {
        guard finishSceneEdit(), !dirty || confirmLoadKit() else { return }
        do {
            let document = try StockKit(Data(bytes: lxr_stock_init_kit(), count: Int(lxr_stock_init_size())))
            let folder = kitFolder ?? preferredLocalFolder()
            guard try replaceWithStock(document, slot: 0) else { return }
            kitFolder = folder
            updateKitAvailability()
        } catch { stockError(error) }
    }

    private static func initialFreakitKit() -> KitFile {
        KitFile(defaults: (0..<Int(lxr_mac_kit_count())).map { UInt8(lxr_mac_default(Int32($0))) })
    }

    func newFreakit() {
        guard finishSceneEdit(), !dirty || confirmLoadKit() else { return }
        let folder = kitFolder ?? preferredLocalFolder()
        do {
            try openFreakitWorkingCopy(Self.initialFreakitKit(), bank: SceneBank())
            kitFolder = folder
            updateKitAvailability()
            panel = 0
            slot = 0
            dirty = false
            status = "FREAKIT Eurorack · " + kitName
        } catch { stockError(error) }
    }

    func editStock(_ change: (inout StockKit) -> Void) {
        guard var next = stockKit else { return }
        change(&next)
        guard next.data != stockKit?.data else { return }
        do {
            let loaded = try KitFile(data: next.data, parameterCount: Int(lxr_mac_kit_count()), stock: true)
            if let plugin {
                guard plugin.write(PluginSession.stockEdit, next.data) else {
                    throw StockKit.Failure("The host changed the current kit. Reopen the LXR Original kit before editing.")
                }
            } else {
                lxr_mac_publish_kit(loaded.parameters)
            }
            kit = loaded
            kitName = loaded.name
            stockKit = next
            dirty = true
        } catch { stockError(error) }
    }

    var backupRunning = false
    var canSaveKit: Bool { currentFile == nil || dirty }
#if !LXR_PLUGIN
    weak var openManager: ManagerSession?
    func allowClose() -> Bool {
        if backupRunning || openManager?.busy == true {
            NSSound.beep()
            return false
        }
        guard dirty || editingScene else { return true }
        let alert = NSAlert()
        alert.messageText = "Save changes to “\(kitName)” before closing?"
        alert.informativeText = editingScene ? "Save includes the current scene edit." : "Unsaved kit changes will be lost."
        alert.addButton(withTitle: "Save")
        alert.addButton(withTitle: "Don’t Save")
        alert.addButton(withTitle: "Cancel").keyEquivalent = "\u{1b}"
        switch alert.runModal() {
        case .alertFirstButtonReturn:
            if editingScene { doneScene() }
            return !editingScene && saveFile(saveAs: false)
        case .alertSecondButtonReturn: return true
        default: return false
        }
    }
#endif
    func saveKit() { _ = saveFile(saveAs: false) }
    func saveKitAs() { _ = saveFile(saveAs: true) }

    private func confirmKitOverwrite(_ original: KitFolder.Entry) -> Bool {
        KitConfirmation.ask("Replace “\(original.shortTitle)”?", detail: "This cannot be undone.")
    }

    private func saveFile(saveAs: Bool) -> Bool {
        guard !editingScene else { return false }
        do {
            let name = kitName.trimmingCharacters(in: .whitespaces)
            updateKitAvailability()
            guard !kitOffline, let active = kitFolder, active.isProject else {
                throw StockKit.Failure("Project unavailable. Reconnect it to save your edits.")
            }
            if !saveAs, let current = currentFile {
                guard dirty || nameEdited else { return true }
                try LocalProjects.validate(name)
                let target = try KitSaveTarget(directory: active.source, original: current)
                guard target.original != nil, let number = current.slot else { throw SoundBank.Issue.changed }
                guard confirmKitOverwrite(current) else { return false }
                try commitFile(target, name: name, number: number, replacing: true, destination: active)
                return true
            }
            if active.local { try reloadProjects() }
            let project = try KitProjectDestination(active.source, create: false)
            switch KitSaveDialog(audio: self, project: project).run() {
            case .cancel: return false
            case .project(let input, let target, let number):
                return try target.save(slot: number) { folder, output in
                    if let original = output.original {
                        guard original.url != currentFile?.url else { throw StockKit.Failure("Choose a different slot.") }
                        guard confirmKitOverwrite(original) else { return false }
                    }
                    try commitFile(output, name: input, number: number, replacing: output.original != nil, destination: folder)
                    return true
                }
            }
        } catch { stockError(error); return false }
    }

    func renameKit() {
        let alert = NSAlert()
        alert.messageText = "Rename Kit"
        alert.informativeText = "Kit name (1–8 ASCII characters)"
        let field = NSTextField(frame: NSRect(x: 0, y: 0, width: 292, height: 24))
        field.stringValue = kitName.trimmingCharacters(in: .whitespaces)
        alert.accessoryView = field
        alert.addButton(withTitle: "Rename")
        alert.addButton(withTitle: "Cancel")
        alert.window.initialFirstResponder = field
        while alert.runModal() == .alertFirstButtonReturn {
            let name = field.stringValue.trimmingCharacters(in: .whitespaces)
            do { try LocalProjects.validate(name) }
            catch { alert.informativeText = error.localizedDescription; field.selectText(nil); continue }
            nameBinding.wrappedValue = name
            return
        }
    }

    func editedKitForTransfer() throws -> KitFolder.Entry? {
        guard dirty, let file = currentFile else { return nil }
        guard !editingScene else { throw StockKit.Failure("Finish editing the scene before copying.") }
        var snapshot = kit
        if stockKit == nil && plugin != nil { snapshot.setMidiConfiguration(currentMidiConfiguration()) }
        let bytes = try stockKit?.data ?? snapshot.document(scenes: sceneBank.encode())
        return try KitFolder.Entry(url: file.url, data: bytes, displayName: kitName)
    }

    func commitFile(_ target: KitSaveTarget, name input: String, number: Int, replacing: Bool,
                    destination: KitFolder) throws {
        let name = input.trimmingCharacters(in: .whitespaces)
        try LocalProjects.validate(name)
        guard let active = kitFolder, active.isProject, destination.isProject, (0..<128).contains(number),
              destination.source.path == target.directory.path,
              try LocalProjects.identify(target.directory) == destination.project,
              active.local ? destination.local : (!destination.local && active.source.path == destination.source.path) else {
            throw StockKit.Failure("Use Library to transfer kits between local and external projects.")
        }
        var saved = kit
        var native = stockKit
        if name != kit.name.trimmingCharacters(in: .whitespaces) {
            saved.rename(name)
            native?.rename(name)
        }
        if native == nil && plugin != nil { saved.setMidiConfiguration(currentMidiConfiguration()) }
        let plan = SampleTransfer(SampleLibrary.base(target.directory))
        let portable = !destination.local && native == nil && !SampleLibrary.voices(saved).isEmpty
        let output = portable ? try plan.kit(saved, from: VirtualSD.userRoot(), external: true) : saved
        let data = try native?.data ?? output.document(scenes: sceneBank.encode())
        let leaf = try saved.filename(slot: number, stock: native != nil)
        let entry = try plan.install { try target.write(data, replacing: replacing, slot: number, filename: leaf) }
        if let native {
            if let plugin, !plugin.write(PluginSession.stockEdit, native.data) {
                throw StockKit.Failure("Kit saved. The host changed the current kit. Reload the file to continue.")
            }
            stockKit = native
            selectStockSlot(number)
        } else {
            try finishRandomizerSave(saved)
        }
        var updated = destination
        updated.record(entry)
        kitFolder = updated
        currentFile = entry
        slot = number
        kit = saved
        kitName = saved.name
        nameEdited = false
        dirty = false
        updateKitAvailability()
        status = "Saved · \(destination.projectTitle) · \(entry.shortTitle)"
    }

    func unlockStock() {
        guard let native = stockKit else { return }
        let alert = NSAlert()
        alert.messageText = "Unlock FREAKIT features?"
        alert.informativeText = "Kits saved in FREAKIT format require FREAKIT firmware. The original LXR firmware cannot load them.\n\nCreate a FREAKIT working copy of “\(KitFile.displayName(native.name))” with your current edits. You can also save a separate original SND first."
        alert.addButton(withTitle: "Create FREAKIT Copy")
        alert.addButton(withTitle: "Save Original Edits First")
        alert.addButton(withTitle: "Cancel").keyEquivalent = "\u{1b}"
        switch alert.runModal() {
        case .alertFirstButtonReturn: break
        case .alertSecondButtonReturn: guard saveFile(saveAs: false) else { return }
        default: return
        }
        do {
            let loaded = try KitFile(data: stockKit?.data ?? native.data, parameterCount: Int(lxr_mac_kit_count()), stock: true)
            let folder = kitFolder
            try openFreakitWorkingCopy(loaded, bank: SceneBank())
            kitFolder = folder
        } catch { stockError(error) }
    }

    @Published var dirty = false
    @Published var panel = 0
    @Published var slot = 0
    @Published var storageReady = false
    @Published var startupWarning: String?
    private var library: VirtualSD?
    private var editorGlobals = Data()
    private var nameEdited = false
    @Published var values: [Int: Double] = [:]
    @Published private var fxReturns: [UInt8] = []
    @Published var selected = 0
    @Published var openHat = false
    @Published var velocity = 127.0
    @Published var status = "Ready · Press TRIGGER or Space"
    private let engine = AVAudioEngine()
    @Published private(set) var midiSettings = MidiSettings()
    @Published private(set) var midiPreset = MidiPreset.classic
    @Published var midiConfigPresented = false
    private let midiInput = MidiInput()
    private static let midiInputPreference = "lxrMidiInputID"
    private var source: AVAudioSourceNode?
#if !LXR_PLUGIN
    let sequencer = StandaloneSequencer()
#endif

    init(plugin: PluginSession? = nil) {
        self.plugin = plugin
        if plugin == nil { lxr_mac_cpu_reference() }
        kit = Self.initialFreakitKit()
        referenceKit = kit
        nativeParameters = (0..<6).map { voice in
            (0..<Int(lxr_mac_count(Int32(voice)))).map { index in
                let id = lxr_mac_parameter(Int32(voice), Int32(index))
                let maxValue = Int(lxr_mac_max(id))
                var options: [String] = []
                if lxr_mac_option(id, 0) != nil {
                    options = (0...maxValue).map { String(cString: lxr_mac_option(id, Int32($0))) }
                }
                return SoundParameter(id: Int(id), section: Int(lxr_mac_section(Int32(voice), Int32(index))),
                    label: String(cString: lxr_mac_label(Int32(voice), Int32(index))), maximum: maxValue, options: options)
            }
        }
        lfos = (0..<6).map { generator in
            func parameter(_ control: LxrLFOControl) -> SoundParameter {
                let id = lxr_mac_lfo_parameter(Int32(generator), control)
                let maximum = Int(lxr_mac_max(id))
                let options = (0...maximum).compactMap { value in
                    lxr_mac_option(id, Int32(value)).map { String(cString: $0) }
                }
                return SoundParameter(id: Int(id), section: 7, label: String(cString: lxr_mac_lfo_label(control)),
                                      maximum: maximum, options: options)
            }
            return LFOParameters(frequency: parameter(LXR_LFO_FREQUENCY), waveform: parameter(LXR_LFO_WAVEFORM),
                                 phaseOffset: parameter(LXR_LFO_PHASE_OFFSET), retrigger: parameter(LXR_LFO_RETRIGGER))
        }
        master = (0..<Int(lxr_mac_master_count())).map { index in
            let id = lxr_mac_master_parameter(Int32(index))
            let maximum = Int(lxr_mac_max(id))
            let options = lxr_mac_option(id, 0) == nil ? [] : (0...maximum).map { String(cString: lxr_mac_option(id, Int32($0))) }
            return SoundParameter(id: Int(id), section: 0, label: String(cString: lxr_mac_master_label(Int32(index))), maximum: maximum, options: options)
        }
        refreshValues()
        if let plugin {
            syncPlugin()
            let overrides = Array(plugin.read(PluginSession.sceneOverride))
            var restored: [Int: Double] = [:]
            for offset in stride(from: 0, to: max(0, overrides.count - 2), by: 3) {
                let id = Int(overrides[offset]) | (Int(overrides[offset + 1]) << 8)
                restored[id] = Double(overrides[offset + 2])
            }
            manualOverrides = restored
            syncMorphRuntime()
            storageReady = true
            status = "VST3 · State is saved in the host project"
        }
        do {
            try connectLibrary()
            do { try prepareLocalProjects() }
            catch { startupWarning = error.localizedDescription }
            if plugin != nil { return }
            if let folder = kitFolder, folder.entries.isEmpty, folder.conflicts.isEmpty, folder.skipped == 0 {
                startKit(in: folder, original: true)
            } else {
                let initial = normalizedKit(kit)
                install(initial, globals: editorGlobals)
                referenceKit = initial
                status = "Ready · " + (kitFolder?.projectTitle ?? "No project")
            }
            storageReady = true
            if let stored = UserDefaults.standard.object(forKey: Self.midiInputPreference) as? NSNumber,
               let source = MidiInput.sources().first(where: { $0.id == stored.int32Value }) {
                try? selectMidiInput(source)
            }
        } catch {
            status = "Storage · \(error.localizedDescription)"
            if plugin == nil { startupWarning = status }
        }
    }
    var sharedLibraryAvailable: Bool { sharedPresets != nil }
    var virtualSDAvailable: Bool { library != nil }

    private func connectLibrary() throws {
        var globals = [UInt8](repeating: 0, count: Int(lxr_mac_globals_count()))
        lxr_mac_globals_defaults(&globals)
        editorGlobals = UserDefaults.standard.data(forKey: "FreakitEditorGlobals") ?? Data(globals)
        let root = try VirtualSD.userRoot()
        sharedPresets = SharedPresetLibrary(root: root)
        library = try? VirtualSD(root: root, defaultKit: kit, defaultGlobals: Data(globals),
                                 ownsStandaloneSession: false, createProjectIfMissing: false)
    }

    enum RandomizerAction { case roll, undo, revert }

    func randomize(_ target: Int, amount: Int = 0, type: Int = 0, locks: UInt32 = 0,
                   action: RandomizerAction = .roll) {
        guard (0...6).contains(target) else { return }
        if plugin == nil && randomizer == nil { randomizer = RandomizerSession() }
        guard let state = randomizerState else {
            status = "Randomizer is unavailable"
            return
        }
        var bytes = kit.parameters
        var batch = LxrRandomizerBatch()
        let changed: Int32
        let label = target == 6 ? "Kit" : "Voice \(target + 1)"
        let result: String
        switch action {
        case .roll:
            changed = lxr_randomizer_roll(state, bytes, UInt32(target), UInt32(clamping: amount),
                                          UInt32(clamping: type), locks, &batch)
            result = changed == 0 ? "No parameters changed" : "\(batch.count) parameters varied"
        case .undo:
            changed = lxr_randomizer_undo(state, bytes, UInt32(target), &batch)
            result = changed == 0 ? "No randomization to undo" : "Randomization undone"
        case .revert:
            let reference = randomizerReference
            changed = reference.count == bytes.count ?
                lxr_randomizer_revert(state, bytes, reference, UInt32(target), &batch) : 0
            result = changed == 0 ? "No compatible changes to revert" : "Saved sound restored"
        }
        guard changed != 0 else {
            status = "\(label) · \(result)"
            return
        }
        let count = Int(batch.count)
        withUnsafePointer(to: &batch.changes) {
            $0.withMemoryRebound(to: LxrRandomizerChange.self, capacity: Int(LXR_RANDOM_MAX)) { changes in
                for index in 0..<count {
                    let change = changes[index]
                    bytes[Int(change.parameter)] = change.value
                    if plugin == nil { lxr_mac_set(Int32(change.parameter), Int32(change.value)) }
                }
            }
        }
        kit.assignRack(bytes)
        refreshValues()
        dirty = true
        if plugin != nil && !persist(nativeWorking: true) {
            status = "Could not apply the Randomizer edit to this VST3 instance"
            return
        }
        status = "\(label) · \(result)"
    }

    private var randomizerState: OpaquePointer? { plugin?.randomizer() ?? randomizer?.state }
    private var randomizerReference: [UInt8] { plugin == nil ? referenceKit.parameters : pluginRandomizerReference }

    private func refreshRandomizerAvailability(_ bytes: [UInt8]) {
        let undo = randomizerState.map { lxr_randomizer_undo_mask($0, bytes) } ?? 0
        let reference = randomizerReference
        let revert = reference.count == bytes.count ? lxr_randomizer_revert_mask(bytes, reference) : 0
        if randomUndoMask != undo { randomUndoMask = undo }
        if randomRevertMask != revert { randomRevertMask = revert }
    }

    private func randomizerBaseline() -> KitFile {
        guard let state = randomizerState else { return kit }
        let bytes = kit.parameters
        var baseline = bytes
        lxr_randomizer_save_view(state, bytes, &baseline)
        guard bytes != baseline else { return kit }
        var document = kit
        document.assignRack(baseline)
        return document
    }

    private func finishRandomizerSave(_ saved: KitFile) throws {
        if let plugin {
            guard plugin.write(PluginSession.saveKit, saved.data) else {
                throw VirtualSD.Failure.message("The file was saved, but the VST3 kit reference could not be updated.")
            }
            pluginRevision = plugin.revision()
            pluginRandomizerReference = saved.parameters
        }
        if let state = randomizerState { lxr_randomizer_commit(state) }
        referenceKit = saved
        refreshRandomizerAvailability(kit.parameters)
    }

    private func forgetRandomizerEdit(_ parameter: Int) {
        if let state = randomizerState {
            lxr_randomizer_forget_parameter(state, UInt32(clamping: parameter))
        }
        refreshRandomizerAvailability(kit.parameters)
    }

    private func refreshValues() {
        let bytes = kit.parameters
        duckKitBytes = bytes
        values = Dictionary(uniqueKeysWithValues: bytes.enumerated().map { ($0.offset, Double($0.element)) })
        for column in 0..<3 {
            let id = fixedMasterParameter(column).id
            values[id] = Double(MasterFxKit_fixed_get(bytes, UInt32(id)))
        }
        for slot in 0..<18 {
            let id = lxr_mac_matrix_parameter(Int32(slot))
            values[Int(id)] = Double(lxr_mac_matrix_code(bytes, Int32(slot)))
        }
        refreshRandomizerAvailability(bytes)
    }

    func matrixDestination(channel: Int, slot: Int) -> SoundParameter {
        let id = lxr_mac_matrix_parameter(Int32(channel * 3 + slot))
        let maximum = Int(lxr_mac_max(id))
        let items: [(Int, String)] = (Int(MATRIX_OFF)...maximum).compactMap { code in
            let target = Matrix_kit_target(kit.parameters, UInt32(channel), UInt32(code))
            return target.label.map { (code, String(cString: $0)) }
        }
        return SoundParameter(id: Int(id), section: 8, label: "Destination", maximum: maximum,
                              options: items.map { $0.1 }, optionValues: items.map { $0.0 })
    }
    var nameBinding: Binding<String> {
        Binding(get: { self.kitName }, set: { name in
            guard !self.editingScene, name != self.kitName, name.utf8.count <= 8,
                  name.utf8.allSatisfy({ (32...126).contains($0) }) else { return }
            if name.trimmingCharacters(in: .whitespaces).isEmpty {
                self.kitName = name
                self.dirty = true
                return
            }
            if self.stockKit != nil {
                self.editStock { $0.rename(name) }
                self.kitName = name
                return
            }
            self.kitName = name; self.nameEdited = true; self.dirty = true
            self.kit.rename(name)
            self.status = self.kit.name == name ? "Name changed · Save Kit to keep changes" :
                "Name on the hardware module · \(self.kit.name)"
            self.persist(nativeWorking: true)
        })
    }
    @discardableResult func persist(nativeWorking: Bool = false) -> Bool {
        if let plugin {
            guard nativeWorking else { return true }
            let baseline = randomizerBaseline()
            let saved = baseline.data == kit.data ? plugin.write(PluginSession.kit, kit.data) :
                plugin.auditionKit(kit.data, baseline: baseline.data)
            if saved { pluginRevision = plugin.revision() }
            return saved
        }
        return true
    }

    private func normalizedKit(_ loaded: KitFile) -> KitFile {
        var upgraded = loaded
        var bytes = loaded.parameters
        var changed = MasterFxKit_has(bytes) == 0
        if changed { MasterFxKit_materialize(&bytes) }
        for channel in UInt32(0)..<6 {
            if rack_upgrade_techno_core(&bytes, channel) != 0 { changed = true }
#if FREAKIT_EURO_STANDARD
            // Raw zero is the unused sustain byte in earlier preview kits.
            if rack_engine(bytes, channel) == UInt8(ASB_ENGINE) {
                let id = Int(rack_parameter(channel, UInt32(ASB_ENGINE), UInt32(ASB_SUSTAIN)))
                if bytes[id] == 0 { bytes[id] = 71; changed = true }
                let sub = Int(rack_parameter(channel, UInt32(ASB_ENGINE), UInt32(ASB_SUB)))
                if bytes[sub] == 0 { bytes[sub] = UInt8(ASB_SUB_CENTER); changed = true }
            }
#endif
        }
        if changed { upgraded.assignRack(bytes) }
        return upgraded
    }
    private func install(_ loaded: KitFile, globals: Data, resumeAudio: Bool = false) {
        fxSelections.removeAll()
        soundSelections.removeAll()
        var shouldResume = resumeAudio || midiInput.connected
#if !LXR_PLUGIN
        shouldResume = shouldResume || sequencer.playing
#endif
        let running = engine.isRunning && shouldResume
        engine.stop()
        let bytes = loaded.parameters
        clearManualOverrides()
        av_sample_host_sync(bytes)
        lxr_mac_load(bytes)
        publishAudition()
        engines = (0..<6).map { Int(lxr_mac_rack_engine(bytes, UInt32($0))) }
        kit = loaded; kitName = loaded.name; nameEdited = false; dirty = false
        randomizer = nil
        randomUndoMask = 0
        refreshValues()
        fxReturns = kit.fxReturns
        lxr_mac_publish_fx_returns(fxReturns)
        var midi = loaded.midiConfiguration ?? lxr_midi_defaults()
        refreshMidiSettings(midi)
        lxr_mac_publish_midi(&midi)
        installGlobals(globals)
        if running {
            do { try engine.start() }
            catch {
                status = "Could not start audio · \(error.localizedDescription)"
#if !LXR_PLUGIN
                if sequencer.playing {
                    sequencer.setPlaying(false)
                    sequencer.audioError = error.localizedDescription
                }
#endif
            }
        }
    }
    private func installGlobals(_ globals: Data) {
        performanceConfig = PerformanceConfig(globals: globals, currentSize: Int(lxr_mac_globals_count()))
        globals.withUnsafeBytes { bytes in
            lxr_mac_globals_load(bytes.bindMemory(to: UInt8.self).baseAddress, Int32(bytes.count))
        }
    }
    func exportLibrary(_ manager: ManagerSession) {
        guard let library else { return }
        let dialog = NSSavePanel()
        dialog.title = "Export entire library"
        dialog.message = "Choose a new folder on disk or USB for all sound banks, Send FX, WAV files, MIDI presets and saved library projects."
#if !LXR_PLUGIN
        dialog.message += " Includes saved sequencer patterns."
#endif
        dialog.nameFieldStringValue = "Freakit Library"
        dialog.prompt = "Export"
        guard dialog.runModal() == .OK, let target = dialog.url else { return }
        manager.runLibrary("Exporting library…", operation: {
            try library.backupLibrary(to: target, portable: true)
        }) {
            self.status = "Library exported to \(target.path)"
            return self.status
        }
    }

    nonisolated private static func approveLibraryReplacement(_ url: URL) -> Bool {
        DispatchQueue.main.sync {
            if url.pathExtension == "fkpattern" {
                return KitConfirmation.ask("Replace saved pattern?", detail: url.lastPathComponent)
            }
            let wav = url.pathExtension.lowercased() == "wav"
            return KitConfirmation.ask(wav ? "Replace WAV file?" : "Replace saved preset?",
                detail: wav ? url.lastPathComponent + "\nThis affects every sound using this WAV." : url.pathComponents.suffix(4).joined(separator: "/"))
        }
    }

#if !LXR_PLUGIN
    func transferLibrary(at url: URL, restoring: Bool) async throws {
        guard let library, !backupRunning else { throw StockKit.Failure("Library unavailable.") }
        backupRunning = true
        defer { backupRunning = false }
        let active = kitFolder?.project.flatMap { project in openProjectLock.map { (project, $0) } }
        if restoring {
            guard kitFolder?.project == nil || active != nil else { throw SoundBank.Issue.changed }
            let resolve = PresetConflict.onMain(presetResolver(true))
            openProjectLock = try await Task.detached(priority: .userInitiated) {
                try library.restoreLibrary(from: url, openProject: active, resolve: resolve,
                                           approve: Self.approveLibraryReplacement)
            }.value
            localProjects = library.index.projects
            refreshManagedPresets()
            refreshKitList()
            sequencer.refreshLibrary()
        } else {
            try await Task.detached(priority: .userInitiated) {
                try library.backupLibrary(to: url, portable: true)
            }.value
        }
    }
#endif

    func importManagedLibrary(_ selection: URL, manager: ManagerSession) throws {
        guard let library else { throw StockKit.Failure("The local library is unavailable.") }
        let archive = VirtualSD.libraryArchive(at: selection)
        var extra = ""
#if !LXR_PLUGIN
        extra = " Saved patterns are merged when present."
#endif
        if let archive {
            guard confirm("Import entire library?",
                          detail: "Merge all banks, Send FX, WAV files, MIDI presets and saved library projects from \(archive.lastPathComponent).\(extra) You can apply one choice to all preset conflicts. WAV replacements are confirmed separately. Cancel keeps your library unchanged.",
                          button: "Import") else { return }
        } else {
            guard confirm("Import sounds, Send FX and WAV files?", detail: selection.path, button: "Import") else { return }
        }
        let resolve = PresetConflict.onMain(presetResolver(true))
        manager.runLibrary("Importing library…", operation: {
            let approve = Self.approveLibraryReplacement
            if let archive { try library.restoreLibrary(from: archive, resolve: resolve, approve: approve) }
            else { try library.importPresetFolder(selection, resolve: resolve, approve: approve) }
        }) {
            self.refreshManagedPresets()
            do { try self.prepareLocalProjects(); self.refreshKitList() }
            catch { self.stockError(error) }
#if !LXR_PLUGIN
            self.sequencer.refreshLibrary()
#endif
            self.status = "Library imported from \(selection.lastPathComponent)"
            return self.status
        }
    }

    private struct AvailableModule {
        let name: String
        let requirement: ModuleRequirement
    }
    private static let modulators = [
        AvailableModule(name: "LFO", requirement: ModuleRequirement(kind: "modulator", id: "lxr.modulator.lfo", version: 1)),
        AvailableModule(name: "Modulation Matrix", requirement: ModuleRequirement(kind: "modulator", id: "lxr.modulator.matrix", version: 1)),
        AvailableModule(name: "Filter Envelope", requirement: ModuleRequirement(kind: "modulator", id: "lxr.filter-envelope", version: 1)),
        AvailableModule(name: "Cutoff Offset", requirement: ModuleRequirement(kind: "modulator", id: "lxr.filter-offset", version: 1))
    ]

    private static func instrumentModule(_ engine: Int) -> AvailableModule? {
        guard let module = rack_instrument(UInt32(clamping: engine))?.pointee else { return nil }
        return AvailableModule(name: String(cString: module.name),
                               requirement: ModuleRequirement(kind: "instrument", id: String(cString: module.id), version: 1))
    }

    private static func effectModule(_ type: Int32) -> AvailableModule? {
        guard type > 0, let id = lxr_mac_fx_module_id(type),
              let name = lxr_mac_option(lxr_mac_fx_header(0, LXR_FX_TYPE), type) else { return nil }
        return AvailableModule(name: String(cString: name), requirement: ModuleRequirement(kind: "effect",
            id: String(cString: id), version: Int(lxr_mac_fx_module_version(type))))
    }

    private static func usedModules(in kit: KitFile) -> [AvailableModule] {
        let bytes = kit.parameters
        let voices = (0..<6).compactMap { instrumentModule(Int(lxr_mac_rack_engine(bytes, UInt32($0)))) }
        let effects = (0..<Int(LXR_LIBRARY_SENDS)).compactMap { bus in
            effectModule(Int32(bytes[Int(lxr_mac_fx_header(Int32(bus), LXR_FX_TYPE))]))
        }
        var seen = Set<ModuleRequirement>()
        return (voices + effects + modulators).filter { seen.insert($0.requirement).inserted }
    }

    func firmwareKitExport() throws -> FirmwareKitExport {
        guard !editingScene else { throw VirtualSD.Failure.message("Finish editing the scene before exporting the kit.") }
        let baseline = randomizerBaseline()
        let filename = try baseline.filename(slot: slot)
        return FirmwareKitExport(fileName: filename, kit: try baseline.document(scenes: sceneBank.encode(), hardware: true),
                                 requiredModules: Self.usedModules(in: kit).map(\.name))
    }

    func exportHardwareKit() {
        let dialog = NSSavePanel()
        dialog.title = "Export Kit for Eurorack"
        dialog.nameFieldStringValue = kit.name
        guard dialog.runModal() == .OK, let target = dialog.url else { return }
        do {
            try VirtualSD.ensureLocalExport(target)
            try VirtualSD.ensureLocalExport(target.deletingLastPathComponent())
            guard !FileManager.default.fileExists(atPath: target.path) else {
                throw VirtualSD.Failure.message("Choose a new folder for the Eurorack kit.")
            }
            let export = try firmwareKitExport()
            let stage = target.deletingLastPathComponent().appendingPathComponent(".lxr-kit-" + UUID().uuidString)
            defer { try? FileManager.default.removeItem(at: stage) }
            try FileManager.default.createDirectory(at: stage, withIntermediateDirectories: false)
            try export.includeSamples(in: stage)
            try export.kit.write(to: stage.appendingPathComponent(export.fileName), options: .atomic)
            try ModuleManifest(modules: Self.usedModules(in: kit).map(\.requirement)).write(in: stage)
            try FileManager.default.moveItem(at: stage, to: target)
            status = "Exported kit and Performance Scenes to \(target.lastPathComponent)"
        } catch { status = "Export Kit · \(error.localizedDescription)" }
    }
    // Keep both legacy automation IDs and the exact stored time until a gesture.
    func delayValues(_ p: SoundParameter) -> (position: Double, ms: Double)? {
        guard let modeID = p.delayModeID else { return nil }
        let mode = UInt32(controlValue(modeID).rounded())
        let time = UInt32(controlValue(p.id).rounded())
        let range = UInt32(controlValue(p.id + 1).rounded())
        return (Double(Delay_panelPosition(mode, time, range)), Double(Delay_panelMs(mode, time, range)))
    }

    private func setDelayTime(_ p: SoundParameter, position: Double?) {
        guard let old = delayValues(p) else { return }
        if !editingScene { syncMorphRuntime() }
        let ids = [p.id, p.id + 1]
        let owned = ids.filter { canOverrideSceneParameter($0) }
        let fields = owned.isEmpty ? ids : owned
        var draft = sceneDraft
        for id in fields {
            let raw: Int
            if let position {
                // A legacy scene may own only one component of the time.
                let next = owned.count == 1 ? controlValue(id) + position - old.position : position
                raw = max(0, min(127, Int(next.rounded())))
            } else {
                raw = Int(rack_parameter_default(kit.parameters, UInt32(id)))
                guard (0...127).contains(raw) else { return }
            }
            if editingScene {
                guard canEditSceneParameter(id), draft != nil,
                      lxr_scene_set(&draft!, UInt32(id), UInt32(sceneEditModules[id]), UInt32(raw)) != 0 else {
                    status = "Cannot add both delay time controls to the scene."
                    return
                }
            } else if controlValue(id) != Double(raw) {
                let field = SoundParameter(id: id, section: p.section, label: id == p.id ? "Time" : "Range",
                                           maximum: 127, options: [])
                binding(field).wrappedValue = Double(raw)
            }
        }
        if editingScene, let draft, previewSceneDraft(draft) { sceneDraft = draft }
    }

    func resetParameter(_ parameter: SoundParameter) {
        if stockKit != nil {
            guard let control = StockKit.editorControls[parameter.id] else { return }
            let offset = 8 + parameter.id
            let initial = offset < Int(lxr_stock_init_size()) ? Int(lxr_stock_init_kit()[offset]) : 0
            editStock { $0.set(control, initial) }
            return
        }
        if parameter.delayModeID != nil { setDelayTime(parameter, position: nil); return }
        let slot = parameter.id - Int(lxr_mac_master_fx_parameter(0))
        let raw: Int32
        if (0..<Int(LXR_MASTER_SLOTS)).contains(slot),
           let effect = lxr_master_fx_definition(MasterFxKit_type(kit.parameters, UInt32(slot))) {
            raw = Int32(effect.pointee.neutral)
        } else {
            raw = isDuckDepth(parameter.id) ? 0 : rack_parameter_default(kit.parameters, UInt32(clamping: parameter.id))
        }
        guard raw >= 0, Int(raw) <= parameter.maximum,
              parameter.options.isEmpty ||
              (parameter.optionValues ?? Array(parameter.options.indices)).contains(Int(raw)),
              Int(controlValue(parameter.id)) != Int(raw) else { return }
        binding(parameter).wrappedValue = Double(raw)
    }

    func outputAllowed(_ id: Int, _ value: Int) -> Bool {
        let bytes = kit.parameters
        if rack_value_allowed(bytes, UInt32(clamping: id), UInt32(clamping: value)) == 0 { return false }
        let mask = FxKit_outputMask(bytes, UInt32(clamping: id)) & FxKit_typeMask(bytes, UInt32(clamping: id))
        return mask == UInt32.max || ((0...8).contains(value) && mask & (1 << value) != 0)
    }

    func binding(_ p: SoundParameter) -> Binding<Double> {
        if stockKit != nil {
            return Binding(get: { self.controlValue(p.id) }, set: { value in
                guard value.isFinite, let control = StockKit.editorControls[p.id] else { return }
                self.editStock { $0.set(control, Int(value.rounded())) }
            })
        }
        if p.delayModeID != nil {
            return Binding(get: { self.delayValues(p)?.position ?? 0 }, set: { value in
                if value.isFinite { self.setDelayTime(p, position: value) }
            })
        }
        return Binding(get: { self.controlValue(p.id) }, set: { value in
            guard value.isFinite, self.outputAllowed(p.id, Int(value.rounded())) else { return }
            if self.editingScene {
                let target = UInt8(clamping: Int(value.rounded()))
                if self.controlValue(p.id) != Double(target) { self.editSceneParameter(p.id, target: target) }
                return
            }
            self.syncMorphRuntime()
            if let entry = self.activeSceneEntry(p.id) {
                self.overrideSceneParameter(entry, value: UInt8(clamping: Int(value.rounded())))
                return
            }
            if MasterFxKit_is_fixed(UInt32(p.id)) != 0 {
                let fields: [DuckControl] = [.masterCrush, .masterDepth, .masterDrive]
                if let column = (0..<3).first(where: { self.fixedMasterParameter($0).id == p.id }) {
                    self.setDuck(fields[column], Int(value.rounded()))
                    self.values[p.id] = Double(self.duckValue(fields[column]))
                }
                return
            }
            if (0..<3).contains(where: { Int(lxr_mac_fx_header(Int32($0), LXR_FX_TYPE)) == p.id }) {
                var bytes = self.kit.parameters
                let type = UInt32(clamping: Int(value.rounded()))
                guard bytes[p.id] != type, FxKit_assign(&bytes, UInt32(p.id), type) != 0 else { return }
                self.kit.assignRack(bytes)
                self.fxSelections.removeAll()
                self.publishWorkingKit()
                return
            }
            guard self.values[p.id] != value else { return }
            self.values[p.id] = value
            if let index = p.modularHatIndex, [Int(MH_LOW.rawValue), Int(MH_LOW_CUT.rawValue)].contains(index),
               self.kit.parameters[p.id] != UInt8(value.rounded()) {
                let marker = p.id - index + Int(MH_EQ_BYTE)
                let eq = index == Int(MH_LOW_CUT.rawValue) || self.kit.parameters[marker] == UInt8(MH_EQ_CONTINUOUS)
                    ? MH_EQ_CONTINUOUS : MH_EQ_FULL
                if self.kit.parameters[marker] != UInt8(eq) {
                    self.kit.set(marker, UInt8(eq))
                    self.values[marker] = Double(eq)
                    if self.plugin == nil { lxr_mac_set(Int32(marker), Int32(eq)) }
                }
            }
            self.kit.set(p.id, UInt8(value.rounded()))
            if self.isDuckDepth(p.id) { self.duckKitBytes = self.kit.parameters }
            self.forgetRandomizerEdit(p.id)
            let firstOutput = Int(lxr_mac_output_parameter(0))
            if (firstOutput...Int(lxr_mac_output_parameter(5))).contains(p.id) {
                let mask = Int(lxr_mac_direct_a_parameter())
                self.values[mask] = Double(self.kit.parameters[mask])
            }
            self.dirty = true
            self.persist(nativeWorking: true)
            if let plugin = self.plugin {
                plugin.setParameter(Int32(p.id), Int32(value.rounded()))
            } else if self.isDuckDepth(p.id) {
                lxr_mac_publish_duck(self.duckKitBytes)
            } else {
                lxr_mac_set(Int32(p.id), Int32(value.rounded()))
            }
        })
    }
    private func isDuckDepth(_ id: Int) -> Bool {
        duck_depth_parameter(UInt32(clamping: id)) != 0
    }

    func duckDepthParameter(_ target: Int) -> SoundParameter {
        SoundParameter(id: Int(lxr_mac_duck_depth_parameter(Int32(target))), section: 6,
                       label: "DCK", maximum: 100, options: [], displaysPercent: true)
    }

    func fixedMasterParameter(_ column: Int) -> SoundParameter {
        SoundParameter(id: Int(MasterFxKit_fixed_id(UInt32(column))), section: 6,
                       label: ["CRS", "DCK", "Drive"][column], maximum: 100, options: [], displaysPercent: column == 1)
    }

    func duckValue(_ field: DuckControl) -> Int {
        duckKitBytes.isEmpty ? 0 : field.read(duckKitBytes)
    }

    func setDuck(_ field: DuckControl, _ value: Int) {
        guard !editingScene, duckValue(field) != value else { return }
        let limit = Int(DUCK_OFFSET_MAX)
        guard value >= (field == .offset ? -limit : 0), value <= limit else { return }
        let previous = kit
        let wasDirty = dirty
        kit.setDuck(field, value: value)
        duckKitBytes = kit.parameters
        dirty = true
        if plugin == nil {
            lxr_mac_publish_duck(duckKitBytes)
            persist(nativeWorking: true)
        } else if !persist(nativeWorking: true) {
            kit = previous
            duckKitBytes = previous.parameters
            dirty = wasDirty
            status = "Could not apply Master FX or Duck settings to this VST3 instance"
        }
    }

    func returnBinding(bus: Int, field: Int) -> Binding<Double> {
        let index = bus * 4 + field
        return Binding(get: {
            if self.fxReturns.indices.contains(index) { return Double(self.fxReturns[index]) }
            return field == 0 ? Double(LXR_RETURN_PAN_CENTER) : 0
        }, set: { value in
            guard !self.editingScene else { return }
            self.kit.setFxReturn(index, UInt8(value.rounded()))
            self.fxReturns = self.kit.fxReturns
            if self.plugin == nil { lxr_mac_publish_fx_returns(self.fxReturns) }
            self.dirty = true
            self.persist(nativeWorking: true)
        })
    }
    func refreshSamples() {
        if plugin == nil && stockKit == nil && engines.contains(Int(ASP_ENGINE)) {
            av_sample_host_refresh(kit.parameters)
        }
    }

    private func startAudio() throws {
        if source == nil {
            let format = AVAudioFormat(standardFormatWithSampleRate: lxr_mac_sample_rate(), channels: 2)!
#if !LXR_PLUGIN
            let renderState = sequencer.renderState
#endif
            let node = AVAudioSourceNode(format: format) { _, _, count, buffers in
                let audio = UnsafeMutableAudioBufferListPointer(buffers)
                guard audio.count >= 2, let left = audio[0].mData, let right = audio[1].mData else { return noErr }
#if !LXR_PLUGIN
                renderState.render(left: left.assumingMemoryBound(to: Float.self),
                                   right: right.assumingMemoryBound(to: Float.self), count: count)
#else
                lxr_mac_render(left.assumingMemoryBound(to: Float.self), right.assumingMemoryBound(to: Float.self), count)
#endif
                return noErr
            }
            engine.attach(node)
            engine.connect(node, to: engine.mainMixerNode, format: format)
            engine.mainMixerNode.outputVolume = 1
            source = node
            engine.prepare()
        }
        if !engine.isRunning { try engine.start() }
    }

#if !LXR_PLUGIN
    var sequencerTrackNames: [String] {
        let supportsOpen = engines.map { $0 == 5 || $0 == Int(MH_ENGINE) }
        let tracks = engines.indices.map { channel in
            voiceName(channel) + (supportsOpen[channel] ? " · Closed" : "")
        }
        let last = engines.count - 1
        return tracks + [voiceName(last) + (supportsOpen[last] ? " · Open" : " · Trigger 7")]
    }

    func toggleSequencerPlayback() {
        if sequencer.playing {
            sequencer.setPlaying(false)
        } else {
            do {
                try startAudio()
                sequencer.audioError = nil
                sequencer.setPlaying(true)
            } catch {
                sequencer.audioError = error.localizedDescription
                status = "Could not start audio · \(error.localizedDescription)"
            }
        }
    }
#endif

    func trigger() {
        if let plugin {
            plugin.trigger(Int32(selected), openHat ? 1 : 0, Int32(velocity.rounded()))
            return
        }
        do {
            try startAudio()
            lxr_mac_trigger(Int32(selected), openHat ? 1 : 0, Int32(velocity.rounded()))
        } catch { status = "Could not start audio · \(error.localizedDescription)" }
    }

}

#if !LXR_PLUGIN
// Preserve SwiftUI's window delegate for layout, restoration and window lifecycle.
@MainActor private final class EditorCloseGuard: NSObject, NSApplicationDelegate, NSWindowDelegate {
    weak var audio: DrumAudio?
    weak var original: NSWindowDelegate?
    func attach(_ window: NSWindow, audio: DrumAudio) {
        self.audio = audio
        if window.delegate !== self {
            original = window.delegate
            window.delegate = self
        }
    }
    override func responds(to selector: Selector!) -> Bool {
        super.responds(to: selector) || original?.responds(to: selector) == true
    }
    override func forwardingTarget(for selector: Selector!) -> Any? {
        original?.responds(to: selector) == true ? original : super.forwardingTarget(for: selector)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard original?.windowShouldClose?(sender) != false else { return false }
        return audio?.allowClose() ?? true
    }
    func windowWillClose(_ notification: Notification) {
        audio = nil
        original?.windowWillClose?(notification)
    }
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        audio?.allowClose() == false ? .terminateCancel : .terminateNow
    }
}

@main
struct LXREditorApp: App {
    @NSApplicationDelegateAdaptor(EditorCloseGuard.self) private var guardDelegate
    var body: some Scene {
        let title = "Freakit Editor"
        Window(title, id: "editor") { ContentView(onWindow: guardDelegate.attach) }
            .defaultSize(width: LXRLayout.editorSize.width, height: LXRLayout.editorSize.height + SequencerLayout.barHeight)
            .windowResizability(.contentSize)
    }
}
#endif

extension DrumAudio {
    var morphBinding: Binding<Double> {
        Binding(get: { self.morphAmount }, set: { self.setMorph($0) })
    }
    func sceneTitle(_ index: Int) -> String {
        let title = sceneBank.scenes[index].title
        return title.isEmpty ? "Scene \(index + 1)" : title
    }
    func selectScene(_ index: Int) {
        guard !editingScene, SceneBank.slots.contains(index) else { return }
        if let plugin {
            activeScene = index
            pendingScene = nil
            plugin.setParameter(PluginSession.activeScene, Int32(index))
            syncMorphRuntime()
            return
        }
        if index == activeScene { pendingScene = nil; return }
        if pendingScene != index { clearManualOverrides() }
        if morphAmount > 0 { pendingScene = index; return }
        activeScene = index
        pendingScene = nil
        publishScene()
    }
    func resetMorph() {
        guard !editingScene else { return }
        clearManualOverrides()
        setMorph(0)
    }
    private func setMorph(_ value: Double) {
        guard !editingScene, value.isFinite else { return }
        let amount = Int32((min(100, max(0, value)) * 10).rounded())
        if let plugin {
            plugin.setParameter(PluginSession.morph, amount)
        } else {
            lxr_mac_scene_amount(UInt32(amount))
        }
        syncMorphRuntime()
    }
    private func clearManualOverrides() {
        if let plugin { _ = plugin.write(PluginSession.sceneOverride, Data()) }
        else { lxr_mac_scene_clear_overrides() }
        if !manualOverrides.isEmpty { manualOverrides.removeAll() }
    }
    func syncMorphRuntime() {
        let generation = plugin.map { UInt32(bitPattern: $0.parameter(PluginSession.overrideGeneration)) }
            ?? lxr_mac_scene_override_generation()
        if overrideGeneration != generation {
            overrideGeneration = generation
            if !manualOverrides.isEmpty { manualOverrides.removeAll() }
        }
        guard !editingScene else { return }
        let requested = plugin.map { $0.parameter(PluginSession.morph) } ?? Int32(lxr_mac_scene_requested_amount())
        let amount = Double(requested) / 10
        if morphAmount != amount { morphAmount = amount }
        if let plugin {
            let scene = Int(plugin.parameter(PluginSession.activeScene))
            if SceneBank.slots.contains(scene), activeScene != scene { activeScene = scene }
        } else if morphAmount == 0, let pendingScene {
            selectScene(pendingScene)
        }
    }
    private func publishScene() {
        if let plugin {
            do {
                if plugin.write(PluginSession.preview, try sceneBank.encode()) { pluginRevision = plugin.revision() }
            } catch { status = "Performance Scene · \(error.localizedDescription)" }
            return
        }
        var scene = sceneBank.scenes[activeScene]
        lxr_mac_scene_select(&scene)
    }
    private func previewSceneDraft(_ draft: LxrScene) -> Bool {
        if let plugin {
            do {
                var preview = sceneBank
                preview.scenes[activeScene] = draft
                guard try plugin.previewSceneEdit(activeScene, updating: editingScene, bank: preview.encode()) else {
                    status = "Could not preview the Performance Scene."
                    return false
                }
                pluginRevision = plugin.revision()
            } catch {
                status = "Performance Scene · \(error.localizedDescription)"
                return false
            }
        } else {
            var scene = draft
            lxr_mac_scene_publish(&scene)
        }
        return true
    }
    func channelIsMuted(_ channel: Int) -> Bool { muteMask & (1 << channel) != 0 }
    func channelIsSoloed(_ channel: Int) -> Bool { soloMask & (1 << channel) != 0 }
    func channelIsSilent(_ channel: Int) -> Bool {
        lxr_mac_effective_mutes(muteMask, soloMask) & (1 << channel) != 0
    }

    func toggleMute(_ channel: Int) {
        if let plugin {
            let id = PluginSession.mute1 - Int32(channel)
            let muted = plugin.parameter(id) <= 0
            let bit: UInt32 = 1 << channel
            muteMask = muted ? muteMask | bit : muteMask & ~bit
            plugin.setParameter(id, muted ? 1 : 0)
        } else {
            muteMask ^= 1 << channel
            publishAudition()
        }
    }

    func toggleSolo(_ channel: Int) {
        let current = plugin.map { UInt32(clamping: $0.parameter(PluginSession.soloMask)) } ?? soloMask
        soloMask = current ^ (1 << channel)
        if let plugin {
            plugin.setParameter(PluginSession.soloMask, Int32(soloMask))
        } else {
            publishAudition()
        }
    }

    func fxIsMuted(_ bus: Int) -> Bool { fxMuteMask & (1 << bus) != 0 }
    func fxIsSoloed(_ bus: Int) -> Bool { fxSoloMask & (1 << bus) != 0 }
    func fxIsSilent(_ bus: Int) -> Bool {
        lxr_mac_effective_mutes(fxMuteMask, fxSoloMask) & (1 << bus) != 0
    }

    func toggleFxMute(_ bus: Int) {
        let current = plugin.map { UInt32(clamping: $0.parameter(PluginSession.fxMuteMask)) } ?? fxMuteMask
        fxMuteMask = current ^ (1 << bus)
        if let plugin { plugin.setParameter(PluginSession.fxMuteMask, Int32(fxMuteMask)) }
        else { publishAudition() }
    }

    func toggleFxSolo(_ bus: Int) {
        let current = plugin.map { UInt32(clamping: $0.parameter(PluginSession.fxSoloMask)) } ?? fxSoloMask
        fxSoloMask = current ^ (1 << bus)
        if let plugin { plugin.setParameter(PluginSession.fxSoloMask, Int32(fxSoloMask)) }
        else { publishAudition() }
    }

    private func publishAudition() {
        lxr_mac_mutes(lxr_mac_effective_mutes(muteMask, soloMask))
        lxr_mac_fx_audition(fxMuteMask, fxSoloMask, soloMask)
    }

    func updatePerformanceConfig(_ config: PerformanceConfig) {
        config.write(to: &editorGlobals, currentSize: Int(lxr_mac_globals_count()))
        UserDefaults.standard.set(editorGlobals, forKey: "FreakitEditorGlobals")
        if config.source != performanceConfig.source { resetMorph() }
        performanceConfig = config
    }
    private func sceneModules(_ kit: KitFile) -> [Int8] {
        let bytes = kit.parameters
        var modules = [Int8](repeating: -1, count: bytes.count)
        lxr_scene_map(bytes, &modules)
        return modules
    }
    private func sceneMacroCatalog(_ bytes: [UInt8]) -> [SceneMacroControl] {
        var catalog: [SceneMacroControl] = []
        func append(_ group: String, _ id: Int, _ label: String) {
            guard bytes.indices.contains(id) else { return }
            let parameter = SoundParameter(id: id, section: 6, label: label,
                                           maximum: Int(lxr_mac_max(Int32(id))), options: [])
            catalog.append(SceneMacroControl(group: group, parameter: parameter))
        }
        for channel in 0..<6 {
            let group = "\(channel + 1) · \(voiceName(channel))"
            for parameter in controls(for: channel) {
                if parameter.section == 8 {
                    append(group, parameter.id, "Mod " + parameter.label)
                } else {
                    catalog.append(SceneMacroControl(group: group, parameter: parameter))
                }
            }
            catalog.append(SceneMacroControl(group: group, parameter: duckDepthParameter(channel)))
            append(group, Int(lxr_mac_scene_amount_parameter(Int32(channel), LXR_SCENE_VELOCITY_AMOUNT)),
                   "Velocity amount")
            for bus in 0..<3 {
                append(group, Int(lxr_mac_send_parameter(Int32(bus), Int32(channel))), "Send \(["A", "B", "C"][bus])")
            }
        }
        for (index, lfo) in lfos.enumerated() {
            let group = "LFO \(index + 1)"
            for parameter in [lfo.frequency, lfo.phaseOffset] {
                catalog.append(SceneMacroControl(group: group, parameter: parameter))
            }
            append(group, Int(lxr_mac_scene_amount_parameter(Int32(index), LXR_SCENE_LFO_AMOUNT)), "Amount")
        }
        for (index, group) in ["FX A", "FX B", "FX C"].enumerated() {
            let bus = Int32(index)
            let typeID = Int(lxr_mac_fx_header(bus, LXR_FX_TYPE))
            guard bytes.indices.contains(typeID) else { continue }
            let type = Int32(bytes[typeID])
            catalog.append(SceneMacroControl(group: group, parameter: duckDepthParameter(6 + index)))
            append(group, Int(lxr_mac_fx_header(bus, LXR_FX_RETURN)), "Return level")
            append(group, Int(lxr_mac_fx_header(bus, LXR_FX_MIX)), "Dry/Wet")
            for index in 0..<5 {
                let control = Int32(index)
                guard let label = lxr_mac_fx_control_label(type, control) else { continue }
                append(group, Int(lxr_mac_fx_control_id(bus, type, control)), String(cString: label))
            }
        }
        let slots = masterFXSlots(in: bytes)
        if slots.count == 2 {
            let controls = [slots[0].amount, fixedMasterParameter(2), slots[1].amount, fixedMasterParameter(1)]
            for (column, control) in controls.enumerated() {
                if let control {
                    catalog.append(SceneMacroControl(group: "Master FX \(column + 1)", parameter: control))
                }
            }
        } else {
            for column in [2, 1] {
                catalog.append(SceneMacroControl(group: "Fixed Master FX", parameter: fixedMasterParameter(column)))
            }
        }
        catalog.append(SceneMacroControl(group: "Master", parameter: sampleRateReducer))
        if slots.count != 2 {
            for slot in slots {
                if let amount = slot.amount, amount.id != sampleRateReducer.id {
                    catalog.append(SceneMacroControl(group: "Master FX \(slot.id + 1)", parameter: amount))
                }
            }
        }
        var seen = Set<Int>()
        return catalog.filter { seen.insert($0.id).inserted }
    }

    func sceneParameterRows(_ index: Int) -> [SceneParameterRow] {
        let entries = (sceneDraft ?? sceneBank.scenes[index]).mappedEntries
        guard !entries.isEmpty else { return [] }
        let bytes = kit.parameters
        let modules = sceneModules(kit)
        let catalog = sceneMacroCatalog(bytes)
        let byID = Dictionary(uniqueKeysWithValues: entries.map { (Int($0.parameter), $0) })
        var shown = Set<Int>()
        let rows = catalog.compactMap { control -> SceneParameterRow? in
            let id = control.id
            guard let entry = byID[id], modules.indices.contains(id), modules[id] >= 0,
                  UInt8(modules[id]) == entry.module, entry.mode == 0, entry.reserved == 0 else { return nil }
            shown.insert(id)
            let parameter = control.parameter
            return SceneParameterRow(id: id, group: control.group, name: parameter.label,
                                     kitValue: parameter.sceneReadout(bytes[id]),
                                     targetValue: parameter.sceneReadout(entry.target),
                                     baseRaw: bytes[id], targetRaw: entry.target,
                                     delta: parameter.sceneDelta(from: bytes[id], to: entry.target),
                                     compatible: true, parameter: parameter)
        }
        let remaining = entries.filter { !shown.contains(Int($0.parameter)) }.map { entry in
            let id = Int(entry.parameter)
            let compatible = modules.indices.contains(id) && modules[id] >= 0 && UInt8(modules[id]) == entry.module
                && entry.mode == 0 && entry.reserved == 0
            return SceneParameterRow(id: id, group: compatible ? "Kit" : "Incompatible",
                                     name: "Parameter \(id)",
                                     kitValue: compatible ? String(bytes[id]) : "—",
                                     targetValue: String(entry.target), baseRaw: compatible ? bytes[id] : nil,
                                     targetRaw: entry.target, delta: compatible
                                         ? SoundParameter.signedSceneValue(Double(Int(entry.target) - Int(bytes[id]))) : "—",
                                     compatible: compatible, parameter: nil)
        }
        return rows + remaining
    }

    func availableSceneMacroControls() -> [SceneMacroControl] {
        guard let draft = sceneDraft else { return [] }
        let assigned = Set(draft.mappedEntries.map { Int($0.parameter) })
        return sceneMacroCatalog(kit.parameters).filter {
            canEditSceneParameter($0.id) && !assigned.contains($0.id)
        }
    }

    func addSceneTarget(_ parameter: SoundParameter) {
        let bytes = kit.parameters
        guard bytes.indices.contains(parameter.id) else { return }
        editSceneParameter(parameter.id, target: bytes[parameter.id])
    }

    func canEditSceneParameter(_ id: Int) -> Bool {
        sceneEditModules.indices.contains(id) && sceneEditModules[id] >= 0
    }
    private func draftTarget(_ id: Int) -> Double? {
        guard canEditSceneParameter(id) else { return nil }
        return sceneDraft?.target(id, module: UInt8(sceneEditModules[id]))
    }
    private func activeSceneEntry(_ id: Int) -> LxrSceneEntry? {
        guard !editingScene, morphAmount > 0, let entry = sceneBank.scenes[activeScene].entry(id),
              lxr_scene_module(kit.parameters, UInt32(id)) == Int32(entry.module) else { return nil }
        return entry
    }
    func canOverrideSceneParameter(_ id: Int) -> Bool { activeSceneEntry(id) != nil }
    func isManuallyOverridden(_ id: Int) -> Bool {
        manualOverrides[id] != nil && canOverrideSceneParameter(id)
    }
    private func overrideSceneParameter(_ entry: LxrSceneEntry, value: UInt8) {
        let id = Int(entry.parameter)
        guard controlValue(id) != Double(value) else { return }
        let accepted: Bool
        if let plugin {
            accepted = plugin.overrideSceneParameter(id, module: entry.module, value: value, generation: overrideGeneration)
        } else {
            accepted = lxr_mac_scene_override(UInt32(id), UInt32(entry.module), UInt32(value), overrideGeneration) != 0
        }
        if accepted { manualOverrides[id] = Double(value) }
        syncMorphRuntime()
    }
    private func morphPosition(_ entry: LxrSceneEntry, bytes: [UInt8], amount: UInt32) -> Double {
        let id = Int(entry.parameter)
        if !editingScene, let manual = manualOverrides[id] { return manual }
#if FREAKIT_EURO_STANDARD
        let techno = rack_techno_display_index(bytes, UInt32(id))
#else
        let techno = rack_techno_parameter_index(bytes, UInt32(id))
#endif
        let maximum = techno >= 0
            ? techno_kick_control(UInt32(techno)).map { Int($0.pointee.maximum) } ?? 127
            : Int(lxr_mac_max(Int32(id)))
        let base = values[id].map { UInt8(clamping: Int($0.rounded())) } ?? bytes[id]
        return Double(lxr_scene_interpolate(base, min(entry.target, UInt8(clamping: maximum)), amount))
    }
    func controlValue(_ id: Int) -> Double {
        if let stockKit, StockKit.editorControls[id] != nil { return Double(stockKit.value(id)) }
        if let entry = activeSceneEntry(id) {
            return morphPosition(entry, bytes: kit.parameters, amount: UInt32((morphAmount * 10).rounded()))
        }
        return draftTarget(id) ?? values[id] ?? 0
    }
    var sceneMorphPositions: [Int: Double] {
        guard morphAmount > 0 || editingScene else { return [:] }
        let scene = sceneDraft ?? sceneBank.scenes[activeScene]
        guard scene.count > 0 else { return [:] }
        let bytes = kit.parameters
        let modules = sceneModules(kit)
        let amount = UInt32((morphAmount * 10).rounded())
        var positions: [Int: Double] = [:]
        for var entry in scene.mappedEntries where lxr_scene_entry_valid(&entry, modules) != 0 {
            positions[Int(entry.parameter)] = morphPosition(entry, bytes: bytes, amount: amount)
        }
        return positions
    }
    func isSceneTarget(_ id: Int) -> Bool { draftTarget(id) != nil }
    func removeSceneTarget(_ id: Int) {
        guard var draft = sceneDraft else { return }
        draft.remove(id)
        if previewSceneDraft(draft) { sceneDraft = draft }
    }
    private func editSceneParameter(_ id: Int, target: UInt8) {
        guard canEditSceneParameter(id), var draft = sceneDraft else { return }
        if lxr_scene_set(&draft, UInt32(id), UInt32(sceneEditModules[id]), UInt32(target)) == 0 {
            status = "The Performance Scene has reached its parameter limit."
            return
        }
        if previewSceneDraft(draft) { sceneDraft = draft }
    }
    func startSceneEdit(stayInPerform: Bool = false) {
        guard kitMorphAmount == 0 else { status = "Set Kit Morph to zero before editing a scene."; return }
        guard !editingScene else { return }
        syncPlugin()
        syncMorphRuntime()
        let draft = sceneBank.scenes[activeScene]
        guard previewSceneDraft(draft) else { return }
        sceneEditModules = sceneModules(kit)
        morphBeforeSceneEdit = morphAmount
        sceneDraft = draft
        morphAmount = 100
        if plugin == nil {
            lxr_mac_scene_preview(1)
            clearManualOverrides()
            lxr_mac_scene_amount(UInt32(LXR_SCENE_FULL))
        }
        syncMorphRuntime()
        panel = stayInPerform ? 4 : 0
    }
    private func clearSceneEdit() {
        sceneDraft = nil
        sceneEditModules = []
    }
    private func leaveSceneEdit() {
        clearSceneEdit()
        morphAmount = morphBeforeSceneEdit
        if plugin != nil {
            syncPlugin()
        } else {
            var scene = sceneBank.scenes[activeScene]
            lxr_mac_scene_publish(&scene)
            lxr_mac_scene_amount(UInt32((morphAmount * 10).rounded()))
            lxr_mac_scene_preview(0)
        }
        panel = 4
    }
    func cancelSceneEdit() {
        guard editingScene else { return }
        if let plugin, !plugin.write(PluginSession.endSceneEdit, Data()) {
            status = "Could not cancel the Performance Scene preview."
            return
        }
        leaveSceneEdit()
    }
    private func finishSceneEdit() -> Bool {
        guard editingScene else { return true }
        cancelSceneEdit()
        return !editingScene
    }
    private func confirm(_ title: String, detail: String = "", button: String = "Continue") -> Bool {
        let alert = NSAlert()
        alert.messageText = title; alert.informativeText = detail
        alert.addButton(withTitle: button); alert.addButton(withTitle: "Cancel")
        return alert.runModal() == .alertFirstButtonReturn
    }
    private func sceneWriteReady() -> Bool {
        guard morphAmount == 0, !editingScene else {
            status = "Set Morph to 0% and exit SCENE EDIT before editing the scene bank."
            return false
        }
        return true
    }
    private func updateScenes(_ bank: SceneBank, finishingEdit: Bool = false) throws {
        let data = try bank.encode()
        let changed = try sceneBank.encode() != data
        if let plugin {
            let kind = finishingEdit ? PluginSession.endSceneEdit : PluginSession.scenes
            guard plugin.write(kind, data) else {
                throw VirtualSD.Failure.message("Could not update the VST3 scene bank.")
            }
            pluginRevision = plugin.revision()
        }
        sceneBank = bank
        sceneNotice = ""
        if changed { dirty = true }
    }
    func doneScene() {
        guard let sceneDraft else { return }
        var bank = sceneBank
        bank.scenes[activeScene] = sceneDraft
        do {
            try updateScenes(bank, finishingEdit: true)
            leaveSceneEdit()
            status = "Done · Save Kit to keep scene changes"
        } catch { status = error.localizedDescription }
    }
    func clearDraft() {
        guard editingScene, previewSceneDraft(LxrScene()) else { return }
        sceneDraft = LxrScene()
    }
    private func confirmSceneReplacement(_ index: Int, skipped: Int = 0) -> Bool {
        if sceneBank.scenes[index].isEmpty && skipped == 0 { return true }
        return confirm("Save scene \(index + 1) · \(sceneTitle(index))?",
                       detail: skipped > 0 ? "Incompatible parameters will be skipped (\(skipped))." : "This will replace the scene’s existing targets.",
                       button: "Save")
    }
    func renameScene() {
        guard sceneWriteReady() else { return }
        let alert = NSAlert()
        alert.messageText = "Rename Scene · \(activeScene + 1)"
        alert.informativeText = "The hardware display uses up to 15 ASCII characters."
        let field = NSTextField(string: sceneBank.scenes[activeScene].title)
        field.frame = NSRect(x: 0, y: 0, width: 250, height: 24)
        alert.accessoryView = field; alert.window.initialFirstResponder = field
        alert.addButton(withTitle: "Rename"); alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        var bank = sceneBank
        bank.scenes[activeScene].rename(field.stringValue.trimmingCharacters(in: .whitespacesAndNewlines))
        commitSceneBank(bank, status: "Rename Scene · \(bank.scenes[activeScene].title)")
    }
    func clearScene() {
        guard sceneWriteReady(), confirm("Clear Performance Scene \(sceneTitle(activeScene))?", button: "Clear") else { return }
        var bank = sceneBank
        bank.scenes[activeScene] = LxrScene()
        commitSceneBank(bank, status: "Clear Scene · \(activeScene + 1)")
    }
    func copyScene() {
        sceneClipboard = sceneBank.scenes[activeScene]
        status = "Copy Scene · \(sceneTitle(activeScene))"
    }
    func clearSceneBank() {
        guard sceneWriteReady(),
              confirm("Clear all seven Performance Scenes in this kit?", button: "Clear") else { return }
        commitSceneBank(SceneBank(), status: "Cleared all seven scenes · Save Kit to keep changes")
    }
    func copySceneBank() {
        bankClipboard = sceneBank
        status = "Copy All Scenes · 7 scenes"
    }
    func pasteScene() {
        guard sceneWriteReady(), let sceneClipboard else { return }
        replaceScene(sceneClipboard)
    }
    func pasteSceneBank() {
        guard sceneWriteReady(), let bankClipboard else { return }
        replaceSceneBank(bankClipboard)
    }
    private func replaceScene(_ scene: LxrScene) {
        var bank = sceneBank
        bank.scenes[activeScene] = scene
        let skipped = bank.filter(kit: kit, indices: [activeScene])
        guard confirmSceneReplacement(activeScene, skipped: skipped) else { return }
        commitSceneBank(bank, status: "Performance Scene copied · Skipped \(skipped)")
    }
    private func replaceSceneBank(_ incoming: SceneBank, note: String = "") {
        var bank = incoming
        let skipped = bank.filter(kit: kit)
        guard confirm("Replace all seven Performance Scenes in this kit?",
                      detail: [note, "Incompatible parameters will be skipped (\(skipped))."].filter { !$0.isEmpty }.joined(separator: "\n"),
                      button: "Replace") else { return }
        commitSceneBank(bank, status: "Scene bank copied · Skipped \(skipped)")
    }
    private func commitSceneBank(_ bank: SceneBank, status message: String) {
        do { try updateScenes(bank); publishScene(); status = message }
        catch { status = "Performance Scenes · \(error.localizedDescription)" }
    }
    func loadSceneExamples() {
        guard sceneWriteReady() else { return }
        guard !dirty else { status = "Save or reload the base kit before creating the examples."; return }
        let (bank, note) = makeExampleSceneBank()
        replaceSceneBank(bank, note: note)
    }
    func makeExampleSceneBank() -> (SceneBank, String) {
        let bytes = referenceKit.parameters
        let modules = sceneModules(referenceKit)
        var bank = SceneBank()
        let titles = ["DJ Low Pass", "DJ High Pass", "Filter + Hall", "Dub Space", "Digital Crush", "Techno Brkdown", "Pitch Down"]
        for (index, title) in titles.enumerated() { bank.scenes[index].rename(title) }
        func set(_ scene: Int, _ id: Int, _ target: Int) {
            guard modules.indices.contains(id), modules[id] >= 0 else { return }
            let value = UInt8(clamping: min(target, Int(lxr_mac_max(Int32(id)))))
            if value != bytes[id] { _ = lxr_scene_set(&bank.scenes[scene], UInt32(id), UInt32(modules[id]), UInt32(value)) }
        }
        func option(_ id: Int) -> String {
            guard bytes.indices.contains(id) else { return "" }
            return lxr_mac_option(Int32(id), Int32(bytes[id])).map { String(cString: $0) } ?? ""
        }
        let buses = (0..<3).map { (index: $0, type: Int(lxr_mac_fx_header(Int32($0), LXR_FX_TYPE))) }
        let hall = buses.first { option($0.type) == "Reverb" }
        let delay = buses.first { option($0.type) == "Delay" }
        let distortion = buses.first { option($0.type) == "Distortion" }
        for channel in 0..<6 {
            let controls = controls(for: channel)
            func id(_ label: String) -> Int { controls.first { $0.label == label }?.id ?? -1 }
            let filter = option(id("Filter type"))
            if filter == "LP" || filter == "LP2" { set(0, id("Cutoff"), 42) }
            if filter == "HP" { set(1, id("Cutoff"), 82) }
            set(1, id("LowCut"), 78)
            if filter != "off" { set(2, id("Cutoff"), filter == "HP" ? 70 : 53) }
            if let hall { set(2, Int(lxr_mac_send_parameter(Int32(hall.index), Int32(channel))), 55) }
            if let delay { set(3, Int(lxr_mac_send_parameter(Int32(delay.index), Int32(channel))), channel == 0 ? 14 : 54) }
            if let distortion { set(4, Int(lxr_mac_send_parameter(Int32(distortion.index), Int32(channel))), 35) }
            set(4, id("Sample rate"), 24)
            set(4, id("Drive"), 65)
            set(5, id("Volume"), channel == 0 ? 14 : 50)
            set(5, id("Decay"), 30)
            if bytes.indices.contains(id("Pitch")) { set(6, id("Pitch"), max(0, Int(bytes[id("Pitch")]) - 12)) }
        }
        if let hall {
            let bus = Int32(hall.index)
            set(2, Int(lxr_mac_fx_header(bus, LXR_FX_RETURN)), 75)
            set(2, Int(lxr_mac_fx_control_id(bus, Int32(bytes[hall.type]), 1)), 104)
        }
        if let delay {
            let bus = Int32(delay.index)
            set(3, Int(lxr_mac_fx_header(bus, LXR_FX_RETURN)), 78)
            set(3, Int(lxr_mac_fx_control_id(bus, Int32(bytes[delay.type]), 4)), 77)
        }
        let empty = titles.indices.filter { bank.scenes[$0].count == 0 }.map { titles[$0] }
        var note = "The example scenes use the engines and filters of the base kit."
        if hall == nil { note += " Filter + Hall requires Reverb on one FX send." }
        if !empty.isEmpty { note += " No compatible targets for \(empty.joined(separator: ", "))." }
        return (bank, note)
    }
}

extension DrumAudio {
    func syncPlugin() {
        guard let plugin else { return }
        let revision = plugin.revision()
        if revision != pluginRevision {
            let native = try? StockKit(plugin.read(PluginSession.stockEdit))
            guard let loaded = try? KitFile(data: native?.data ?? plugin.read(PluginSession.kit),
                                            parameterCount: Int(lxr_mac_kit_count()), stock: native != nil) else { return }
            let generation = plugin.parameter(PluginSession.kitGeneration)
            if generation != stockHostGeneration {
                currentFile = nil
                kitFolder = preferredLocalFolder()
                stockHostGeneration = generation
            }
            stockKit = native
            if native != nil { stockSlot = Int(plugin.read(PluginSession.stockSlot).first ?? 0) }
            kit = native == nil ? normalizedKit(loaded) : loaded
            if native != nil && panel == 4 { panel = 0 }
            kitMorphDocument = plugin.read(PluginSession.kitMorph)
            var reference = Array(plugin.read(PluginSession.randomizerReference))
            if reference.count == Int(lxr_mac_kit_count()) {
                for channel in UInt32(0)..<6 { _ = rack_upgrade_techno_core(&reference, channel) }
                pluginRandomizerReference = reference
            }
            if pluginRevision == nil { referenceKit = randomizerBaseline() }
            kitName = kit.name
            let bytes = kit.parameters
            engines = (0..<6).map { Int(lxr_mac_rack_engine(bytes, UInt32($0))) }
            fxReturns = kit.fxReturns
            refreshMidiSettings(currentMidiConfiguration())
            refreshValues()
            if editingScene, plugin.parameter(PluginSession.sceneEditIndex) < 0 { clearSceneEdit() }
            if !editingScene, let bank = try? SceneBank(data: plugin.read(PluginSession.scenes)) {
                sceneBank = bank
            }
            sceneNotice = plugin.missingModule() ? "An engine or its version is missing. Its data is still saved in the project." : ""
            if !sceneNotice.isEmpty { status = sceneNotice }
            pluginRevision = revision
        }

        syncMorphRuntime()
        let mutes = (0..<6).reduce(UInt32(0)) { mask, channel in
            mask | (plugin.parameter(PluginSession.mute1 - Int32(channel)) > 0 ? 1 << channel : 0)
        }
        if muteMask != mutes { muteMask = mutes }
        let solos = UInt32(clamping: plugin.parameter(PluginSession.soloMask))
        if soloMask != solos { soloMask = solos }
        let fxMutes = UInt32(clamping: plugin.parameter(PluginSession.fxMuteMask))
        let fxSolos = UInt32(clamping: plugin.parameter(PluginSession.fxSoloMask))
        if fxMuteMask != fxMutes { fxMuteMask = fxMutes }
        if fxSoloMask != fxSolos { fxSoloMask = fxSolos }

        // Poll only visible controls. Automation keeps its own values in the
        // host state and does not rewrite the base kit while a clip plays.
        let visible = controls(for: selected) + master + lfos.flatMap { [$0.frequency, $0.waveform, $0.phaseOffset, $0.retrigger] }
        let matrixIDs = (0..<3).map { Int(lxr_mac_matrix_parameter(Int32(3 * selected + $0))) }
        let outputIDs = (0..<6).map { Int(lxr_mac_output_parameter(Int32($0))) }
        let directMask = Int(lxr_mac_direct_a_parameter())
        let ids = Set(visible.map(\.id) + matrixIDs + outputIDs).union(sceneMacroCatalog(kit.parameters).map { $0.parameter.id })
        var updated = values
        for id in ids {
            let value = plugin.parameter(Int32(id))
            if value >= 0 { updated[id] = Double(value) }
        }
        let runtimeMask = plugin.parameter(Int32(directMask))
        if runtimeMask >= 0 {
            updated[directMask] = Double(Int(kit.parameters[directMask]) | Int(runtimeMask))
        }
        if updated != values { values = updated }
    }

    private func loadPluginPreset(_ loaded: KitFile, bank: SceneBank) throws {
        guard let plugin, try plugin.replacePreset(kit: normalizedKit(loaded).data, scenes: bank.encode()) else {
            throw VirtualSD.Failure.message("Could not load the kit preset into the VST3 instance.")
        }
        pluginRevision = nil
        dirty = false
        syncPlugin()
    }

    func automationName(_ parameter: SoundParameter) -> String? {
        plugin?.automation(Int32(parameter.id), false)
    }

    func assignAutomation(_ parameter: SoundParameter) {
        if let title = plugin?.automation(Int32(parameter.id), true) {
            status = "\(parameter.label) · \(title)"
        } else {
            status = "No compatible slot is available for \(parameter.label)."
        }
    }

    private func currentMidiConfiguration() -> LxrMidiConfig {
        if let plugin {
            let data = plugin.read(PluginSession.midi)
            var config = lxr_midi_defaults()
            let found = data.withUnsafeBytes {
                lxr_midi_kit_decode($0.bindMemory(to: UInt8.self).baseAddress, $0.count, &config)
            }
            if found != 0 { return config }
        }
        return kit.midiConfiguration ?? lxr_midi_defaults()
    }

    private func selectMidiInput(_ input: MidiInputSource?) throws {
        if input != nil { try startAudio() }
        try midiInput.connect(input?.endpoint ?? 0)
        if let input { UserDefaults.standard.set(input.id, forKey: Self.midiInputPreference) }
        else { UserDefaults.standard.removeObject(forKey: Self.midiInputPreference) }
    }

    private func refreshMidiSettings(_ config: LxrMidiConfig) {
        let settings = MidiSettings(config)
        guard settings != midiSettings else { return }
        midiSettings = settings
        midiPreset = settings == MidiSettings() ? .classic : .custom
    }

    var chromaticVoices: [Int] {
        engines.indices.filter { lxr_midi_chromatic_supported(UInt32(engines[$0])) != 0 }
    }

    var midiInputID: Int32? {
        (UserDefaults.standard.object(forKey: Self.midiInputPreference) as? NSNumber)?.int32Value
    }

    func chooseMidiInput(_ id: Int32?, from sources: [MidiInputSource]) throws {
        let device = sources.first { $0.id == id }
        if id != nil && device == nil { throw CocoaError(.fileNoSuchFile) }
        try selectMidiInput(device)
    }

    func showNoteMapping() {
        guard storageReady, !editingScene else { return }
        if !midiConfigPresented { refreshMidiSettings(currentMidiConfiguration()) }
        midiConfigPresented.toggle()
    }

    func applyMidiSettings(_ settings: MidiSettings, preset: MidiPreset = .custom) {
        guard settings.valid, !editingScene else { return }
        if settings == midiSettings {
            midiPreset = preset
            return
        }
        let previousKit = kit
        let previousDirty = dirty
        kit.setMidiConfiguration(settings.wire)
        dirty = true
        if plugin != nil {
            guard persist(nativeWorking: true) else {
                kit = previousKit
                dirty = previousDirty
                status = "MIDI configuration could not be saved to the instance."
                return
            }
        } else {
            var raw = settings.wire
            lxr_mac_publish_midi(&raw)
            persist(nativeWorking: true)
        }
        midiSettings = settings
        midiPreset = preset
    }

    func setMidiVoice(_ index: Int, _ change: (inout MidiVoiceSettings) -> Void) {
        var next = midiSettings
        guard next.voices.indices.contains(index) else { return }
        change(&next.voices[index])
        applyMidiSettings(next)
    }

    func armMidiLearn(_ armed: Bool) {
        if let plugin { plugin.armMidiLearn(armed) }
        else { lxr_mac_arm_midi_learn(armed ? 1 : 0) }
    }

    func midiMonitor() -> [UInt32] {
        var snapshot = [UInt32](repeating: 0, count: Int(LXR_MIDI_MONITOR_WORDS))
        snapshot.withUnsafeMutableBufferPointer {
            if let plugin { plugin.midiMonitor($0.baseAddress!) }
            else { lxr_mac_midi_monitor($0.baseAddress!) }
        }
        return snapshot
    }
}

@MainActor private final class ComponentMenuTarget: NSObject, NSMenuDelegate {
    typealias Choice = (entry: ComponentLibrary.Entry, type: Int32?)
    var items: [Choice] = []
    var chosen: Choice?
    var bus: UInt8 = 0
    var preview: ((Data) -> Void)?
    private var timer: Timer?
    func stopPreview() {
        timer?.invalidate()
        preview?(Data())
    }
    func menu(_ menu: NSMenu, willHighlight item: NSMenuItem?) {
        timer?.invalidate()
        guard let item, items.indices.contains(item.tag) else {
            stopPreview()
            return
        }
        var packet = Data([bus])
        if let type = items[item.tag].type { packet.append(UInt8(type)) }
        schedule(packet, entry: items[item.tag].entry, mode: .eventTracking)
    }
    func schedule(_ packet: Data, entry: ComponentLibrary.Entry, mode: RunLoop.Mode) {
        timer?.invalidate()
        let delay = Timer(timeInterval: 0.18, target: self, selector: #selector(audition(_:)), userInfo: (packet, entry), repeats: false)
        timer = delay
        RunLoop.main.add(delay, forMode: mode)
    }
    @objc private func audition(_ sender: Timer) {
        guard let (header, entry) = sender.userInfo as? (Data, ComponentLibrary.Entry),
              let data = try? entry.checkedBytes() else { stopPreview(); return }
        preview?(header + data)
    }
    @objc func pick(_ sender: NSMenuItem) { chosen = items[sender.tag] }
}

@MainActor
final class SampleBrowser: NSObject, NSOpenSavePanelDelegate {
    private let panel = NSOpenPanel()
    private let info = NSTextField(labelWithString: "Select a WAV to preview")
    private let autoplay = NSButton(title: "Autoplay: Off", target: nil, action: nil)
    private var autoEnabled = false
    private var player: AVAudioPlayer?

    func choose(_ folder: URL) -> URL? {
        panel.title = "Load sample"
        panel.prompt = "Load"
        panel.message = "WAV · 44.1 or 48 kHz · 16/24-bit PCM or 32-bit float. Load links the original. Card samples are copied."
        panel.allowedContentTypes = [.wav]
        panel.directoryURL = (UserDefaults.standard.url(forKey: "lastSampleFolder") ?? folder)
        panel.delegate = self
        let play = NSButton(title: "▶ Play", target: self, action: #selector(preview))
        let stopButton = NSButton(title: "Stop", target: self, action: #selector(stop))
        autoplay.target = self
        autoplay.action = #selector(toggle)
        autoEnabled = UserDefaults.standard.bool(forKey: "sampleAutoplay")
        updateAutoTitle()
        info.lineBreakMode = .byTruncatingMiddle
        // A save panel can detach the checkbox from its accessory stack when it shrinks.
        // Keep all three transport controls visible and only truncate the filename.
        let bar = NSView(frame: NSRect(x: 0, y: 0, width: 520, height: 36))
        play.frame = NSRect(x: 4, y: 3, width: 78, height: 30)
        stopButton.frame = NSRect(x: 82, y: 3, width: 66, height: 30)
        autoplay.frame = NSRect(x: 148, y: 3, width: 132, height: 30)
        info.frame = NSRect(x: 290, y: 9, width: 220, height: 18)
        info.autoresizingMask = .width
        for control in [play, stopButton, autoplay, info] as [NSView] { bar.addSubview(control) }
        panel.accessoryView = bar
        panel.isAccessoryViewDisclosed = true
        defer { stopPlayback(); panel.delegate = nil }
        guard panel.runModal() == .OK, let url = panel.url else { return nil }
        UserDefaults.standard.set(url.deletingLastPathComponent(), forKey: "lastSampleFolder")
        return url
    }
    private func stopPlayback() { player?.stop(); player = nil }
    @objc private func stop() { stopPlayback(); info.stringValue = "Stopped" }
    private func updateAutoTitle() {
        autoplay.title = autoEnabled ? "Autoplay: On" : "Autoplay: Off"
        autoplay.contentTintColor = autoEnabled ? .systemRed : nil
    }
    @objc private func toggle() {
        autoEnabled.toggle()
        updateAutoTitle()
        UserDefaults.standard.set(autoEnabled, forKey: "sampleAutoplay")
        if autoEnabled { preview() } else { stop() }
    }
    func panelSelectionDidChange(_ sender: Any?) {
        stopPlayback()
        info.stringValue = "Select a WAV to preview"
        if autoEnabled { preview() }
    }
    @objc private func preview() {
        stopPlayback()
        guard let url = panel.urls.first, url.pathExtension.lowercased() == "wav" else { return }
        do {
            let next = try AVAudioPlayer(contentsOf: url)
            next.volume = 0.65
            guard next.play() else { throw StockKit.Failure("No audio output") }
            player = next
            info.stringValue = String(format: "%.2f s · %.1f kHz", next.duration, next.format.sampleRate / 1000)
        } catch { info.stringValue = "Cannot preview this WAV" }
    }

    nonisolated static func importWAV(_ url: URL, into folder: URL, apply: (String) throws -> Void) throws {
        let plan = SampleTransfer(folder.deletingLastPathComponent(), privateLibrary: true)
        let key = try plan.add(url, preferred: url.lastPathComponent)
        try plan.install { try apply(key) }
    }
}
