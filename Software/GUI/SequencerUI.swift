import SwiftUI
import AppKit
import UniformTypeIdentifiers

private struct SequencerPattern: Codable, Equatable {
    let version: Int
    let bpm: Int
    let rows: [UInt16]
}

/// Owns the C state for as long as either the editor or its source node uses it.
final class SequencerRenderState: @unchecked Sendable {
    private let state: OpaquePointer

    init() {
        guard let state = lxr_sequencer_create(UInt32(lxr_mac_sample_rate())) else {
            preconditionFailure("Could not allocate the Standalone step sequencer.")
        }
        self.state = state
    }

    deinit { lxr_sequencer_destroy(state) }

    func render(left: UnsafeMutablePointer<Float>, right: UnsafeMutablePointer<Float>, count: UInt32) {
        duck_tempo(Float(lxr_sequencer_bpm(state)))
        lxr_mac_render_clocked(left, right, count, lxr_sequencer_render_step, UnsafeMutableRawPointer(state))
    }

    func setPlaying(_ playing: Bool) { lxr_sequencer_set_playing(state, playing ? 1 : 0) }
    func setBPM(_ bpm: Int) { lxr_sequencer_set_bpm(state, UInt32(bpm)) }
    func setStep(track: Int, step: Int, enabled: Bool) {
        lxr_sequencer_set_step(state, UInt32(track), UInt32(step), enabled ? 1 : 0)
    }
    func load(rows: [UInt16], bpm: Int) {
        lxr_sequencer_load_pattern(state, rows, UInt32(bpm))
    }
    func reset() { lxr_sequencer_reset_pattern(state) }
    var step: Int { Int(lxr_sequencer_step(state)) }
}

@MainActor
final class StandaloneSequencer: ObservableObject {
    static let minimumBPM = Int(LXR_SEQUENCER_MIN_BPM)
    static let maximumBPM = Int(LXR_SEQUENCER_MAX_BPM)
    let renderState = SequencerRenderState()
    @Published private(set) var playing = false
    @Published private(set) var bpm = Int(LXR_SEQUENCER_DEFAULT_BPM)
    @Published private(set) var rows = Array(repeating: UInt16(0), count: Int(LXR_SEQUENCER_TRACKS))
    @Published var audioError: String?
    @Published private(set) var patternName = ""
    @Published private(set) var names: [String] = []
    private let folder = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        .appendingPathComponent("Freaksaver/LXR Eurorack/Patterns", isDirectory: true)

    private struct Session: Codable {
        let pattern: SequencerPattern
        let saved: SequencerPattern?
        let name: String
    }
    private let preferences: UserDefaults
    private static let sessionKey = "sequencer.lastSession.v1"

    init(preferences: UserDefaults = .standard) {
        self.preferences = preferences
        refreshLibrary()
        if let data = preferences.data(forKey: Self.sessionKey),
           let last = try? JSONDecoder().decode(Session.self, from: data),
           Self.valid(last.pattern), last.saved.map(Self.valid) ?? true {
            restore(last.pattern, saved: last.saved, name: last.name)
        } else {
            // Earlier versions did not record the last selection.
            let recent = names.compactMap { name -> (URL, Date)? in
                let url = folder.appendingPathComponent(name + ".fkpattern")
                guard let date = try? url.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate else { return nil }
                return (url, date)
            }.sorted { $0.1 > $1.1 }
            for (url, _) in recent {
                if (try? load(from: url)) != nil { break }
            }
        }
    }

    nonisolated static func validateArchivePattern(_ data: Data) throws {
        let pattern = try JSONDecoder().decode(SequencerPattern.self, from: data)
        guard pattern.version == 1, pattern.rows.count == Int(LXR_SEQUENCER_TRACKS),
              (Int(LXR_SEQUENCER_MIN_BPM)...Int(LXR_SEQUENCER_MAX_BPM)).contains(pattern.bpm)
        else { throw CocoaError(.fileReadCorruptFile) }
    }

    private static func valid(_ snapshot: SequencerPattern) -> Bool {
        snapshot.version == 1 && snapshot.rows.count == Int(LXR_SEQUENCER_TRACKS)
            && (minimumBPM...maximumBPM).contains(snapshot.bpm)
    }

    private func remember() {
        let session = Session(pattern: pattern, saved: savedPattern, name: patternName)
        if let data = try? JSONEncoder().encode(session) { preferences.set(data, forKey: Self.sessionKey) }
    }

    private func restore(_ next: SequencerPattern, saved: SequencerPattern?, name: String) {
        renderState.load(rows: next.rows, bpm: next.bpm)
        rows = next.rows
        bpm = next.bpm
        savedPattern = saved
        patternName = name
    }

