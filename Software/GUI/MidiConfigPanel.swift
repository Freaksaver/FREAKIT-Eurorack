import SwiftUI
import Combine

@MainActor
private func midiField<T: Hashable>(
    _ label: String, _ items: [(T, String)], _ selection: Binding<T>, width: CGFloat,
    placeholder: String? = nil
) -> some View {
    LXRPopup(label: label, items: items, selection: selection, placeholder: placeholder).frame(width: width)
}

private let midiModes = [(false, "DRUM"), (true, "CHROMATIC")]
private let midiChannels = (1...16).map { ($0, String($0)) }
private let midiNotes = (0...127).map { ($0, MidiSettings.noteName($0)) }
private let midiTranspose = (-24...24).map { ($0, $0 > 0 ? "+\($0)" : String($0)) }

@MainActor
private func midiBinding<T>(_ audio: DrumAudio, _ index: Int, _ field: WritableKeyPath<MidiVoiceSettings, T>) -> Binding<T> {
    Binding(get: { audio.midiSettings.voices[index][keyPath: field] },
            set: { value in audio.setMidiVoice(index) { $0[keyPath: field] = value } })
}

@MainActor
struct MidiQuickControls: View {
    @ObservedObject var audio: DrumAudio

    var body: some View {
        let voice = audio.selected
        HStack(spacing: 5) {
            midiField("MIDI Mode", audio.chromaticVoices.contains(voice) ? midiModes : [midiModes[0]],
                      midiBinding(audio, voice, \.chromatic), width: 92, placeholder: "CHROMATIC")
            midiField("MIDI Channel", midiChannels.map { ($0.0, "CH \($0.1)") },
                      midiBinding(audio, voice, \.channel), width: 58)
            Button("MIDI", action: audio.showNoteMapping)
                .buttonStyle(LXRButtonStyle())
                .fixedSize()
                .help("Open MIDI configuration")
        }
    }
}

@MainActor
private final class MidiPanelState: ObservableObject {
    @Published var choices: [MidiLearnField] = Array(repeating: .trigger, count: 6)
    @Published var learning: LearnTarget?
    @Published var activity = Array(repeating: 0.0, count: 6)
    @Published var counters = Array(repeating: UInt32(0), count: 6)
    @Published var targetA = 0
    @Published var targetB = 1
    @Published var split = 48
    @Published var sources: [MidiInputSource] = []
    @Published var inputID: Int32?
    @Published var libraryEntries: [SavedMidiPreset] = []
    @Published var librarySelection: UUID?
    @Published var libraryAction: LibraryAction?
    @Published var presetName = ""
    @Published var feedback = ""

    struct LearnTarget {
        let voice: Int
        let field: MidiLearnField
    }

    enum LibraryAction {
        case save, rename, delete

        var button: String {
            switch self {
            case .save: return "SAVE"
            case .rename: return "RENAME"
            case .delete: return "DELETE"
            }
        }
    }
}

@MainActor
struct MidiConfigPanel: View {
    @ObservedObject var audio: DrumAudio
    @StateObject private var ui = MidiPanelState()
    private let library = MidiPresetLibrary()
    private let pulse = Timer.publish(every: 0.04, on: .main, in: .common).autoconnect()

    var body: some View {
        VStack(spacing: 11) {
            title
            presetBar
            header
            VStack(spacing: 4) {
                ForEach(0..<6) { voiceRow($0) }
            }
            libraryBar
            HStack(spacing: 10) {
                footer
                Button("DONE", action: audio.showNoteMapping)
                    .buttonStyle(LXRButtonStyle())
                    .keyboardShortcut(.cancelAction)
            }
        }
        .padding(14)
        .frame(maxWidth: 1110)
        .background(LXRStyle.panel)
        .overlay(Rectangle().strokeBorder(LXRStyle.line, lineWidth: 1).allowsHitTesting(false))
        .padding(.horizontal, 12)
        .padding(.vertical, 8)
        .onAppear(perform: openPanel)
        .onDisappear(perform: cancelLearn)
        .onReceive(pulse) { _ in pollMidi() }
        .onChange(of: audio.engines) { _, _ in
            cancelLearn()
            chooseDefaultTargets()
        }
        .onChange(of: audio.midiSettings) { _, current in
            if let learning = ui.learning, !fields(for: current.voices[learning.voice]).contains(learning.field) {
                cancelLearn()
            }
            synchronizePresetTargets()
        }
    }

