import Foundation

struct MidiVoiceSettings: Codable, Equatable {
    var chromatic: Bool
    var channel: Int
    var note: Int
    var low: Int
    var high: Int
    var transpose: Int

    init(_ raw: LxrMidiVoice) {
        chromatic = raw.chromatic != 0
        channel = Int(raw.channel)
        note = Int(raw.note)
        low = Int(raw.low)
        high = Int(raw.high)
        transpose = Int(raw.transpose)
    }

    var valid: Bool {
        (1...16).contains(channel) && (0...127).contains(note) &&
        (0...127).contains(low) && (low...127).contains(high) && (-24...24).contains(transpose)
    }

    var wire: LxrMidiVoice {
        LxrMidiVoice(chromatic: chromatic ? 1 : 0, channel: UInt8(channel), note: UInt8(note),
                     low: UInt8(low), high: UInt8(high), transpose: Int8(transpose))
    }
}

enum MidiLearnField: String, CaseIterable {
    case channel = "MIDI CHANNEL"
    case trigger = "TRIGGER NOTE"
    case low = "NOTE LOW"
    case high = "NOTE HIGH"
}

struct MidiSettings: Codable, Equatable {
    var voices: [MidiVoiceSettings]
    var openHat: Int

    init(_ raw: LxrMidiConfig = lxr_midi_defaults()) {
        var config = raw
        voices = (0..<Int(LXR_MIDI_VOICES)).map { MidiVoiceSettings(lxr_midi_voice(&config, UInt32($0))) }
        openHat = Int(raw.openHat)
    }

    var valid: Bool {
        voices.count == Int(LXR_MIDI_VOICES) && (0...127).contains(openHat) && voices.allSatisfy(\.valid)
    }

    var wire: LxrMidiConfig {
        var config = lxr_midi_defaults()
        guard valid else { return config }
        for (index, voice) in voices.enumerated() {
            lxr_midi_set_voice(&config, UInt32(index), voice.wire)
        }
        config.openHat = UInt8(openHat)
        return config
    }

    static func noteName(_ note: Int) -> String {
        let names = ["C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"]
        return names[note % 12] + String(note / 12 - 2)
    }

    mutating func learn(_ field: MidiLearnField, voice index: Int, note: Int, channel: Int) -> Bool {
        guard voices.indices.contains(index), (0...127).contains(note), (1...16).contains(channel) else { return false }
        switch field {
        case .channel: voices[index].channel = channel
        case .trigger:
            guard !voices[index].chromatic else { return false }
            voices[index].note = note
        case .low:
            guard voices[index].chromatic, note <= voices[index].high else { return false }
            voices[index].low = note
        case .high:
            guard voices[index].chromatic, note >= voices[index].low else { return false }
            voices[index].high = note
        }
        return true
    }

    var overlap: (first: Int, second: Int, note: Int)? { overlappingVoices(chromatic: Array(voices.indices)) }

    func overlappingVoices(chromatic eligible: [Int]) -> (first: Int, second: Int, note: Int)? {
        func notes(_ index: Int) -> [ClosedRange<Int>] {
            let voice = voices[index]
            if voice.chromatic { return eligible.contains(index) ? [voice.low...voice.high] : [] }
            return index == voices.count - 1 ? [voice.note...voice.note, openHat...openHat] : [voice.note...voice.note]
        }
        for first in voices.indices {
            for second in voices.indices where second > first && voices[first].channel == voices[second].channel {
                for a in notes(first) {
                    for b in notes(second) where a.overlaps(b) {
                        return (first, second, max(a.lowerBound, b.lowerBound))
                    }
                }
            }
        }
        return nil
    }
}

enum MidiPreset: String, CaseIterable {
    case classic = "CLASSIC DRUMS"
    case drumsBass = "DRUMS + BASS"
    case drumsTwo = "DRUMS + 2 SYNTHS"
    case multitimbral = "MULTITIMBRAL"
    case split = "KEYBOARD SPLIT"
    case custom = "CUSTOM"

    var selectableVoices: Int {
        switch self {
        case .drumsBass, .split: return 1
        case .drumsTwo: return 2
        default: return 0
        }
    }