    func refreshLibrary() {
        let files = (try? FileManager.default.contentsOfDirectory(at: folder,
            includingPropertiesForKeys: nil, options: .skipsHiddenFiles)) ?? []
        names = files.filter { $0.pathExtension == "fkpattern" }
            .map { $0.deletingPathExtension().lastPathComponent }
            .sorted { $0.localizedStandardCompare($1) == .orderedAscending }
    }

    func libraryURL(_ name: String) throws -> URL {
        guard !name.isEmpty, !name.hasPrefix("."), name.utf8.count <= 200,
              name.rangeOfCharacter(from: CharacterSet(charactersIn: "/:").union(.controlCharacters)) == nil
        else { throw CocoaError(.fileWriteInvalidFileName) }
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        return folder.appendingPathComponent(name + ".fkpattern")
    }

    private var savedPattern: SequencerPattern?
    private var pattern: SequencerPattern { SequencerPattern(version: 1, bpm: bpm, rows: rows) }
    var hasChanges: Bool {
        if let savedPattern { return savedPattern != pattern }
        return rows.contains { $0 != 0 } || bpm != Int(LXR_SEQUENCER_DEFAULT_BPM)
    }

    func save(to url: URL) throws {
        let snapshot = pattern
        try LibraryTransaction.withLock(root: folder) {
            try JSONEncoder().encode(snapshot).write(to: url, options: .atomic)
        }
        refreshLibrary()
        savedPattern = snapshot
        patternName = url.deletingPathExtension().lastPathComponent
        remember()
    }

    func load(from url: URL) throws {
        let file = try FileHandle(forReadingFrom: url)
        defer { try? file.close() }
        guard let data = try file.read(upToCount: 4097), data.count <= 4096,
              let next = try? JSONDecoder().decode(SequencerPattern.self, from: data),
              Self.valid(next) else { throw CocoaError(.fileReadCorruptFile) }
        restore(next, saved: next, name: url.deletingPathExtension().lastPathComponent)
        remember()
    }

    func setPlaying(_ playing: Bool) {
        renderState.setPlaying(playing)
        self.playing = playing
    }

    func setBPM(_ input: Int) {
        let next = min(Self.maximumBPM, max(Self.minimumBPM, input))
        guard next != bpm else { return }
        renderState.setBPM(next)
        bpm = next
        remember()
    }

    func toggle(track: Int, step: Int) {
        let mask: UInt16 = 1 << step
        setStep(track: track, step: step, enabled: rows[track] & mask == 0)
    }

    func setStep(track: Int, step: Int, enabled: Bool) {
        let mask: UInt16 = 1 << step
        guard (rows[track] & mask != 0) != enabled else { return }
        renderState.setStep(track: track, step: step, enabled: enabled)
        if enabled { rows[track] |= mask } else { rows[track] &= ~mask }
        remember()
    }

    func reset() {
        renderState.reset()
        rows = Array(repeating: 0, count: rows.count)
        remember()
    }

    var step: Int { renderState.step }
}

struct SequencerLayout {
    static let barHeight: CGFloat = 40
    static let gridHeight: CGFloat = 179
    let editorHeight: CGFloat
    let gridHeight: CGFloat

    var height: CGFloat { editorHeight + Self.barHeight + gridHeight }

    init(expanded: Bool, screenHeight: CGFloat?, scale: CGFloat) {
        let base = LXRLayout.editorSize.height
        let available = screenHeight.map { floor($0 / scale) } ?? (base + Self.barHeight + Self.gridHeight)
        let content = max(1, available - Self.barHeight)
        let minimumGrid = expanded ? min(75, content / 3) : 0
        editorHeight = min(base, max(1, content - minimumGrid))
        gridHeight = expanded ? min(Self.gridHeight, max(0, content - editorHeight)) : 0
    }
}

private struct StepCell: Hashable {
    let track: Int
    let step: Int
}

private struct StepBounds: PreferenceKey {
    static let defaultValue: [StepCell: Anchor<CGRect>] = [:]
    static func reduce(value: inout [StepCell: Anchor<CGRect>], nextValue: () -> [StepCell: Anchor<CGRect>]) {
        value.merge(nextValue(), uniquingKeysWith: { _, next in next })
    }
}

// One tracking view keeps ownership until mouse-up, even across row and beat gaps.
// The underlying step buttons still supply keyboard and accessibility actions.
private struct StepPaintSurface: NSViewRepresentable {
    let cells: [StepCell: CGRect]
    let sequencer: StandaloneSequencer
    @Environment(\.isEnabled) private var isEnabled

