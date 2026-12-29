import Foundation

// Keep all 8.3 parsing, shortening and Finder label rules in the module header.
enum SDName {
    static func slot(_ file: String, _ kind: LxrSdKind) -> Int? {
        let n = lxr_sd_slot(file, kind)
        return n < 0 ? nil : Int(n)
    }

    static func file(_ kind: LxrSdKind, _ slot: Int, _ name: String) throws -> String {
        var buffer = [CChar](repeating: 0, count: 13)
        guard let n = UInt32(exactly: slot), lxr_sd_filename(&buffer, kind, n, name) != 0
            else { throw SoundBank.Issue.invalid }
        return String(cString: buffer)
    }

    static func keep(_ file: String, _ kind: LxrSdKind, _ slot: Int, stored: String, incoming: String) -> Bool {
        guard let number = UInt32(exactly: slot) else { return false }
        return lxr_sd_keep_filename(kind, number, file, stored, incoming) != 0
    }
}


enum DuckControl {
    case source, tempo, shape, offset, masterDepth, excludedVoice, masterCrush, masterDrive

    func read(_ kit: [UInt8]) -> Int {
        switch self {
        case .source: return Int(duck_kit_source(kit))
        case .tempo: return Int(duck_kit_mode(kit))
        case .shape: return Int(duck_kit_shape(kit))
        case .offset: return Int(duck_kit_offset(kit))
        case .masterDepth: return Int(duck_kit_master_depth(kit))
        case .excludedVoice: return Int(duck_kit_exclude(kit))
        case .masterDrive: return Int(MasterFxKit_drive(kit))
        case .masterCrush: return Int(MasterFxKit_crush(kit))
        }
    }
}

/// Exact .snd representation: eight name bytes, then firmware parameter bytes.
/// Original length, unknown values and trailing bytes survive an untouched save.
struct KitFile {
    private(set) var data: Data
    private(set) var embeddedScenes: Data?
    let parameterCount: Int
    enum Failure: LocalizedError {
        case shortHeader, largeFile, slot
        var errorDescription: String? {
            switch self {
            case .shortHeader: return "The kit is missing its eight-byte name. Select the original .snd file."
            case .largeFile: return "The file is too large for a .snd kit."
            case .slot: return "The kit slot must be between 0 and 127."
            }
        }
    }
    // Classify the wire representation before unpacking FK01 or normalizing the preview.
    static func nativeStock(_ data: Data) -> StockKit? {
        guard let native = try? StockKit(data) else { return nil }
        if data.starts(with: "FK01".utf8),
           data.withUnsafeBytes({ lxr_kit_validate($0.bindMemory(to: UInt8.self).baseAddress, $0.count) }) > 0 { return nil }
        return native
    }
    // Index sample references without opening a kit for playback or making it editable.
    static func sampleReferences(in data: Data) throws -> Set<String> {
        let kit = try KitFile(unpacking: data, parameterCount: Int(lxr_mac_kit_count()), stock: false)
        return Set(SampleLibrary.voices(kit).values)
    }
    private init(unpacking data: Data, parameterCount: Int, stock: Bool) throws {
        guard data.count >= 8 else { throw Failure.shortHeader }
        guard data.count <= 1_048_576 else { throw Failure.largeFile }
        self.parameterCount = parameterCount
        if !stock, data.starts(with: "FK01".utf8), Self.nativeStock(data) == nil {
            let count = data.withUnsafeBytes { lxr_kit_validate($0.bindMemory(to: UInt8.self).baseAddress, $0.count) }
            guard count > 0 else { throw VirtualSD.Failure.message("Damaged kit or scene bank.") }
            self.data = data.subdata(in: 8..<(8+count))
            embeddedScenes = data.subdata(in: (8+count)..<(data.count-4))
        } else {
            self.data = data
        }
    }
    init(data: Data, parameterCount: Int, stock: Bool = false) throws {
        try self.init(unpacking: data, parameterCount: parameterCount, stock: stock)
        if rack_safe_profile() != 0 && (rack_returns_allowed(fxReturns) == 0 ||
            rack_kit_allowed(rawParameters, UInt32(parameterCount)) == 0) {
            throw VirtualSD.Failure.message("This kit requires the full profile. Original file preserved.")
        }
        guard rack_kit_allowed(rawParameters, UInt32(parameterCount)) != 0 else {
            throw VirtualSD.Failure.message("Kit limit exceeded. Use up to two of each engine, one send Delay and one send Reverb.")
        }
    }