    func settings(using selected: [Int], eligible: [Int], split splitNote: Int) -> MidiSettings? {
        var result = MidiSettings()
        if self == .custom { return nil }
        if self == .classic { return result }
        let targets = self == .multitimbral ? Array(result.voices.indices) : selected
        guard targets.count == (self == .multitimbral ? result.voices.count : selectableVoices),
              Set(targets).count == targets.count,
              targets.allSatisfy({ result.voices.indices.contains($0) && eligible.contains($0) }) else { return nil }
        if self == .split && !(43...127).contains(splitNote) { return nil }

        for (offset, index) in targets.enumerated() {
            result.voices[index].chromatic = true
            switch self {
            case .split: result.voices[index].low = splitNote
            case .multitimbral: result.voices[index].channel = index + 1
            default: result.voices[index].channel = offset + 2
            }
        }
        return result
    }
}

struct SavedMidiPreset: Codable, Equatable, Identifiable {
    let id: UUID
    let name: String
    let settings: MidiSettings
}

struct MidiPresetLibrary {
    let root: URL
    private let transactionRoot: URL?

    init(root: URL? = nil) {
        let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Freaksaver/LXR Eurorack", isDirectory: true)
        self.root = root ?? support.appendingPathComponent("MIDI Presets", isDirectory: true)
        transactionRoot = root == nil ? support.appendingPathComponent("VirtualSD", isDirectory: true) : nil
    }

    private func transact<T>(_ operation: () throws -> T) throws -> T {
        guard let transactionRoot else { return try operation() }
        return try LibraryTransaction.withLock(root: transactionRoot, operation)
    }

    func list() throws -> [SavedMidiPreset] {
        try transact {
            let urls: [URL]
            do { urls = try FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil) }
            catch let error as CocoaError where error.code == .fileReadNoSuchFile { return [] }
            return try urls.filter { $0.pathExtension == "json" }.compactMap { url in
                let preset = try JSONDecoder().decode(SavedMidiPreset.self, from: Data(contentsOf: url))
                guard preset.settings.valid && url.lastPathComponent == path(preset.id).lastPathComponent else { return nil }
                return preset
            }.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
        }
    }

    func save(name: String, settings: MidiSettings) throws -> SavedMidiPreset {
        try transact { try write(id: UUID(), name: name, settings: settings) }
    }

    func rename(_ preset: SavedMidiPreset, to name: String) throws -> SavedMidiPreset {
        try transact {
            try verifyUnchanged(preset)
            return try write(id: preset.id, name: name, settings: preset.settings)
        }
    }

    func remove(_ preset: SavedMidiPreset) throws {
        try transact {
            try verifyUnchanged(preset)
            try FileManager.default.removeItem(at: path(preset.id))
        }
    }

    func importPreset(_ preset: SavedMidiPreset) throws {
        try transact {
            let file = path(preset.id)
            if FileManager.default.fileExists(atPath: file.path) {
                let existing = try JSONDecoder().decode(SavedMidiPreset.self, from: Data(contentsOf: file))
                if existing == preset { return }
                _ = try write(id: UUID(), name: preset.name, settings: preset.settings)
            } else {
                _ = try write(id: preset.id, name: preset.name, settings: preset.settings)
            }
        }
    }

    private func verifyUnchanged(_ preset: SavedMidiPreset) throws {
        let existing = try JSONDecoder().decode(SavedMidiPreset.self, from: Data(contentsOf: path(preset.id)))
        guard existing == preset else {
            throw VirtualSD.Failure.message("Another instance changed this MIDI preset. Reopen the preset list and try again.")
        }
    }

    private func path(_ id: UUID) -> URL {
        root.appendingPathComponent(id.uuidString).appendingPathExtension("json")
    }

    private func write(id: UUID, name: String, settings: MidiSettings) throws -> SavedMidiPreset {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, trimmed.count <= 64, settings.valid else { throw CocoaError(.fileWriteInvalidFileName) }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        let preset = SavedMidiPreset(id: id, name: trimmed, settings: settings)
        try JSONEncoder().encode(preset).write(to: path(id), options: .atomic)
        return preset
    }
}