    func makeNSView(context: Context) -> TrackingView {
        let view = TrackingView()
        view.setAccessibilityElement(false)
        return view
    }

    func updateNSView(_ view: TrackingView, context: Context) {
        view.cells = isEnabled ? cells : [:]
        view.sequencer = sequencer
    }

    final class TrackingView: NSView {
        var cells: [StepCell: CGRect] = [:]
        weak var sequencer: StandaloneSequencer?
        private var previous: CGPoint?
        private var enabled = false
        override var isFlipped: Bool { true }

        override func hitTest(_ point: NSPoint) -> NSView? {
            let local = convert(point, from: superview)
            return cells.values.contains { $0.contains(local) } ? self : nil
        }

        override func mouseDown(with event: NSEvent) {
            let point = convert(event.locationInWindow, from: nil)
            guard let sequencer, let cell = cells.first(where: { $0.value.contains(point) })?.key else { return }
            enabled = sequencer.rows[cell.track] & (1 << cell.step) == 0
            previous = point
            sequencer.setStep(track: cell.track, step: cell.step, enabled: enabled)
        }

        override func mouseDragged(with event: NSEvent) {
            guard let previous, let sequencer else { return }
            let point = convert(event.locationInWindow, from: nil)
            // AppKit may coalesce rapid mouse movements. Clip the travelled
            // segment against actual cell frames so skipped events leave no holes.
            for (cell, frame) in cells where Self.crosses(frame, from: previous, to: point) {
                sequencer.setStep(track: cell.track, step: cell.step, enabled: enabled)
            }
            self.previous = point
        }

        override func mouseUp(with event: NSEvent) {
            mouseDragged(with: event)
            previous = nil
        }

        private static func crosses(_ rect: CGRect, from a: CGPoint, to b: CGPoint) -> Bool {
            var entry: CGFloat = 0
            var exit: CGFloat = 1
            for (start, delta, low, high) in [(a.x, b.x - a.x, rect.minX, rect.maxX),
                                              (a.y, b.y - a.y, rect.minY, rect.maxY)] {
                if delta == 0 {
                    if start < low || start >= high { return false }
                } else {
                    let first = (low - start) / delta
                    let last = (high - start) / delta
                    entry = max(entry, min(first, last))
                    exit = min(exit, max(first, last))
                    if entry > exit { return false }
                }
            }
            return true
        }
    }
}

struct SequencerPanel: View {
    @ObservedObject var sequencer: StandaloneSequencer
    let tracks: [String]
    @Binding var expanded: Bool
    let gridHeight: CGFloat
    let togglePlayback: () -> Void
    let updateVersion: String?
    let later: () -> Void
    private let labelWidth: CGFloat = 155

    var body: some View {
        VStack(spacing: 0) {
            header
            if expanded && gridHeight > 0 {
                TimelineView(.animation(minimumInterval: 1 / 30, paused: !sequencer.playing)) { _ in
                    ScrollView(.vertical) {
                        grid(playhead: sequencer.step)
                    }
                    .scrollDisabled(gridHeight >= SequencerLayout.gridHeight)
                    .scrollBounceBehavior(.basedOnSize)
                }
                .frame(height: gridHeight)
            }
        }
        .background(LXRStyle.panel)
        .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
        .padding(.horizontal, 10)
        .padding(.bottom, 6)
    }

    private func choosePattern(saving: Bool, name: String = "") {
        NSApp.keyWindow?.makeFirstResponder(nil)
        do {
            if saving {
                let dialog = NSAlert()
                dialog.messageText = "Save Pattern"
                let input = NSTextField(string: sequencer.patternName.isEmpty ? "Pattern" : sequencer.patternName)
                input.frame = NSRect(x: 0, y: 0, width: 280, height: 24)
                dialog.accessoryView = input
                dialog.window.initialFirstResponder = input
                dialog.addButton(withTitle: "Save")
                dialog.addButton(withTitle: "Cancel")
                guard dialog.runModal() == .alertFirstButtonReturn else { return }
                let title = input.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
                let url = try sequencer.libraryURL(title)
                if FileManager.default.fileExists(atPath: url.path) {
                    let alert = NSAlert()
                    alert.messageText = "Replace pattern “\(title)”?"
                    alert.addButton(withTitle: "Replace")
                    alert.addButton(withTitle: "Cancel")
                    guard alert.runModal() == .alertFirstButtonReturn else { return }
                }
                try sequencer.save(to: url)
                return
            }
            let url: URL
            if name.isEmpty {
                let panel = NSOpenPanel()
                panel.title = "Open Pattern"
                panel.allowedContentTypes = [UTType(filenameExtension: "fkpattern") ?? .data]
                guard panel.runModal() == .OK, let file = panel.url else { return }
                url = file
            } else {
                url = try sequencer.libraryURL(name)
            }
            if sequencer.hasChanges {
                let alert = NSAlert()
                alert.messageText = "Replace unsaved pattern and tempo?"
                alert.addButton(withTitle: "Replace")
                alert.addButton(withTitle: "Cancel")
                guard alert.runModal() == .alertFirstButtonReturn else { return }
            }
            try sequencer.load(from: url)
        } catch {
            let alert = NSAlert(error: error)
            alert.messageText = saving ? "Could not save pattern" : "Could not load pattern"
            alert.runModal()
        }
    }

