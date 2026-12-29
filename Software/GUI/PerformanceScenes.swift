import Foundation

struct SceneMacroControl: Identifiable {
    let group: String
    let parameter: SoundParameter
    var id: Int { parameter.id }
}

struct SceneParameterRow: Identifiable, Equatable {
    let id: Int
    let group: String
    let name: String
    let kitValue: String
    let targetValue: String
    let baseRaw: UInt8?
    let targetRaw: UInt8
    let delta: String
    let compatible: Bool
    let parameter: SoundParameter?
}

extension LxrScene {
    var title: String {
        withUnsafeBytes(of: name) { String(decoding: $0.prefix(while: { $0 != 0 }), as: UTF8.self) }
    }
    var isEmpty: Bool { count == 0 && title.isEmpty }

    mutating func rename(_ title: String) {
        let ascii = title.folding(options: .diacriticInsensitive, locale: Locale(identifier: "en_US_POSIX"))
        let bytes = ascii.utf8.filter { (32..<127).contains($0) }.prefix(Int(LXR_SCENE_NAME) - 1)
        withUnsafeMutableBytes(of: &name) { buffer in
            buffer.initializeMemory(as: UInt8.self, repeating: 0)
            buffer.copyBytes(from: bytes)
        }
    }
    var mappedEntries: [LxrSceneEntry] {
        withUnsafeBytes(of: entries) { raw in
            Array(raw.bindMemory(to: LxrSceneEntry.self).prefix(Int(count)))
        }
    }

    func entry(_ id: Int) -> LxrSceneEntry? {
        withUnsafeBytes(of: entries) { raw in
            raw.bindMemory(to: LxrSceneEntry.self).prefix(Int(count)).first {
                Int($0.parameter) == id && $0.mode == 0 && $0.reserved == 0
            }
        }
    }

    func target(_ id: Int, module: UInt8) -> Double? {
        guard let entry = entry(id), entry.module == module else { return nil }
        return Double(entry.target)
    }
    mutating func remove(_ id: Int) {
        let activeCount = Int(count)
        let removed = withUnsafeMutableBytes(of: &entries) { raw in
            let entries = raw.bindMemory(to: LxrSceneEntry.self)
            guard let index = entries.prefix(activeCount).firstIndex(where: { Int($0.parameter) == id }) else { return false }
            for i in index..<(activeCount - 1) { entries[i] = entries[i + 1] }
            return true
        }
        if removed { count -= 1 }
    }
}

struct SceneBank {
    static let slots = 0..<Int(LXR_SCENE_COUNT)
    var scenes = Self.slots.map { _ in LxrScene() }

    init() {}
    init(data: Data) throws {
        let bank = UnsafeMutablePointer<LxrSceneBank>.allocate(capacity: 1)
        bank.initialize(to: LxrSceneBank())
        defer { bank.deinitialize(count: 1); bank.deallocate() }
        guard data.count <= Int(LXR_SCENE_WIRE_MAX), data.withUnsafeBytes({ bytes in
            lxr_scene_decode(bank, bytes.bindMemory(to: UInt8.self).baseAddress, bytes.count) != 0
        }) else { throw VirtualSD.Failure.message("The Performance Scene file is damaged or uses an unsupported format.") }
        for index in Self.slots { scenes[index] = lxr_scene_at(bank, UInt32(index)).pointee }
    }
    func encode() throws -> Data {
        let bank = UnsafeMutablePointer<LxrSceneBank>.allocate(capacity: 1)
        bank.initialize(to: LxrSceneBank())
        defer { bank.deinitialize(count: 1); bank.deallocate() }
        for index in Self.slots { lxr_scene_at(bank, UInt32(index)).pointee = scenes[index] }
        var data = Data(count: Int(LXR_SCENE_WIRE_MAX))
        let used = data.withUnsafeMutableBytes { bytes in
            lxr_scene_encode(bank, bytes.bindMemory(to: UInt8.self).baseAddress, bytes.count)
        }
        guard used > 0 else { throw VirtualSD.Failure.message("Could not encode the Performance Scenes for this kit.") }
        data.count = used
        return data
    }
    mutating func filter(kit: KitFile, indices: [Int] = Array(Self.slots)) -> Int {
        let parameters = kit.parameters
        return indices.reduce(0) { skipped, index in
            skipped + Int(lxr_scene_filter(&scenes[index], parameters))
        }
    }
}

struct PerformanceConfig {
    static let sources = ["INTERNAL", "CV1", "CV2", "CV3", "CV4", "CV5"]
    var source = 0
    var range = 0
    var invert = false
    var mutePriority = false

    init() {}
    init(globals: Data, currentSize: Int) {
        guard globals.count >= currentSize else { return }
        source = min(Int(globals[currentSize - 4]), Self.sources.count - 1)
        range = min(Int(globals[currentSize - 3]), 1)
        invert = globals[currentSize - 2] == 1
        mutePriority = globals[currentSize - 1] == 1
    }
    func write(to globals: inout Data, currentSize: Int) {
        if globals.count < currentSize { globals.append(Data(count: currentSize - globals.count)) }
        globals.replaceSubrange((currentSize - 4)..<currentSize,
                                with: [UInt8(source), UInt8(range), invert ? 1 : 0, mutePriority ? 1 : 0])
    }
}