    // Match SceneStorage.c: factory kits end before the CV matrix, or at INIT_KIT_SIZE.
    private var isShortStockKit: Bool { data.count == 8 + 247 || data.count == 272 }

    var isSupportedSlot: Bool {
        if embeddedScenes != nil { return true } // FK01 validated on import
        if Self.nativeStock(data) != nil { return true }
        guard !data.starts(with: "FK0".utf8) else { return false }
        if isShortStockKit { return true }
        let limit = parameterCount + 8
        if data.count <= limit { return data.count >= 8 + Int(lxr_mac_stock_count()) }
        // Older desktop saves may have a return mixer, zero padding and a MIDI footer.
        let end = data.count - (midiConfiguration == nil ? 0 : Int(LXR_MIDI_FOOTER_SIZE))
        if end == limit { return true }
        guard let range = returnDataRange, range.upperBound > limit,
              range.upperBound <= end, end <= 2048 else { return false }
        if range.upperBound == end { return true }
        return end < data.count && data[range.upperBound..<end].allSatisfy { $0 == 0 }
    }

    // Short factory kits store compressor Ratio in the byte now shared with Stereo.
    private var legacyStereo: Int? {
        guard isShortStockKit else { return nil }
        let id = Int(FxKit_stockStereo(rawParameters, UInt32(data.count - 8)))
        return id >= 0 ? id : nil
    }
    private mutating func expandLegacyDelay() {
        guard let id = legacyStereo else { return }
        data[8 + id] = 0
        data.append(Data(count: 8 + Int(lxr_mac_stock_count()) - data.count))
    }
    func stockCopy(bank: SceneBank) throws -> StockKit {
        let bytes = parameters
        var blockers: [String] = []
        if bank.scenes.contains(where: { !$0.isEmpty }) { blockers.append("Performance Scenes") }
        for voice in 0..<6 {
            let engine = Int(rack_engine(bytes, UInt32(voice)))
            if engine != voice, let instrument = rack_instrument(UInt32(engine)) {
                blockers.append("voice \(voice + 1) uses \(String(cString: instrument.pointee.name))")
            }
        }
        guard isSupportedSlot, isShortStockKit || data.count >= StockKit.fullSize else {
            throw StockKit.Failure("Unrecognized Eurorack kit layout. Source file preserved.")
        }
        let tail = data.dropFirst(StockKit.fullSize)
        if tail.contains(where: { $0 != 0 }) {
            for (tag, feature) in [("LXR1","instrument rack"), ("FX01","extended sends"), ("FXC1","Send C"),
                                   ("FXD1","direct FX routing"), ("MOD1","extended modulation"), ("FXR1","FX returns")] {
                if tail.range(of: Data(tag.utf8)) != nil { blockers.append(feature) }
            }
            if midiConfiguration != nil { blockers.append("editor MIDI map") }
            if blockers.isEmpty { blockers.append("unrecognized extension data") }
        }
        if embeddedScenes != nil || data.count > StockKit.fullSize {
            for control in StockKit.controls where (191...196).contains(control.id) ||
                (215...220).contains(control.id) || [StockKit.fxTypeAddress, 235].contains(control.id) {
                if case .menu(let options) = control.kind, !options.indices.contains(Int(data[8 + control.id])) {
                    blockers.append("\(control.label) = \(data[8 + control.id])")
                }
            }
            if bytes[StockKit.fxTypeAddress] == 4, bytes[StockKit.fxRatioAddress] != 0 {
                blockers.append("FREAKIT stereo delay")
            }
        }
        guard blockers.isEmpty else { throw StockKit.Failure("Stock export cannot represent: " + blockers.joined(separator: ", ") + ".") }
        return try StockKit(Data(data.prefix(StockKit.fullSize)))
    }