    private var patternPicker: some View {
        let selected = sequencer.patternName
        let suffix = sequencer.hasChanges ? " *" : ""
        let items = sequencer.names.map { ($0, $0 == selected ? $0 + suffix : $0) }
        return LXRPopup(label: "Pattern", items: items + [("", "Open from File…")],
                        selection: Binding(get: { selected.isEmpty ? "/" : selected },
                                           set: { choosePattern(saving: false, name: $0) }),
                        placeholder: (selected.isEmpty ? "Select pattern" : selected) + suffix)
            .frame(width: 210)
            .onAppear { sequencer.refreshLibrary() }
    }

    private final class TempoEditing: ObservableObject {
        var start: Int?
        @Published var typing = false
    }
    @StateObject private var tempoEdit = TempoEditing()
    @FocusState private var tempoFocused: Bool

    private var tempoControls: some View {
        HStack(spacing: 3) {
            tempoArrow(-1)
            Group {
                if tempoEdit.typing {
                    TextField("BPM", value: Binding(get: { sequencer.bpm }, set: sequencer.setBPM),
                              format: .number.grouping(.never))
                        .textFieldStyle(.plain).multilineTextAlignment(.center)
                        .focused($tempoFocused).onAppear { tempoFocused = true }
                        .onSubmit { tempoEdit.typing = false }
                        .onChange(of: tempoFocused) { _, focused in if !focused { tempoEdit.typing = false } }
                } else {
                    Text(String(sequencer.bpm))
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .contentShape(Rectangle())
                        .gesture(DragGesture(minimumDistance: 3, coordinateSpace: .global)
                            .onChanged { event in
                                let start = tempoEdit.start ?? sequencer.bpm
                                tempoEdit.start = start
                                let d = event.translation
                                let distance = abs(d.height) > abs(d.width) ? -d.height : d.width
                                sequencer.setBPM(start + Int(distance / 3))
                            }.onEnded { _ in tempoEdit.start = nil })
                        .onTapGesture { tempoEdit.typing = true }
                        .focusable()
                        .onKeyPress(.upArrow) { sequencer.setBPM(sequencer.bpm + 1); return .handled }
                        .onKeyPress(.downArrow) { sequencer.setBPM(sequencer.bpm - 1); return .handled }
                }
            }
            .font(.system(size: 13)).monospacedDigit().foregroundStyle(LXRStyle.text)
            .frame(width: 44, height: 23)
            .background(LXRStyle.background)
            .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
            .help("Drag to adjust or click to type. \(StandaloneSequencer.minimumBPM)–\(StandaloneSequencer.maximumBPM) BPM")
            tempoArrow(1)
        }
    }