    private var title: some View {
        HStack(spacing: 9) {
            Rectangle().fill(LXRStyle.accent).frame(width: 4, height: 14)
            Text("MIDI CONFIG").font(.system(size: 14, weight: .semibold))
            Spacer()
        }
        .padding(.horizontal, 8)
        .frame(height: 32)
        .background(LXRStyle.header)
    }

    private var presetBar: some View {
        HStack(spacing: 8) {
            caption("MIDI PRESET")
            midiField("MIDI Preset", MidiPreset.allCases.map { ($0, $0.rawValue) },
                      Binding(get: { audio.midiPreset }, set: { applyPreset($0) }), width: 180)
            if audio.midiPreset.selectableVoices > 0 {
                caption(audio.midiPreset == .drumsBass ? "BASS VOICE" : "SYNTH 1")
                midiField("Chromatic Voice 1", eligibleTargets(excluding: audio.midiPreset == .drumsTwo ? ui.targetB : nil),
                          Binding(get: { ui.targetA }, set: { ui.targetA = $0; applyPreset(audio.midiPreset) }), width: 154)
            }
            if audio.midiPreset == .drumsTwo {
                caption("SYNTH 2")
                midiField("Chromatic Voice 2", eligibleTargets(excluding: ui.targetA),
                          Binding(get: { ui.targetB }, set: { ui.targetB = $0; applyPreset(.drumsTwo) }), width: 154)
            }
            if audio.midiPreset == .split {
                caption("SPLIT AT")
                midiField("Split Note", Array(midiNotes.dropFirst(43)),
                          Binding(get: { ui.split }, set: { ui.split = $0; applyPreset(.split) }), width: 72)
            }
            Spacer(minLength: 4)
            if audio.plugin == nil {
                caption("MIDI INPUT")
                midiField("MIDI Input", [(nil, "OFF")] + ui.sources.map { (Optional($0.id), $0.name) },
                          Binding(get: { ui.inputID }, set: { selectInput($0) }), width: 160)
            }
        }
    }

    private var header: some View {
        HStack(spacing: 8) {
            column("VOICE / ENGINE", 220)
            column("MODE", 104)
            column("MIDI CH", 70)
            column("NOTE ASSIGNMENT", 300)
            column("LEARN TARGET", 128)
            Spacer()
        }
        .padding(.horizontal, 8)
        .frame(height: 21)
        .background(LXRStyle.header)
    }