    // A legacy raw LXR1 kit needs a document before it can use .FKT.
    static func projectData(_ bytes: Data) throws -> Data {
        if nativeStock(bytes) != nil { return bytes }
        let kit = try KitFile(data: bytes, parameterCount: Int(lxr_mac_kit_count()))
        guard kit.isSupportedSlot else { throw Failure.slot }
        if kit.embeddedScenes != nil { return bytes }
        return try kit.document(scenes: SceneBank().encode())
    }

    func document(scenes: Data, hardware: Bool = false) throws -> Data {
        guard rack_kit_allowed(parameters, UInt32(parameterCount)) != 0 else {
            throw VirtualSD.Failure.message("Cannot save a kit exceeding the engine or send limits.")
        }
        var base = hardware ? hardwareData : data
        if isShortStockKit {
            if let id = legacyStereo { base[8 + id] = 0 }
            base.append(Data(count: 8 + Int(lxr_mac_stock_count()) - base.count))
        }
        var file = Data(count: 8)
        file.append(base)
        file.append(scenes)
        file.append(Data(count: 4))
        let count = file.withUnsafeMutableBytes { lxr_kit_finish($0.bindMemory(to: UInt8.self).baseAddress, base.count, scenes.count) }
        guard count == file.count else { throw VirtualSD.Failure.message("Invalid kit or scene data.") }
        return file
    }
    init(defaults: [UInt8], name: String? = nil) {
        parameterCount = defaults.count
        var bytes = defaults
        let defaultName = String(cString: FxKit_initEmpty(&bytes))
        data = Data((name ?? Self.displayName(defaultName)).utf8.prefix(8))
        data.append(contentsOf: repeatElement(0, count: 8-data.count))
        data.append(contentsOf: bytes)
    }
    static func displayName(_ name: String) -> String {
        name == "AVdefaul" ? "Init Kit" : name
    }
    var name: String {
        Self.displayName(String(bytes: data.prefix(8).prefix(while: { $0 != 0 }), encoding: .ascii) ?? "Imported")
    }
    private var rawParameters: [UInt8] {
        var bytes = (0..<parameterCount).map { i in i+8 < data.count ? data[i+8] : 0 }
        lxr_mac_validate_kit(&bytes, UInt32(min(parameterCount, data.count - 8)))
        return bytes
    }
    var hasDualFX: Bool {
        let bytes = rawParameters
        return lxr_mac_has_dual_fx(bytes) != 0
    }
    var hasCutoffOffset: Bool { lxr_mac_has_cutoff_offset(rawParameters) != 0 }
    var hasPerformanceFx: Bool { lxr_mac_has_performance_fx(rawParameters) != 0 }
    var parameters: [UInt8] {
        var bytes = rawParameters
        lxr_mac_fill_fx_defaults(&bytes)
        return bytes
    }
    var midiConfiguration: LxrMidiConfig? {
        var config = lxr_midi_defaults()
        let found = data.withUnsafeBytes {
            lxr_midi_kit_decode($0.bindMemory(to: UInt8.self).baseAddress, $0.count, &config)
        }
        return found == 0 ? nil : config
    }