    private func tempoArrow(_ delta: Int) -> some View {
        Button {
            tempoEdit.typing = false
            sequencer.setBPM(sequencer.bpm + delta)
        } label: {
            Image(systemName: delta < 0 ? "chevron.left" : "chevron.right")
                .frame(width: 20, height: 23).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .buttonRepeatBehavior(.enabled)
        .disabled(!(StandaloneSequencer.minimumBPM...StandaloneSequencer.maximumBPM).contains(sequencer.bpm + delta))
        .accessibilityLabel(delta < 0 ? "Decrease tempo" : "Increase tempo")
    }

    private var header: some View {
        HStack(spacing: 9) {
            Button { expanded.toggle() } label: {
                HStack(spacing: 8) {
                    Rectangle().fill(LXRStyle.accent).frame(width: 4, height: 12)
                        .rotationEffect(.degrees(18))
                    Text("SEQUENCER").tracking(0.65)
                    Image(systemName: expanded ? "chevron.down" : "chevron.right")
                        .font(.system(size: 9, weight: .semibold))
                }
                .font(.system(size: 11, weight: .semibold))
                .foregroundStyle(LXRStyle.heading)
                .padding(.trailing, 10)
                .frame(height: 32)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(expanded ? "Collapse sequencer" : "Expand sequencer")

            toolbarButton(active: sequencer.playing, action: togglePlayback) {
                HStack(spacing: 7) {
                    Image(systemName: sequencer.playing ? "stop.fill" : "play.fill")
                    Text(sequencer.playing ? "STOP" : "PLAY").frame(width: 28)
                }
            }
            .accessibilityLabel(sequencer.playing ? "Stop sequencer" : "Play sequencer")

            tempoControls
            Text("BPM")
            Text("1/16").padding(.leading, 7)
            if let error = sequencer.audioError {
                Text("Audio unavailable").foregroundStyle(LXRStyle.accent).help(error)
            }
            Spacer(minLength: 0)
            if let updateVersion {
                UpdateNotice(version: updateVersion, later: later)
                Spacer(minLength: 0)
            }
            patternPicker
            toolbarButton(action: { choosePattern(saving: true) }) { Text("SAVE PATTERN") }
            if expanded {
                toolbarButton(action: sequencer.reset) { Text("RESET PATTERN") }
                    .disabled(sequencer.rows.allSatisfy { $0 == 0 })
            }
        }
        .font(.system(size: 10)).foregroundStyle(LXRStyle.muted)
        .padding(.horizontal, 10)
        .frame(height: SequencerLayout.barHeight - 6)
        .background(LXRStyle.header)
    }

    private func toolbarButton<Label: View>(active: Bool = false, action: @escaping () -> Void,
                                            @ViewBuilder label: () -> Label) -> some View {
        Button(action: action) {
            label()
                .font(.system(size: 10, weight: .semibold))
                .foregroundStyle(active ? LXRStyle.accent : LXRStyle.text)
                .padding(.horizontal, 11)
                .frame(height: 27)
                .background(LXRStyle.panel)
                .overlay(Rectangle().strokeBorder(active ? LXRStyle.accent : LXRStyle.line).allowsHitTesting(false))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    private func grid(playhead: Int) -> some View {
        VStack(spacing: 3) {
            HStack(spacing: 9) {
                Color.clear.frame(width: labelWidth)
                columns { step in
                    Text(String(format: "%02d", step + 1))
                        .monospacedDigit()
                        .foregroundStyle(step == playhead ? LXRStyle.accent :
                                           step.isMultiple(of: 4) ? LXRStyle.heading : LXRStyle.muted)
                        .fontWeight(step == playhead ? .bold : .regular)
                        .frame(maxWidth: .infinity)
                }
            }
            .font(.system(size: 10))
            .frame(height: 17)
            ForEach(tracks.indices, id: \.self) { track in
                HStack(spacing: 9) {
                    HStack(spacing: 8) {
                        Text(String(format: "%02d", track + 1)).monospacedDigit()
                            .foregroundStyle(track >= 5 ? LXRStyle.accent : LXRStyle.muted)
                        Text(tracks[track]).lineLimit(1)
                    }
                    .font(.system(size: 11))
                    .frame(width: labelWidth, alignment: .leading)
                    columns { step in
                        let active = sequencer.rows[track] & (1 << step) != 0
                        Button { sequencer.toggle(track: track, step: step) } label: {
                            RoundedRectangle(cornerRadius: 2)
                                .fill(active ? LXRStyle.accent.opacity(0.88) :
                                        Color(white: step.isMultiple(of: 4) ? 0.21 : 0.17))
                                .overlay {
                                    RoundedRectangle(cornerRadius: 2)
                                        .strokeBorder(step == playhead ? LXRStyle.heading : LXRStyle.line.opacity(0.65))
                                }
                                .frame(height: 17)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel("Trigger \(track + 1), \(tracks[track]), step \(step + 1)")
                        .accessibilityValue(active ? "On" : "Off")
                        .anchorPreference(key: StepBounds.self, value: .bounds) { [StepCell(track: track, step: step): $0] }
                    }
                }
            }
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 7)
        .overlayPreferenceValue(StepBounds.self) { anchors in
            GeometryReader { geometry in
                StepPaintSurface(cells: anchors.mapValues { geometry[$0] }, sequencer: sequencer)
            }
        }
    }

    private func columns<Cell: View>(@ViewBuilder cell: @escaping (Int) -> Cell) -> some View {
        HStack(spacing: 7) {
            ForEach(0..<4) { group in
                HStack(spacing: 3) {
                    ForEach(0..<4) { index in cell(group * 4 + index) }
                }
                .frame(maxWidth: .infinity)
            }
        }
    }
}