    private func voiceRow(_ index: Int) -> some View {
        let config = audio.midiSettings.voices[index]
        let supported = audio.chromaticVoices.contains(index)
        let active = ui.activity[index] > ProcessInfo.processInfo.systemUptime
        let armed = ui.learning?.voice == index
        let choice = fields(for: config).contains(ui.choices[index]) ? ui.choices[index] : fields(for: config)[0]
        return HStack(spacing: 8) {
            HStack(spacing: 8) {
                Circle().fill(active ? LXRStyle.accent : LXRStyle.line).frame(width: 6, height: 6)
                    .accessibilityLabel(active ? "MIDI active" : "MIDI inactive")
                Text(String(format: "%02d", index + 1)).font(.system(size: 10, design: .monospaced))
                    .foregroundStyle(LXRStyle.muted)
                Text(audio.names[audio.engines[index]].uppercased())
                    .font(.system(size: 11, weight: .semibold)).lineLimit(1)
            }.frame(width: 220, alignment: .leading)
            midiField("Voice \(index + 1) Mode", supported ? midiModes : [midiModes[0]],
                      midiBinding(audio, index, \.chromatic), width: 104, placeholder: "CHROMATIC")
                .help(supported ? "Voice MIDI mode" : "This engine supports Drum only")
            midiField("Voice \(index + 1) MIDI Channel", midiChannels,
                      midiBinding(audio, index, \.channel), width: 70)
            noteControls(index, config: config, supported: supported).frame(width: 300, alignment: .leading)
            midiField("Voice \(index + 1) Learn Target", fields(for: config).map { ($0, $0.rawValue) },
                      Binding(get: { choice }, set: { ui.choices[index] = $0; if armed { arm(index, $0) } }), width: 128)
            Button(armed ? "CANCEL" : "LEARN") {
                if armed { cancelLearn() }
                else { arm(index, choice) }
            }.buttonStyle(LXRButtonStyle(active: armed)).frame(width: 72)
                .accessibilityLabel(armed ? "Cancel MIDI Learn" : "Learn Voice \(index + 1) \(choice.rawValue)")
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 8)
        .frame(height: 43)
        .background(index.isMultiple(of: 2) ? LXRStyle.background : LXRStyle.header)
        .overlay(Rectangle().strokeBorder(armed ? LXRStyle.accent : LXRStyle.line, lineWidth: 1).allowsHitTesting(false))
    }

    private func noteControls(_ index: Int, config: MidiVoiceSettings, supported: Bool) -> some View {
        HStack(spacing: 8) {
            if config.chromatic && !supported {
                Text("CHROMATIC UNAVAILABLE").foregroundStyle(LXRStyle.accent)
            } else if config.chromatic {
                labeled("NOTE LOW") {
                    midiField("Voice \(index + 1) Note Low", Array(midiNotes.prefix(config.high + 1)),
                              midiBinding(audio, index, \.low), width: 82)
                }
                labeled("NOTE HIGH") {
                    midiField("Voice \(index + 1) Note High", Array(midiNotes.dropFirst(config.low)),
                              midiBinding(audio, index, \.high), width: 82)
                }
                labeled("TRANSPOSE") {
                    midiField("Voice \(index + 1) Transpose", midiTranspose,
                              midiBinding(audio, index, \.transpose), width: 82)
                }
            } else {
                labeled("TRIGGER NOTE") {
                    midiField("Voice \(index + 1) Trigger Note", midiNotes,
                              midiBinding(audio, index, \.note), width: 82)
                }
                if index == 5 {
                    labeled("OPEN HI-HAT") {
                        midiField("Open Hi-Hat Note", midiNotes, Binding(get: { audio.midiSettings.openHat }, set: { value in
                            var next = audio.midiSettings
                            next.openHat = value
                            audio.applyMidiSettings(next)
                        }), width: 82)
                    }
                }
            }
        }
    }

    private var libraryBar: some View {
        HStack(spacing: 6) {
            caption("USER PRESETS")
            midiField("User MIDI Presets", ui.libraryEntries.map { (Optional($0.id), $0.name) },
                      Binding(get: { ui.librarySelection }, set: { ui.librarySelection = $0 }),
                      width: 156, placeholder: "SELECT PRESET")
                .disabled(ui.libraryEntries.isEmpty || ui.libraryAction != nil)
            Button("LOAD MIDI PRESET", action: loadLibraryPreset).buttonStyle(LXRButtonStyle())
                .disabled(ui.librarySelection == nil || ui.libraryAction != nil)
            Button("SAVE MIDI PRESET") { beginLibraryAction(.save) }.buttonStyle(LXRButtonStyle())
                .disabled(ui.libraryAction != nil)
            Button("RENAME") { beginLibraryAction(.rename) }.buttonStyle(LXRButtonStyle())
                .disabled(ui.librarySelection == nil || ui.libraryAction != nil)
            Button("DELETE") { beginLibraryAction(.delete) }.buttonStyle(LXRButtonStyle())
                .disabled(ui.librarySelection == nil || ui.libraryAction != nil)
            Spacer()
            Button("RESET TO DEFAULT") { applyPreset(.classic) }.buttonStyle(LXRButtonStyle())
        }
    }