    mutating func setMidiConfiguration(_ configuration: LxrMidiConfig) {
        expandLegacyDelay()
        var config = configuration
        var footer = [UInt8](repeating: 0, count: Int(LXR_MIDI_FOOTER_SIZE))
        lxr_midi_kit_encode(&config, &footer)
        if midiConfiguration != nil { data.removeLast(footer.count) }
        // Keep the extension beyond the firmware's fixed read limit.
        let padding = 8 + parameterCount - data.count
        if padding > 0 { data.append(contentsOf: repeatElement(0, count: padding)) }
        data.append(contentsOf: footer)
    }
    private static let returnTag = Array(LXR_RETURN_KIT_TAG.utf8)
    private static let returnDefaults: [UInt8] = (0..<3).flatMap { _ in
        [UInt8(LXR_RETURN_PAN_CENTER), 0, 0, 0]
    }
    private var returnOffset: Int { Int(lxr_mac_kit_return_offset(rawParameters)) }
    private var returnDataRange: Range<Int>? {
        let start = returnOffset + Self.returnTag.count
        let end = start + Int(LXR_RETURN_CONTROLS)
        guard data.count >= end, data[returnOffset..<start].elementsEqual(Self.returnTag) else { return nil }
        guard Int(lxr_mac_kit_storage_size(rawParameters)) == returnOffset - 8 else { return nil }
        return start..<end
    }
    var fxReturns: [UInt8] {
        guard let range = returnDataRange else { return Self.returnDefaults }
        return data[range].enumerated().map { index, value in min(value, index % 4 == 0 ? 127 : 100) }
    }
    var hardwareData: Data {
        var exported = data
        if midiConfiguration != nil { exported.removeLast(Int(LXR_MIDI_FOOTER_SIZE)) }
        // The module reads FXR1 at the end of the FK01 base, after the kit
        // parameters. Only discard padding added for the desktop MIDI footer.
        if let range = returnDataRange, range.upperBound < exported.count,
           exported[range.upperBound...].allSatisfy({ $0 == 0 }) {
            exported.removeSubrange(range.upperBound...)
        }
        exported.withUnsafeMutableBytes { raw in
            let bytes = raw.bindMemory(to: UInt8.self)
            if let payload = bytes.baseAddress?.advanced(by: 8) {
                lxr_mac_strip_desktop_master_fx(payload, UInt32(bytes.count - 8))
            }
        }
        return exported
    }
    mutating func setFxReturn(_ index: Int, _ value: UInt8) {
        if rack_safe_profile() != 0 && index % 4 != 0 { return }
        guard Self.returnDefaults.indices.contains(index) else { return }
        var values = fxReturns
        let value = min(value, index % 4 == 0 ? 127 : 100)
        guard values[index] != value else { return }
        values[index] = value
        if let range = returnDataRange {
            data.replaceSubrange(range, with: values)
        } else {
            // Complete the compatible FX01/FXC1 prefix before appending FXR1.
            var bytes = rawParameters
            let send = UInt32(lxr_mac_send_parameter(2, 0))
            let existing = bytes[Int(send)]
            lxr_mac_set_kit_fx(&bytes, send, existing)
            assignRack(bytes)
            data.insert(contentsOf: Self.returnTag + values, at: returnOffset)
        }
    }
    mutating func setDuck(_ field: DuckControl, value: Int) {
        var bytes = rawParameters
        switch field {
        case .source: duck_kit_set_source(&bytes, UInt32(clamping: value))
        case .tempo: duck_kit_set_mode(&bytes, UInt32(clamping: value))
        case .shape: duck_kit_set_shape(&bytes, UInt32(clamping: value))
        case .offset: duck_kit_set_offset(&bytes, Int32(clamping: value))
        case .masterDepth: duck_kit_set_master_depth(&bytes, UInt32(clamping: value))
        case .excludedVoice: duck_kit_set_exclude(&bytes, UInt32(clamping: value))
        case .masterDrive: MasterFxKit_set_drive(&bytes, UInt32(clamping: value))
        case .masterCrush: MasterFxKit_set_crush(&bytes, UInt32(clamping: value))
        }
        assignRack(bytes)
    }

    mutating func setMasterFXType(_ type: UInt32, slot: Int) {
        var bytes = rawParameters
        lxr_mac_set_kit_master_fx_type(&bytes, UInt32(slot), type)
        assignRack(bytes)
    }