    @ViewBuilder private var footer: some View {
        if let libraryAction = ui.libraryAction {
            HStack(spacing: 7) {
                if libraryAction == .delete {
                    Text("Delete “\(selectedPreset?.name ?? "")”?").lineLimit(1)
                } else {
                    caption("PRESET NAME")
                    TextField("Name", text: $ui.presetName)
                        .textFieldStyle(.plain)
                        .padding(5)
                        .background(LXRStyle.background)
                        .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
                        .frame(width: 205)
                        .onSubmit(confirmLibraryAction)
                }
                Button(libraryAction.button, action: confirmLibraryAction).buttonStyle(LXRButtonStyle(prominent: true))
                Button("CANCEL") { ui.libraryAction = nil }.buttonStyle(LXRButtonStyle())
                if !ui.feedback.isEmpty { Text(ui.feedback).foregroundStyle(LXRStyle.accent).lineLimit(1) }
                Spacer()
            }
        } else {
            HStack(spacing: 8) {
                if let learning = ui.learning {
                    Text("PLAY A NOTE · VOICE \(learning.voice + 1) · \(learning.field.rawValue)")
                        .foregroundStyle(LXRStyle.accent)
                } else if !ui.feedback.isEmpty {
                    Text(ui.feedback).lineLimit(1)
                }
                Spacer(minLength: 10)
                if let overlap = audio.midiSettings.overlappingVoices(chromatic: audio.chromaticVoices) {
                    let channel = audio.midiSettings.voices[overlap.first].channel
                    Text("CH \(channel) · \(MidiSettings.noteName(overlap.note)) triggers voices \(overlap.first + 1) + \(overlap.second + 1)")
                        .font(.system(size: 10)).foregroundStyle(LXRStyle.muted)
                }
            }.frame(height: 27)
        }
    }

    private func caption(_ title: String) -> some View {
        Text(title).font(.system(size: 9, weight: .medium)).foregroundStyle(LXRStyle.muted).lineLimit(1)
    }

    private func column(_ title: String, _ width: CGFloat) -> some View {
        caption(title).frame(width: width, alignment: .leading)
    }

    private func labeled<Content: View>(_ title: String, @ViewBuilder field: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 2) { caption(title); field() }
    }

    private func eligibleTargets(excluding excluded: Int?) -> [(Int, String)] {
        audio.chromaticVoices.filter { $0 != excluded }.map { ($0, "\($0 + 1) · \(audio.names[audio.engines[$0]])") }
    }

    private func chooseDefaultTargets() {
        let eligible = audio.chromaticVoices
        if !eligible.contains(ui.targetA), let first = eligible.first { ui.targetA = first }
        if ui.targetB == ui.targetA || !eligible.contains(ui.targetB), let next = eligible.first(where: { $0 != ui.targetA }) {
            ui.targetB = next
        }
    }

    private func synchronizePresetTargets() {
        let voices = audio.midiSettings.voices
        switch audio.midiPreset {
        case .drumsBass, .drumsTwo:
            if let bass = voices.firstIndex(where: { $0.chromatic && $0.channel == 2 }) { ui.targetA = bass }
            if let second = voices.firstIndex(where: { $0.chromatic && $0.channel == 3 }) { ui.targetB = second }
        case .split:
            if let upper = voices.firstIndex(where: { $0.chromatic }) {
                ui.targetA = upper
                ui.split = voices[upper].low
            }
        default: break
        }
        chooseDefaultTargets()
    }

    private func applyPreset(_ preset: MidiPreset) {
        cancelLearn()
        ui.feedback = ""
        if preset == .custom {
            audio.applyMidiSettings(audio.midiSettings)
            return
        }
        chooseDefaultTargets()
        let selected = Array([ui.targetA, ui.targetB].prefix(preset.selectableVoices))
        guard let settings = preset.settings(using: selected, eligible: audio.chromaticVoices, split: ui.split) else {
            ui.feedback = "This preset requires more chromatic-capable voices."
            return
        }
        audio.applyMidiSettings(settings, preset: preset)
    }

    private func fields(for voice: MidiVoiceSettings) -> [MidiLearnField] {
        voice.chromatic ? [.channel, .low, .high] : [.trigger, .channel]
    }

    private func arm(_ index: Int, _ field: MidiLearnField) {
        ui.feedback = ""
        ui.learning = MidiPanelState.LearnTarget(voice: index, field: field)
        audio.armMidiLearn(true)
    }

    private func cancelLearn() {
        ui.learning = nil
        audio.armMidiLearn(false)
    }

    private func pollMidi() {
        let snapshot = audio.midiMonitor()
        // The timer drives rendering only while an ui.activity pulse is visible.
        let now = ProcessInfo.processInfo.systemUptime
        for index in ui.counters.indices {
            if ui.counters[index] != snapshot[index + 1] {
                ui.counters[index] = snapshot[index + 1]
                ui.activity[index] = now + 0.13
            } else if ui.activity[index] != 0 && ui.activity[index] <= now {
                ui.activity[index] = 0
            }
        }
        guard let target = ui.learning, snapshot[0] & 0x80000000 != 0 else { return }
        cancelLearn()
        let note = Int(snapshot[0] & 127)
        let channel = Int((snapshot[0] >> 7) & 15) + 1
        var next = audio.midiSettings
        if next.learn(target.field, voice: target.voice, note: note, channel: channel) {
            audio.applyMidiSettings(next)
            ui.feedback = "Voice \(target.voice + 1) learned \(target.field == .channel ? "channel \(channel)" : MidiSettings.noteName(note))."
        } else {
            ui.feedback = "Learn again with a note inside the opposite range boundary."
        }
    }

    private func selectInput(_ id: Int32?) {
        do { try audio.chooseMidiInput(id, from: ui.sources); ui.inputID = id }
        catch { ui.feedback = error.localizedDescription }
    }

    private var selectedPreset: SavedMidiPreset? { ui.libraryEntries.first { $0.id == ui.librarySelection } }

    private func openPanel() {
        ui.targetA = audio.selected
        synchronizePresetTargets()
        ui.counters = Array(audio.midiMonitor().dropFirst())
        if audio.plugin == nil { ui.sources = MidiInput.sources(); ui.inputID = audio.midiInputID }
        reloadLibrary()
    }

    private func reloadLibrary() {
        do { ui.libraryEntries = try library.list() }
        catch { ui.feedback = error.localizedDescription }
        if selectedPreset == nil { ui.librarySelection = ui.libraryEntries.first?.id }
    }

    private func loadLibraryPreset() {
        let wanted = ui.librarySelection
        reloadLibrary()
        guard let preset = ui.libraryEntries.first(where: { $0.id == wanted }) else { return }
        cancelLearn()
        audio.applyMidiSettings(preset.settings)
        ui.feedback = "Loaded “\(preset.name)”."
    }

    private func beginLibraryAction(_ action: MidiPanelState.LibraryAction) {
        cancelLearn()
        ui.libraryAction = action
        ui.feedback = ""
        ui.presetName = action == .rename ? selectedPreset?.name ?? "" : ""
    }

    private func confirmLibraryAction() {
        guard let action = ui.libraryAction else { return }
        ui.feedback = ""
        do {
            switch action {
            case .save:
                ui.librarySelection = try library.save(name: ui.presetName, settings: audio.midiSettings).id
            case .rename:
                if let preset = selectedPreset { _ = try library.rename(preset, to: ui.presetName) }
            case .delete:
                if let preset = selectedPreset { try library.remove(preset) }
            }
            ui.libraryAction = nil
            reloadLibrary()
        } catch { ui.feedback = error.localizedDescription }
    }
}