    mutating func set(_ id: Int, _ value: UInt8) {
        guard id >= 0 && id < parameterCount else { return }
        if rack_safe_profile() != 0 && rack_value_allowed(rawParameters, UInt32(id), UInt32(value)) == 0 { return }
        if isShortStockKit && (id + 8 >= data.count || id == legacyStereo) { expandLegacyDelay() }
        let duckTarget = id - Int(lxr_mac_duck_depth_parameter(0))
        if (0..<Int(DUCK_TARGET_COUNT)).contains(duckTarget) {
            var bytes = rawParameters
            duck_kit_set_depth(&bytes, UInt32(duckTarget), UInt32(value))
            assignRack(bytes)
            return
        }
        let slot = lxr_mac_matrix_slot(Int32(id))
        if slot >= 0 {
            var bytes = rawParameters
            lxr_mac_set_kit_matrix(&bytes, slot, UInt32(value))
            assignRack(bytes)
            return
        }
        if lxr_mac_is_filter_env(Int32(id)) != 0 {
            var bytes = rawParameters
            lxr_mac_set_kit_filter_env(&bytes, UInt32(id), value)
            assignRack(bytes)
            return
        }
        if lxr_mac_is_performance_fx(Int32(id)) != 0 {
            var bytes = rawParameters
            lxr_mac_set_kit_performance_fx(&bytes, UInt32(id), value)
            assignRack(bytes)
            return
        }
        let masterSlot = id - Int(lxr_mac_master_fx_parameter(0))
        if (0..<Int(LXR_MASTER_SLOTS)).contains(masterSlot) {
            var bytes = rawParameters
            guard MasterFxKit_has(bytes) != 0 else { return }
            MasterFxKit_set_value(&bytes, UInt32(masterSlot), UInt32(value))
            assignRack(bytes)
            return
        }
        if lxr_mac_is_fx_control(Int32(id)) != 0 {
            var bytes = rawParameters
            lxr_mac_set_kit_fx(&bytes, UInt32(id), value)
            assignRack(bytes)
            return
        }
        if Int32(id) >= lxr_mac_output_parameter(0) && Int32(id) <= lxr_mac_output_parameter(5) {
            var bytes = rawParameters
            if lxr_mac_set_direct_output(&bytes, Int32(id), value) != 0 {
                assignRack(bytes)
                return
            }
        }
        if data.count <= id+8 { data.append(contentsOf: repeatElement(0, count: id+9-data.count)) }
        data[id+8] = value
    }
    mutating func assignRack(_ parameters: [UInt8]) {
        let stock = Int(lxr_mac_stock_count())
        let oldSize = Int(lxr_mac_kit_storage_size(rawParameters))
        let newSize = Int(lxr_mac_kit_storage_size(parameters))
        if data.count < 8 + stock {
            data.append(contentsOf: repeatElement(0, count: 8 + stock - data.count))
        }
        // Replace understood bytes and preserve any opaque vendor tail.
        data.replaceSubrange(8..<min(8 + oldSize, data.count), with: parameters.prefix(newSize))
    }
    mutating func rename(_ name: String) {
        let folded = name.folding(options: .diacriticInsensitive, locale: Locale(identifier: "en_US_POSIX"))
        let printable = String(decoding: folded.utf8.filter { (32..<127).contains($0) }, as: UTF8.self)
            .trimmingCharacters(in: .whitespaces)
        let compatible = printable.prefix(8).trimmingCharacters(in: .whitespaces)
        guard !compatible.isEmpty else { return }
        var bytes = Array(compatible.utf8)
        bytes += Array(repeating: 0, count: 8 - bytes.count)
        data.replaceSubrange(0..<8, with: bytes)
    }
    func filename(slot: Int, stock: Bool = false) throws -> String {
        if !stock { return try SDName.file(LXR_SD_KIT, slot, name) }
        // Original Erica STOCK naming stays byte-for-byte compatible.
        guard (0...127).contains(slot) else { throw Failure.slot }
        let width = slot > 99 ? 4 : 5
        let allowed = Set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&()-@^_`{}~".utf8)
        let raw = data.prefix(8).prefix(while: { $0 != 0 }).map { allowed.contains($0) ? $0 : UInt8(95) }
        let prefix = String(format: slot > 99 ? "%03d-" : "%02d-", slot)
        return prefix + String(bytes: raw.prefix(width), encoding: .ascii)! + ".snd"
    }
}
