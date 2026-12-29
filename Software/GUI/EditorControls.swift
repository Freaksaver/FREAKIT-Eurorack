import SwiftUI
import AppKit

// UI only: values remain in their original firmware byte ranges.
enum LXRLayout {
    static let editorSize = CGSize(width: 1280, height: 620)
    static let voiceHeading: CGFloat = 22
    static let voiceSelectorHeight: CGFloat = 25
    static let parameterRow: CGFloat = 21
    static let navigationTileHeight: CGFloat = 48
    static let sampleRateLabel = "S. rate"
    static let gap: CGFloat = 6
    static let inset: CGFloat = 12
}

enum LXREditorZoom: Int, CaseIterable {
    case compact = 80
    case actualSize = 100
    case large = 120
    case extraLarge = 140
    case doubleSize = 200

    var factor: CGFloat { CGFloat(rawValue) / 100 }
    var title: String { "\(rawValue)%" }
    var size: CGSize {
        CGSize(width: (LXRLayout.editorSize.width * factor).rounded(),
               height: (LXRLayout.editorSize.height * factor).rounded())
    }
}

enum LXRStyle {
    static let background = Color(red: 0.075, green: 0.075, blue: 0.08)
    static let panel = Color(red: 0.105, green: 0.105, blue: 0.11)
    static let header = Color(red: 0.14, green: 0.14, blue: 0.145)
    static let line = Color(red: 0.27, green: 0.27, blue: 0.28)
    static let text = Color(.sRGB, red: 196.0 / 255, green: 196.0 / 255, blue: 199.0 / 255)
    static let heading = Color(red: 0.91, green: 0.91, blue: 0.92)
    static let muted = Color(red: 0.65, green: 0.65, blue: 0.67)
    static let accent = Color(.sRGB, red: 1, green: 0.31, blue: 0.31)
    static let manualOverride = Color(.sRGB, red: 1, green: 0.62, blue: 0.24)
}

extension SoundParameter {
    // menu.c displays coarse pitch relative to note 60, and fine/pan relative to 63.
    var displayOffset: Int {
        if let displayCenter { return -displayCenter }
        if ["Pitch", "FM pitch", "Mod 1 pitch", "Mod 2 pitch"].contains(label) { return -60 }
        if ["Fine tune", "Pan"].contains(label) { return -63 }
        return Int(lxr_mac_filter_env_offset(Int32(id)))
    }
    var displayRange: ClosedRange<Double> {
        Double(displayOffset)...(Double(maximum) * displayScale + Double(displayOffset))
    }
    var displaysPercentValue: Bool { displaysPercent || lxr_mac_filter_env_offset(Int32(id)) != 0 }

    private var sceneUnit: String {
        if technoIndex == Int(TK_TUNE.rawValue) && displayCenter == 64 || modularHatIndex == Int(MH_PITCH.rawValue) { return "" }
        if displaysPercentValue { return "%" }
        if let index = technoIndex, let unit = techno_kick_control(UInt32(index))?.pointee.unit {
            return String(cString: unit)
        }
        if let index = clapIndex, let unit = acp_control(UInt32(index))?.pointee.unit {
            return String(cString: unit)
        }
        if let index = modularHatIndex, let unit = modular_hat_control(UInt32(index))?.pointee.unit {
            return String(cString: unit)
        }
        return ""
    }

    private func sceneMagnitude(_ raw: UInt8) -> Double {
        if technoIndex == Int(TK_TUNE.rawValue) && displayCenter == 64 || modularHatIndex == Int(MH_PITCH.rawValue) { return Double(raw) - 64 }
        if let index = technoIndex { return Double(techno_kick_value(UInt32(index), UInt32(raw))) }
        if let index = clapIndex { return Double(acp_value(UInt32(index), UInt32(raw))) }
        if modularHatIndex == Int(MH_LOW_CUT.rawValue) { return Double(modular_hat_cutoff(UInt32(raw), hatEQ)) }
        if let index = modularHatIndex { return Double(modular_hat_value(UInt32(index), UInt32(raw))) }
        return Double(raw) * displayScale + Double(displayOffset)
    }

    private func sceneOff(_ raw: UInt8) -> Bool {
        guard let index = modularHatIndex else { return false }
        return Int(raw) == maximum && (index == Int(MH_TONE.rawValue) ||
            (index == Int(MH_LOW_CUT.rawValue) && hatEQ == UInt32(MH_EQ_FULL)))
    }

    func sceneReadout(_ raw: UInt8) -> String {
        if options.indices.contains(Int(raw)) { return options[Int(raw)] }
        if sceneOff(raw) { return "Off" }
        if technoIndex == nil && modularHatIndex == nil && clapIndex == nil {
            let value = sceneMagnitude(raw)
            let readout = displayScale == 1 || value.rounded() == value
                ? String(Int(value)) : String(format: "%.1f", value)
            return (sceneMagnitude(0) < 0 && value > 0 ? "+" : "") + readout + sceneUnit
        }
        let sign = sceneMagnitude(0) < 0 && sceneMagnitude(raw) > 0 ? "+" : ""
        return sign + String(format: "%.3g", sceneMagnitude(raw)) + (sceneUnit.isEmpty ? "" : " " + sceneUnit)
    }

    func sceneDelta(from base: UInt8, to target: UInt8) -> String {
        if sceneOff(base) || sceneOff(target) {
            return Self.signedSceneValue(Double(Int(target) - Int(base)), unit: "steps")
        }
        return Self.signedSceneValue(sceneMagnitude(target) - sceneMagnitude(base), unit: sceneUnit)
    }

    static func signedSceneValue(_ difference: Double, unit: String = "") -> String {
        let sign = difference > 0 ? "+" : difference < 0 ? "−" : ""
        let magnitude = unit.isEmpty && difference.rounded() == difference
            ? String(format: "%.0f", abs(difference)) : String(format: "%.3g", abs(difference))
        return sign + magnitude + (unit.isEmpty ? "" : " " + unit)
    }
}

struct LXRButtonStyle: ButtonStyle {
    var active = false
    var prominent = false
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: 10, weight: .semibold))
            .foregroundStyle(prominent ? LXRStyle.background : active ? LXRStyle.accent : LXRStyle.text)
            .padding(.horizontal, 11).padding(.vertical, 8)
            .background(prominent ? LXRStyle.accent : configuration.isPressed ? LXRStyle.line : LXRStyle.panel)
            .overlay(Rectangle().stroke(active || prominent ? LXRStyle.accent : LXRStyle.line, lineWidth: 1))
            .opacity(configuration.isPressed ? 0.8 : 1)
    }
}

struct LXRChannelMuteSolo: View {
    @ObservedObject var audio: DrumAudio
    let channel: Int
    var vertical = false
    var effect = false
    private let buttonGap: CGFloat = 4

    private var targetName: String {
        effect ? "FX \(["A", "B", "C"][channel])" : "Voice \(channel + 1)"
    }

    var body: some View {
        let layout = vertical ? AnyLayout(VStackLayout(spacing: buttonGap)) : AnyLayout(HStackLayout(spacing: buttonGap))
        layout {
            control("M", name: "Mute", active: effect ? audio.fxIsMuted(channel) : audio.channelIsMuted(channel),
                    color: LXRStyle.accent) {
                if effect { audio.toggleFxMute(channel) }
                else { audio.toggleMute(channel) }
            }
            control("S", name: "Solo", active: effect ? audio.fxIsSoloed(channel) : audio.channelIsSoloed(channel),
                    color: Color(.sRGB, red: 1, green: 0.79, blue: 0.27)) {
                if effect { audio.toggleFxSolo(channel) }
                else { audio.toggleSolo(channel) }
            }
        }
    }

    private func control(_ title: String, name: String, active: Bool, color: Color,
                         action: @escaping () -> Void) -> some View {
        let square = (LXRLayout.navigationTileHeight - buttonGap) / 2
        return Button(action: action) {
            Text(title)
                .font(.system(size: 10, weight: .semibold))
                .foregroundStyle(active ? LXRStyle.background : LXRStyle.text)
                .frame(width: vertical ? square : 23, height: vertical ? square : 19)
                .background(active ? color : LXRStyle.panel)
                .overlay(Rectangle().stroke(active ? color : LXRStyle.line, lineWidth: 1))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel("\(name) \(targetName)")
        .accessibilityAddTraits(active ? .isSelected : [])
        .help("\(name) \(targetName)")
    }
}

struct LXRPanel<Content: View>: View {
    let title: String
    var detail = ""
    var minimumHeight: CGFloat = 0
    var fillHeight = false
    var accented = true
    var dimmed = false
    var headingHeight: CGFloat = 29
    var headingFontSize: CGFloat = 10
    @ViewBuilder var content: Content
    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 6) {
                if accented {
                    Rectangle().fill(dimmed ? LXRStyle.line : LXRStyle.accent).frame(width: 4, height: 12)
                        .rotationEffect(.degrees(18)).accessibilityHidden(true)
                }
                Text(title).font(.system(size: headingFontSize, weight: .semibold)).tracking(0.7)
                    .foregroundStyle(dimmed ? LXRStyle.muted : LXRStyle.heading)
                Spacer(minLength: 0)
                Text(detail).font(.system(size: 9)).foregroundStyle(LXRStyle.muted).lineLimit(1)
            }.padding(.horizontal, 11).frame(height: headingHeight).background(LXRStyle.header)
            content.padding(8).frame(maxWidth: .infinity, alignment: .topLeading)
        }
        .frame(minHeight: minimumHeight, maxHeight: fillHeight ? .infinity : nil, alignment: .top)
        .background(LXRStyle.panel)
        .overlay(Rectangle().stroke(LXRStyle.line, lineWidth: 1))
    }
}

/// A flat, reusable continuous control. Binding carries raw firmware values;
/// offsets affect display only. Option-double-click opens bounded numeric entry.
@MainActor
private final class ParameterInteraction: ObservableObject {
    @Published var editing = false
    @Published var entered = ""
}

private struct LXRSceneMorphPositionsKey: EnvironmentKey {
    static let defaultValue: [Int: Double] = [:]
}

extension EnvironmentValues {
    var lxrSceneMorphPositions: [Int: Double] {
        get { self[LXRSceneMorphPositionsKey.self] }
        set { self[LXRSceneMorphPositionsKey.self] = newValue }
    }
}

struct LXRTrackInput: NSViewRepresentable {
    static let inset: CGFloat = 2
    static let verticalInset: CGFloat = 14

    struct VerticalTrack {
        let capFraction: Double
        let maximum: Double
    }

    let fraction: Double
    let focus: () -> Void
    let setFraction: (Double) -> Void
    let doubleClick: (Bool) -> Void
    var vertical: VerticalTrack? = nil
    @Environment(\.isEnabled) private var isEnabled

    func makeNSView(context: Context) -> Track { Track() }

    func updateNSView(_ view: Track, context: Context) {
        view.fraction = fraction
        view.focus = focus
        view.setFraction = setFraction
        view.doubleClick = doubleClick
        view.vertical = vertical
        view.isEnabled = isEnabled
    }

    final class Track: NSView {
        var fraction = 0.0
        var focus: (() -> Void)?
        var setFraction: ((Double) -> Void)?
        var doubleClick: ((Bool) -> Void)?
        var vertical: VerticalTrack?
        var isEnabled = true
        private var start: CGFloat = 0
        private var startFraction = 0.0
        private var capOffset = 0.0
        private var dragged = false

        private var inset: CGFloat { vertical == nil ? LXRTrackInput.inset : LXRTrackInput.verticalInset }
        private var length: CGFloat { max(1, (vertical == nil ? bounds.width : bounds.height) - 2 * inset) }

        override func hitTest(_ point: NSPoint) -> NSView? { isEnabled ? super.hitTest(point) : nil }
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

        private func coordinate(_ event: NSEvent) -> CGFloat {
            let point = convert(event.locationInWindow, from: nil)
            return vertical == nil ? point.x : point.y
        }

        override func mouseDown(with event: NSEvent) {
            focus?()
            start = coordinate(event)
            startFraction = fraction
            capOffset = 0
            if let vertical, abs(start - (inset + vertical.capFraction * length)) <= 13 {
                capOffset = startFraction - (start - inset) / length
            }
            dragged = false
        }

        override func mouseDragged(with event: NSEvent) {
            let position = coordinate(event)
            guard dragged || abs(position - start) >= 1 else { return }
            dragged = true
            if event.modifierFlags.contains(.shift) {
                let sensitivity = vertical.map { 1 / (5 * $0.maximum) } ?? (0.15 / length)
                setFraction?(startFraction + sensitivity * (position - start))
            } else {
                setFraction?((position - inset) / length + capOffset)
            }
        }

        override func mouseUp(with event: NSEvent) {
            guard !dragged else { return }
            if event.clickCount >= 2 {
                doubleClick?(event.modifierFlags.contains(.option))
            } else if !event.modifierFlags.contains(.shift) {
                setFraction?((coordinate(event) - inset) / length + capOffset)
            }
        }
    }
}

struct LXRHairline: View {
    let label: String
    @Binding var value: Double
    let range: ClosedRange<Double>
    var displayOffset = 0.0
    var displayScale = 1.0
    var delayMode: UInt32? = nil
    var effectiveDelayMs: Double? = nil
    var technoIndex: Int? = nil
    var modularHatIndex: Int? = nil
    var hatEQ: UInt32 = UInt32(MH_EQ_CONTINUOUS)
    var clapIndex: Int? = nil
    var referenceValue: Double? = nil
    var valueSuffix = ""
    var showsLabel = true
    var showsReadout = true
    var labelWidth: CGFloat = 108
    var valueWidth: CGFloat = 59
    var columnSpacing: CGFloat = 5
    var fontSize: CGFloat = 13
    var onReset: (() -> Void)? = nil
    var livePosition: Double? = nil
    var secondaryPosition: Double? = nil
    var step = 1.0
    var keyboardAdjustment = true
    var manualOverride = false
    @Environment(\.isEnabled) private var isEnabled
    @StateObject private var interaction = ParameterInteraction()
    @FocusState private var trackFocused: Bool
    @FocusState private var entryFocused: Bool
    private var canFocusTrack: Bool { keyboardAdjustment && isEnabled }
    private var bounded: Double {
        if let technoIndex {
            return Double(techno_kick_edit_value(UInt32(technoIndex), UInt32(clamping: Int(value))))
        }
        return min(range.upperBound, max(range.lowerBound, value))
    }
    private var displayPosition: Double {
        min(range.upperBound, max(range.lowerBound, livePosition ?? bounded))
    }
    private var center: Double? {
        guard display(range.lowerBound) < 0, display(range.upperBound) > 0 else { return nil }
        return referenceValue ?? rawValue(for: 0)
    }
    private func fraction(for raw: Double, center: Double?) -> Double {
        if let center {
            return raw <= center
                ? 0.5 * (raw - range.lowerBound) / (center - range.lowerBound)
                : 0.5 + 0.5 * (raw - center) / (range.upperBound - center)
        }
        return (raw - range.lowerBound) / max(1, range.upperBound - range.lowerBound)
    }
    private func value(at fraction: Double, center: Double?) -> Double {
        let t = min(1, max(0, fraction))
        if let center {
            return t <= 0.5
                ? range.lowerBound + 2 * t * (center - range.lowerBound)
                : center + 2 * (t - 0.5) * (range.upperBound - center)
        }
        return range.lowerBound + t * (range.upperBound - range.lowerBound)
    }
    private func display(_ raw: Double) -> Double {
        if let delayMode {
            let position = UInt32(clamping: Int(raw.rounded()))
            return Double(Delay_panelMs(delayMode, position, position)).rounded()
        }
        if technoIndex == Int(TK_TUNE.rawValue) && displayOffset == -64 || modularHatIndex == Int(MH_PITCH.rawValue) { return raw - 64 }
        if let clapIndex { return Double(acp_value(UInt32(clapIndex), UInt32(raw))) }
        if let modularHatIndex { return Double(modular_hat_value(UInt32(modularHatIndex), UInt32(raw))) }
        guard let technoIndex else { return raw * displayScale + displayOffset }
        return Double(techno_kick_value(UInt32(technoIndex), UInt32(raw)))
    }
    private func text(_ raw: Double) -> String {
#if FREAKIT_EURO_STANDARD
        if technoIndex == Int(ASB_SUB_DISPLAY) { return String(format: "%.1f", display(raw)) }
#endif
        if modularHatIndex == Int(MH_LOW_CUT.rawValue), hatEQ != UInt32(MH_EQ_CONTINUOUS) {
            let hz = modular_hat_cutoff(UInt32(raw), hatEQ)
            return hz == 0 ? "Off" : String(Int(hz.rounded()))
        }
        if let modularHatIndex, raw == range.upperBound,
           modularHatIndex == Int(MH_TONE.rawValue) { return "Off" }
        let value = display(raw)
        guard technoIndex == nil && modularHatIndex == nil && clapIndex == nil else {
            return String(format: abs(value) >= 1000 ? "%.0f" : "%.3g", value)
        }
        let readout = (displayScale == 1 && step == 1) || value.rounded() == value
            ? String(Int(value)) : String(format: "%.1f", value)
        return readout + valueSuffix
    }
    private var unit: String {
        if technoIndex == Int(TK_TUNE.rawValue) && displayOffset == -64 || modularHatIndex == Int(MH_PITCH.rawValue) { return "" }
        if delayMode != nil { return "ms" }
        if let clapIndex, let unit = acp_control(UInt32(clapIndex))?.pointee.unit { return String(cString: unit) }
        return technoIndex.flatMap { techno_kick_control(UInt32($0))?.pointee.unit }
            .map { String(cString: $0) } ?? modularHatIndex.flatMap { modular_hat_control(UInt32($0))?.pointee.unit }
            .map { String(cString: $0) } ?? ""
    }
    private var rangeText: String {
        let limits = "\(text(range.lowerBound))…\(text(range.upperBound))"
        return unit.isEmpty ? limits : "\(limits) \(unit)"
    }
    private var currentValueText: String {
        let value = effectiveDelayMs.map { String(Int($0.rounded())) } ?? text(displayPosition)
        let signed = display(range.lowerBound) < 0 && display(displayPosition) > 0 && !value.hasPrefix("+") ? "+" + value : value
        return unit.isEmpty || signed == "Off" ? signed : "\(signed) \(unit)"
    }
    private func set(_ next: Double) {
        let quantized = range.lowerBound + ((next - range.lowerBound) / step).rounded() * step
        value = min(range.upperBound, max(range.lowerBound, quantized))
    }
    private var parsed: Double? {
        if let modularHatIndex, modularHatIndex == Int(MH_TONE.rawValue),
           interaction.entered.lowercased() == "off" { return range.upperBound }
        guard let next = Double(interaction.entered.replacingOccurrences(of: "%", with: "")
            .trimmingCharacters(in: .whitespaces).replacingOccurrences(of: ",", with: ".")), next.isFinite,
              (display(range.lowerBound)...display(range.upperBound)).contains(next) else { return nil }
        return rawValue(for: next)
    }
    private func rawValue(for next: Double) -> Double? {
        if delayMode == nil && technoIndex == nil && modularHatIndex == nil && clapIndex == nil { return (next - displayOffset) / displayScale }
        return (Int(range.lowerBound)...Int(range.upperBound)).min {
            abs(display(Double($0)) - next) < abs(display(Double($1)) - next)
        }.map(Double.init)
    }
    private func enterValue() {
        interaction.entered = effectiveDelayMs.map { String(Int($0.rounded())) } ?? text(bounded)
        interaction.editing = true
    }
    private func doubleClick(option: Bool) {
        if let onReset, !option { onReset() }
        else { enterValue() }
    }
    private var track: some View {
        let center = center
        let position = fraction(for: displayPosition, center: center)
        return GeometryReader { geometry in
            let inset = LXRTrackInput.inset
            let width = max(1, geometry.size.width - 2 * inset)
            let x = inset + width * position
            let start = inset + (center == nil ? 0 : width / 2)
            Canvas { context, bounds in
                let y = bounds.height / 2
                func stroke(_ from: CGFloat, _ to: CGFloat, _ color: Color) {
                    var path = Path()
                    path.move(to: CGPoint(x: from, y: y))
                    path.addLine(to: CGPoint(x: to, y: y))
                    context.stroke(path, with: .color(color), lineWidth: 2)
                }
                stroke(inset, inset + width, LXRStyle.line)
                if start != x { stroke(start, x, manualOverride ? LXRStyle.manualOverride : LXRStyle.accent) }
                if let secondaryPosition, secondaryPosition != displayPosition {
                    let secondary = min(range.upperBound, max(range.lowerBound, secondaryPosition))
                    let mark = inset + width * fraction(for: secondary, center: center)
                    context.fill(Path(CGRect(x: mark - 0.65, y: y - 5, width: 1.3, height: 10)),
                                 with: .color(LXRStyle.accent))
                }
                context.fill(Path(CGRect(x: x - 0.65, y: y - 8, width: 1.3, height: 16)),
                             with: .color(manualOverride ? LXRStyle.manualOverride : LXRStyle.text))
            }
            .overlay {
                LXRTrackInput(fraction: fraction(for: bounded, center: center),
                              focus: { if canFocusTrack { trackFocused = true } },
                              setFraction: { set(value(at: $0, center: center)) },
                              doubleClick: doubleClick)
                    .accessibilityHidden(true)
            }
        }
        .frame(minWidth: 16)
    }
    var body: some View {
        HStack(spacing: columnSpacing) {
            if showsLabel {
                Text(label)
                    .frame(width: labelWidth, alignment: .leading)
            }
            track
            if showsReadout {
                Text(currentValueText)
                    .foregroundStyle(manualOverride ? LXRStyle.manualOverride : LXRStyle.text)
                    .monospacedDigit()
                    .frame(width: valueWidth, alignment: .trailing)
                    .contentShape(Rectangle())
                    .onTapGesture(count: 2) { doubleClick(option: NSEvent.modifierFlags.contains(.option)) }
            }
        }
        .frame(height: LXRLayout.parameterRow)
        .font(.system(size: fontSize, weight: .regular))
        .lineLimit(1)
        .foregroundStyle(LXRStyle.text)
        .help("\(label): \(rangeText). Click or drag to adjust. Use ← and → on a focused fader. " +
              "Hold Shift while dragging for fine adjustment. " +
              (onReset == nil ? "Double-click for numeric entry." : "Double-click to reset. Option-double-click for numeric entry."))
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label).accessibilityValue(currentValueText)
        .accessibilityAction { enterValue() }
        .accessibilityAction(named: Text("Reset to Default")) { onReset?() }
        .accessibilityAdjustableAction { direction in set(bounded + (direction == .increment ? step : -step)) }
        .focusable(canFocusTrack)
        .focused($trackFocused)
        .focusEffectDisabled()
        .onKeyPress(keys: [.leftArrow, .rightArrow, .home, .end]) { press in
            guard canFocusTrack else { return .ignored }
            switch press.key {
            case .leftArrow: set(bounded - step)
            case .rightArrow: set(bounded + step)
            case .home: set(range.lowerBound)
            case .end: set(range.upperBound)
            default: return .ignored
            }
            return .handled
        }
        .popover(isPresented: $interaction.editing) {
            VStack(alignment: .leading, spacing: 10) {
                Text(label).font(.headline)
                Text("Range: \(rangeText)").font(.caption).foregroundStyle(.secondary)
                TextField("Value", text: $interaction.entered).textFieldStyle(.roundedBorder).focused($entryFocused)
                    .onSubmit { if let parsed { set(parsed); interaction.editing = false } }
                HStack {
                    Button("Cancel") { interaction.editing = false }.keyboardShortcut(.cancelAction)
                    Spacer()
                    Button("Apply") { if let parsed { set(parsed); interaction.editing = false } }
                        .disabled(parsed == nil).keyboardShortcut(.defaultAction)
                }
            }.padding(16).frame(width: 220).onAppear { entryFocused = true }
        }
    }
}

private struct LXRPopupPresentation {
    static let rowHeight: CGFloat = 27
    let anchor: Anchor<CGRect>
    let height: CGFloat
    var minimumWidth: CGFloat = 160
    let menu: AnyView
    let dismiss: () -> Void
}

private struct LXRPopupPreference: PreferenceKey {
    static var defaultValue: LXRPopupPresentation? { nil }

    static func reduce(value: inout LXRPopupPresentation?, nextValue: () -> LXRPopupPresentation?) {
        value = nextValue() ?? value
    }
}

struct LXRPopupLayer: ViewModifier {
    func body(content: Content) -> some View {
        // Keep the popup within the editor, including when a DAW owns its window.
        content.overlayPreferenceValue(LXRPopupPreference.self) { popup in
            if let popup {
                GeometryReader { geometry in
                    let anchor = geometry[popup.anchor]
                    let width = min(max(anchor.width, popup.minimumWidth), geometry.size.width)
                    let desiredHeight = min(popup.height, 320)
                    let below = max(0, geometry.size.height - anchor.maxY)
                    let above = max(0, anchor.minY)
                    let opensBelow = below >= desiredHeight || below >= above
                    let height = min(desiredHeight, opensBelow ? below : above)
                    let x = min(max(anchor.minX, 0), geometry.size.width - width)
                    let y = opensBelow ? anchor.maxY : anchor.minY - height

                    ZStack(alignment: .topLeading) {
                        Color.clear
                            .contentShape(Rectangle())
                            .onTapGesture(perform: popup.dismiss)
                            .accessibilityHidden(true)
                        popup.menu
                            .frame(width: width, height: height)
                            .background(Color(white: 0.16))
                            .overlay(Rectangle().strokeBorder(LXRStyle.line, lineWidth: 1).allowsHitTesting(false))
                            .shadow(color: .black.opacity(0.35), radius: 5, y: 3)
                            .offset(x: x, y: y)
                    }
                }
                .onExitCommand(perform: popup.dismiss)
            }
        }
    }
}

struct LXRPopup<Value: Hashable>: View {
    let label: String
    let items: [(Value,String)]
    @Binding var selection: Value
    var placeholder: String? = nil
    var onReset: (() -> Void)? = nil
    var compactTitle: String? = nil
    var menuMinimumWidth: CGFloat? = nil
    var prepare: (() -> Bool)? = nil
    var preview: ((Value, Bool) -> Void)? = nil
    var stopPreview: (() -> Void)? = nil
    @StateObject private var popupState = ParameterInteraction()
    var body: some View {
        Button {
            if popupState.editing || prepare?() != false { popupState.editing.toggle() }
        } label: {
            GeometryReader { geometry in
                ZStack {
                    Text(compactTitle ?? items.first(where: { $0.0 == selection })?.1 ?? placeholder ?? "Original: \(String(describing: selection))")
                        .lineLimit(1).frame(width: geometry.size.width, height: 25)
                    HStack {
                        Image(systemName: popupState.editing ? "chevron.up" : "chevron.down")
                            .font(.system(size: 8,weight: .medium))
                            .foregroundStyle(LXRStyle.muted)
                        Spacer(minLength: 0)
                    }.padding(.leading,7)
                }
                .frame(width: geometry.size.width, height: 25)
                .background(LXRStyle.background)
                .contentShape(Rectangle())
            }
        }
        .buttonStyle(.plain)
        .highPriorityGesture(TapGesture(count: 2).exclusively(before: TapGesture()).onEnded { tap in
            switch tap {
            case .first:
                popupState.editing = false
                onReset?()
            case .second:
                popupState.editing.toggle()
            }
        }, including: onReset == nil ? .none : .all)
        .frame(maxWidth: .infinity).frame(height: 25)
        .overlay(Rectangle().strokeBorder(LXRStyle.line,lineWidth: 1).allowsHitTesting(false))
        .accessibilityLabel(label)
        .anchorPreference(key: LXRPopupPreference.self, value: .bounds) { anchor in
            guard popupState.editing, !items.isEmpty else { return nil }
            let height = CGFloat(items.count) * LXRPopupPresentation.rowHeight + 2
            return LXRPopupPresentation(anchor: anchor, height: height, minimumWidth: menuMinimumWidth ?? 160, menu: AnyView(menu)) {
                popupState.editing = false
            }
        }
    }

    @ViewBuilder private var menu: some View {
        if preview != nil {
            ScrollViewReader { reader in
                menuRows.onAppear { scrollToSelection(reader) }
                    .onDisappear { stopPreview?() }
            }
        } else {
            menuRows
        }
    }

    private func scrollToSelection(_ reader: ScrollViewProxy) {
        if let index = items.firstIndex(where: { $0.0 == selection }) { reader.scrollTo(index, anchor: .center) }
    }

    private var menuRows: some View {
        ScrollView {
            VStack(spacing: 0) {
                ForEach(items.indices, id: \.self) { index in
                    let item = items[index]
                    let selected = item.0 == selection
                    Button {
                        popupState.editing = false
                        stopPreview?()
                        selection = item.0
                    } label: {
                        Text(item.1)
                            .font(.system(size: 12, weight: selected ? .semibold : .regular))
                            .foregroundStyle(selected ? LXRStyle.text : LXRStyle.muted)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 10)
                            .frame(height: LXRPopupPresentation.rowHeight)
                            .background(selected ? Color(white: 0.36) : Color.clear)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .onHover { inside in preview?(item.0, inside) }
                    .accessibilityAddTraits(selected ? .isSelected : [])
                }
            }
        }
    }
}

// AppKit provides cascading menus, keyboard navigation and scrolling for 128 slots.
// Read a project's files only when its submenu opens.
struct ProjectKitMenu: NSViewRepresentable {
    let audio: DrumAudio
    let title: String

    final class Button: NSButton, NSMenuDelegate {
        weak var audio: DrumAudio?
        private var projects: [ObjectIdentifier: StoredProject] = [:]
        private var actions: [ObjectIdentifier: () -> Void] = [:]

        @discardableResult
        private func command(_ title: String, in menu: NSMenu, action: @escaping () -> Void) -> NSMenuItem {
            let item = menu.addItem(withTitle: title, action: #selector(selectItem(_:)), keyEquivalent: "")
            item.target = self
            actions[ObjectIdentifier(item)] = action
            return item
        }

        @objc private func selectItem(_ item: NSMenuItem) {
            guard let action = actions[ObjectIdentifier(item)] else { return }
            Task { @MainActor in action() }
        }

        func projectMenu() -> NSMenu {
            projects.removeAll()
            actions.removeAll()
            let menu = NSMenu()
            guard let audio else { return menu }
            for project in audio.localProjects {
                let item = menu.addItem(withTitle: project.name, action: nil, keyEquivalent: "")
                item.state = audio.kitFolder?.project == project ? .on : .off
                let kits = NSMenu(title: project.name)
                projects[ObjectIdentifier(kits)] = project
                kits.delegate = self
                item.submenu = kits
            }
            command("New Local Project…", in: menu, action: audio.newProject)
            command("Open External Project…", in: menu, action: audio.openKitFolder)
            return menu
        }

        func menuNeedsUpdate(_ menu: NSMenu) {
            guard menu.numberOfItems == 0, let audio, let project = projects[ObjectIdentifier(menu)] else { return }
            do {
                let folder = try audio.localFolder(project)
                for kit in folder.entries {
                    let item = command(kit.shortTitle, in: menu) { audio.chooseKit(kit, in: folder) }
                    item.state = audio.folderSelection == kit.url ? .on : .off
                }
                if folder.entries.isEmpty {
                    command("New FREAKIT Kit", in: menu) { audio.startKit(in: folder, original: false) }
                    command("New LXR Original Kit", in: menu) { audio.startKit(in: folder, original: true) }
                }
            } catch {
                command("Check Project…", in: menu) { audio.openLocalProject(project) }
            }
        }

        @objc func showProjects() {
            guard let audio, !audio.editingScene else { return }
            audio.browsingKits = nil
            try? audio.reloadProjects()
            let menu = projectMenu()
            menu.minimumWidth = bounds.width
            menu.popUp(positioning: nil, at: NSPoint(x: 0, y: isFlipped ? bounds.maxY : 0), in: self)
            actions.removeAll()
            projects.removeAll()
        }
    }

    func makeNSView(context: Context) -> Button {
        let button = Button()
        button.title = ""
        button.isBordered = false
        button.target = button
        button.action = #selector(Button.showProjects)
        return button
    }

    func updateNSView(_ button: Button, context: Context) {
        button.audio = audio
        button.isEnabled = context.environment.isEnabled
        button.setAccessibilityLabel(title)
    }
}

struct KitSelector: View {
    @ObservedObject var audio: DrumAudio
    @FocusState private var focused: Bool
    var body: some View {
        let prefix = audio.currentFile?.slot.map { String(format: "%03d · ", $0) } ?? ""
        Button(action: audio.browseCurrentKits) {
            HStack(spacing: 4) {
                Image(systemName: "chevron.down").font(.system(size: 8))
                Text(prefix + audio.kitName + (audio.dirty ? " *" : "")).lineLimit(1)
                    .frame(maxWidth: .infinity)
            }.padding(.horizontal, 7).frame(height: 29)
                .background(LXRStyle.background).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(audio.currentFile?.url.lastPathComponent ?? "Browse kits")
        .contextMenu {
            Button("Rename…", action: audio.renameKit)
            Button("Revert Changes", action: audio.revertKit)
                .disabled(!audio.dirty || audio.currentFile == nil || audio.kitOffline)
        }
        .focusable().focused($focused).focusEffectDisabled()
        .overlay(Rectangle().strokeBorder(focused ? LXRStyle.accent : LXRStyle.line).allowsHitTesting(false))
        .onAppear { focused = true }
        .onChange(of: audio.browsingKits == nil) { _, closed in if closed { focused = true } }
        .onKeyPress(keys: [.upArrow, .downArrow, .leftArrow, .rightArrow], phases: [.down, .repeat]) { press in
            guard audio.browsingKits == nil, !audio.kitOffline else { return .ignored }
            let delta = press.key == .upArrow || press.key == .leftArrow ? -1 : 1
            audio.selectFolderKit(audio.kitFolder?.neighbor(of: audio.folderSelection, offset: delta))
            return .handled
        }
        .anchorPreference(key: LXRPopupPreference.self, value: .bounds) { anchor in
            guard let folder = audio.browsingKits else { return nil }
            return LXRPopupPresentation(anchor: anchor, height: 314, minimumWidth: 340,
                menu: AnyView(KitBrowser(audio: audio, folder: folder).id(folder.source))) {
                    audio.browsingKits = nil
                }
        }
    }
}

private struct KitBrowser: View {
    @ObservedObject var audio: DrumAudio
    let folder: KitFolder
    private final class Filter: ObservableObject { @Published var text = "" }
    @StateObject private var filter = Filter()
    @FocusState private var searching: Bool

    private func act(_ action: @escaping () -> Void) {
        audio.browsingKits = nil
        Task { @MainActor in action() }
    }

    var body: some View {
        let search = filter.text
        let items = search.isEmpty ? folder.entries : folder.entries.filter { $0.shortTitle.localizedCaseInsensitiveContains(search) }
        VStack(alignment: .leading, spacing: 8) {
            Text((folder.local ? "Local · " : "External · ") + folder.projectTitle).font(.headline).lineLimit(1).help(folder.source.path)
            TextField("Search kits…", text: $filter.text)
                .focused($searching).onAppear { searching = true }
                .onSubmit { if let first = items.first { act { audio.chooseKit(first, in: folder) } } }
            if items.isEmpty {
                Text(folder.entries.isEmpty ? "No saved kits here yet." : "No matching kits.")
                    .foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                ScrollViewReader { reader in
                    ScrollView {
                        LazyVStack(spacing: 0) {
                            ForEach(items, id: \.url) { item in
                                let selected = item.url == audio.currentFile?.url
                                Button { act { audio.chooseKit(item, in: folder) } } label: {
                                    HStack {
                                        Text(item.shortTitle).lineLimit(1)
                                        Spacer()
                                        Text(KitFile.nativeStock(item.data) == nil ? "FREAKIT" : "LXR ORIGINAL")
                                            .font(.caption2).foregroundStyle(.secondary)
                                    }
                                    .padding(.horizontal, 7).frame(height: 26)
                                    .background(selected ? LXRStyle.accent.opacity(0.25) : Color.clear)
                                    .contentShape(Rectangle())
                                }.buttonStyle(.plain).help(item.title)
                            }
                        }
                    }.onAppear { if let url = audio.folderSelection { reader.scrollTo(url, anchor: .center) } }
                }
            }
            if let slot = folder.conflicts.keys.min() {
                Text(String(format: "Slot %03d conflict · Open Library Manager", slot)).foregroundStyle(.orange)
            }
            if folder.skipped > 0 { Text("Skipped \(folder.skipped) unsupported files").foregroundStyle(.orange) }
        }.padding(12)
    }
}

enum LXRMenuEntry {
    case command(String, disabled: Bool = false, shortcut: KeyboardShortcut? = nil, action: () -> Void)
    case divider

    fileprivate var height: CGFloat {
        switch self {
        case .command: LXRPopupPresentation.rowHeight
        case .divider: 7
        }
    }
}

struct LXRCommandMenu: View {
    let title: String
    let entries: [LXRMenuEntry]
    let inEditor: Bool
    var sourceColor: Color? = nil
    @StateObject private var popupState = ParameterInteraction()

    var body: some View {
        if inEditor {
            Button { popupState.editing.toggle() } label: {
                HStack(spacing: 8) {
                    if let sourceColor {
                        Text(title).lineLimit(1).truncationMode(.tail).foregroundStyle(sourceColor)
                        Spacer(minLength: 0)
                    } else { Text(title) }
                    Image(systemName: popupState.editing ? "chevron.up" : "chevron.down")
                        .font(.system(size: 8, weight: .medium))
                }
            }
            .buttonStyle(LXRButtonStyle(active: popupState.editing))
            .accessibilityLabel(title)
            .anchorPreference(key: LXRPopupPreference.self, value: .bounds) { anchor in
                guard popupState.editing else { return nil }
                let height = entries.reduce(CGFloat(2)) { $0 + $1.height }
                return LXRPopupPresentation(anchor: anchor, height: height, minimumWidth: 238,
                                            menu: AnyView(menu)) { popupState.editing = false }
            }
        } else {
            Menu(title) {
                ForEach(entries.indices, id: \.self) { index in
                    switch entries[index] {
                    case let .command(title, disabled, shortcut, action):
                        Button(title, action: action).disabled(disabled).keyboardShortcut(shortcut)
                    case .divider:
                        Divider()
                    }
                }
            }
            .menuStyle(.borderedButton).fixedSize()
        }
    }

    private var menu: some View {
        ScrollView {
            VStack(spacing: 0) {
                ForEach(entries.indices, id: \.self) { index in
                    let entry = entries[index]
                    switch entry {
                    case let .command(title, disabled, shortcut, action):
                        Button {
                            popupState.editing = false
                            Task { @MainActor in action() }
                        } label: {
                            Text(title)
                                .font(.system(size: 12))
                                .foregroundStyle(disabled ? LXRStyle.muted.opacity(0.64) : LXRStyle.text)
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .padding(.horizontal, 10)
                                .frame(height: entry.height)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .disabled(disabled)
                        .keyboardShortcut(shortcut)
                    case .divider:
                        Rectangle().fill(LXRStyle.line)
                            .frame(height: 1).padding(.horizontal, 8)
                            .frame(height: entry.height)
                            .accessibilityHidden(true)
                    }
                }
            }
        }
    }
}

struct LXRParameterControl: View {
    @ObservedObject var audio: DrumAudio
    @Environment(\.lxrSceneMorphPositions) private var morphPositions
    let parameter: SoundParameter
    var showsLabel = true
    var labelWidth: CGFloat = 108
    var valueWidth: CGFloat = 59
    var columnSpacing: CGFloat = 5
    var fontSize: CGFloat = 13
    var body: some View {
        Group {
            if let stock = audio.stockKit, let native = stock.editorParameter(parameter.id, label: parameter.label) {
                control(for: native)
            } else {
                control(for: parameter)
            }
        }
            .lockedForStock(audio.stockKit != nil && StockKit.editorControls[parameter.id] == nil)
            .disabled(audio.editingScene && !audio.canEditSceneParameter(parameter.id))
            .overlay {
                if audio.isSceneTarget(parameter.id) {
                    Rectangle().strokeBorder(LXRStyle.accent, lineWidth: 1).allowsHitTesting(false)
                }
            }
            .contextMenu {
                Button("Reset to Default") { audio.resetParameter(parameter) }
                if audio.isSceneTarget(parameter.id) {
                    Button("Remove Scene Target") { audio.removeSceneTarget(parameter.id) }
                }
                if audio.plugin != nil, !audio.editingScene, audio.stockKit == nil {
                    if let name = audio.automationName(parameter) {
                        Text(name)
                    } else {
                        Button("Assign Automation Slot") { audio.assignAutomation(parameter) }
                    }
                }
            }
    }
    @ViewBuilder private func control(for parameter: SoundParameter) -> some View {
        let raw = audio.controlValue(parameter.id)
        if parameter.options.isEmpty {
            let minimum = parameter.technoIndex.flatMap { techno_kick_control(UInt32($0))?.pointee.minimum }.map(Int.init) ?? parameter.minimum
            let signedFilter = lxr_mac_filter_env_offset(Int32(parameter.id)) != 0
            let label = switch parameter.label {
            case "Cutoff Offset": "Offset"
            case "Sample rate": LXRLayout.sampleRateLabel
            default: parameter.label
            }
            LXRHairline(label: label, value: audio.binding(parameter),
                    range: Double(minimum)...Double(parameter.maximum),
                    displayOffset: Double(parameter.displayOffset), displayScale: parameter.displayScale,
                    delayMode: parameter.delayModeID.map { UInt32(audio.controlValue($0).rounded()) },
                    effectiveDelayMs: audio.delayValues(parameter)?.ms,
                    technoIndex: parameter.technoIndex,
                    modularHatIndex: parameter.modularHatIndex, hatEQ: parameter.hatEQ, clapIndex: parameter.clapIndex,
                    referenceValue: parameter.displayCenter.map(Double.init)
                        ?? (signedFilter ? 100 : nil),
                    valueSuffix: parameter.displaysPercentValue && !signedFilter ? "%" : "",
                    showsLabel: showsLabel, labelWidth: labelWidth, valueWidth: valueWidth,
                    columnSpacing: columnSpacing, fontSize: fontSize,
                    onReset: { audio.resetParameter(parameter) },
                    livePosition: parameter.delayModeID == nil ? morphPositions[parameter.id] : nil,
                    manualOverride: audio.isManuallyOverridden(parameter.id) ||
                        (parameter.delayModeID != nil && audio.isManuallyOverridden(parameter.id + 1)))
        } else {
            VStack(alignment: .leading, spacing: 4) {
                if showsLabel {
                    Text(parameter.label.uppercased()).font(.system(size: 9)).foregroundStyle(LXRStyle.muted)
                }
                let items = parameter.options.indices.map {
                    (parameter.optionValues?[$0] ?? $0, parameter.options[$0].trimmingCharacters(in: .whitespaces))
                }.filter { audio.stockKit != nil || $0.0 == Int(raw) || audio.outputAllowed(parameter.id, $0.0) }
                LXRPopup(label: parameter.label, items: items,
                    selection: Binding(get: {
                        audio.stockKit != nil || items.contains { $0.0 == Int(raw) } ? Int(raw) : (items.first?.0 ?? 0)
                    }, set: { audio.binding(parameter).wrappedValue = Double($0) }),
                    onReset: { audio.resetParameter(parameter) })
                    .help("\(parameter.label): 0…\(parameter.maximum) · Firmware options")
            }.frame(minWidth: 90, maxWidth: .infinity)
        }
    }
}

/// Parameter-linked shape displays, not measured audio or a fabricated ADSR.
// Time is in milliseconds for AV and envelope ticks for SlopeEg2.
// Both hi-hat articulations share a time axis.
struct AEGTrace {
    let end: Double
    let markers: [Double]
    let level: (Double) -> Double

    static func smooth(_ value: Double) -> Double {
        let x = min(1, max(0, value))
        return x*x*x*(10+x*(-15+6*x))
    }

    static func kick(decay: Double, curve: Double) -> Self {
        // TechnoKickCore::envelope. Attack controls the separate click level.
        let blend = smooth(curve < 1 ? (1-curve)*2 : curve-1)
        let fade = min(12, max(3, decay * 0.025))
        return Self(end: decay, markers: [0.65, 1, 2, 4, decay-fade]) { ms in
            let x = ms / decay
            let natural = exp(-6.907755279*x)
            let shaped = curve < 1 ? 0.92*exp(-18*x) + 0.08*exp(-2.8*x) : smooth((1-x)/0.22)
            return (natural + (shaped-natural)*blend) * -expm1(-ms/0.65) * smooth((decay-ms)/fade)
        }
    }

    static func hat(hold: Double, decay: Double, openDecay: Double, pitch: Double, source: Int) -> [Self] {
        // ModularHat.cpp uses a source-relative Hold on note 46 and a linear tail.
        let sample = (source == 0 ? 30720.0 : 22806.0) / 44.1 / exp2(pitch/12)
        let amount = hold/500
        func trace(_ body: Double, _ tail: Double) -> Self {
            let fade = max(0.5, tail)
            let end = min(sample, body+fade)
            return Self(end: end, markers: [min(body,end), end]) { ms in
                ms >= end ? 0 : min(1, (body+fade-ms)/fade)
            }
        }
        return [trace(hold, decay), trace(sample*7.2*amount/(1+6.2*amount), openDecay > 0 ? openDecay : decay)]
    }

    static func stock(attack: Double, decay: Double, slope: Double, repeats: Int) -> Self {
        func ticks(_ raw: Double, _ k: Double) -> Double {
            let x = raw/127
            return 1 / min(1, 2*(1-x)/(1+k*x))
        }
        let amount = (slope/127-0.5)*1.999
        let k = 2*amount/(1-amount), inverse = -2*amount/(1+amount)
        func shape(_ x: Double, _ k: Double) -> Double { (1+k)*x/(1+k*x) }
        // A zero increment at 127 holds the current stage.
        if attack == 127 { return Self(end: 1, markers: []) { _ in repeats > 0 ? 1 : 0 } }
        let a = ticks(attack,198), d = ticks(decay,1998)
        let cycle = ceil(a) + 1
        let start = repeats == 0 ? ceil(a) : Double(repeats)*cycle
        var markers = [start]
        for i in 1..<(repeats+1) {
            let edge = Double(i)*cycle
            markers += [edge-1,edge]
        }
        return Self(end: start + (d.isFinite ? d : max(100,start)), markers: markers) { time in
            if time >= start { return shape(max(0,1-(time-start)/d),k) }
            if repeats == 0 { return shape(min(1,time/a),inverse) }
            return shape(max(0,1-time.truncatingRemainder(dividingBy: cycle)/a),k)
        }
    }

    // Clap/snare combine several sources. Show the main decay and output gate.
    static func percussion(decay: Double, hold: Double, depth: Double, spacing: Double,
                           accent: Double, room: Double, body: Double) -> Self {
        let delay = spacing*2.4624
        let tail = decay * (spacing > 0 ? 1 + 0.45*min(0,room) : 0.65 + 0.98*max(0,body))
        let roomTail = room > 0 ? min(decay*4,1050) : 0
        let target = accent < 0 ? [1.48,0.15,0.27] : [0.45,0.75,1.18]
        let levels = zip([0.84,0.69,1.0],target).map { $0 + ($1-$0)*abs(accent) }
        return Self(end: max(tail,roomTail)+delay, markers: [spacing,2*spacing,delay,max(0,hold-2),hold]) { ms in
            let gate = 1-depth*(1-min(1,max(0,(hold-ms)/2)))
            if ms < delay {
                let hit = min(2, Int(ms/spacing))
                return gate*levels[hit]*exp(-4*(ms/spacing-Double(hit)))
            }
            let t = -6.907755279*(ms-delay)
            let ambience = roomTail > 0 ? room*0.24*exp(t/roomTail) : 0
            return gate*(exp(t/max(1,tail))+ambience)
        }
    }
}

struct LXRShape: View {
    enum Kind { case envelope, sample, adsr, lfo }
    let kind: Kind
    var attack = 0.0
    var decay = 0.0
    var sustain = 0.0
    var release = 0.0
    var traces = [AEGTrace]()
    var padding = 0.0
    var hint = "Amplitude envelope · normalized time"
    var waveform = 0
    var phase = 0.0
    var body: some View {
        Canvas { context, bounds in
            let w = bounds.width-12, h = bounds.height-12
            var grid = Path()
            for x in [0.0,0.5,1.0] { grid.move(to: CGPoint(x: 6+x*w,y: 6)); grid.addLine(to: CGPoint(x: 6+x*w,y: h+6)) }
            grid.move(to: CGPoint(x: 6,y: h+6)); grid.addLine(to: CGPoint(x: w+6,y: h+6))
            context.stroke(grid, with: .color(LXRStyle.line.opacity(0.55)), lineWidth: 0.5)
            if kind == .envelope {
                let span = max(1, (traces.map(\.end).max() ?? 1) + padding)
                for index in traces.indices.reversed() {
                    let trace = traces[index]
                    var path = Path()
                    // Include exact edges so even the shortest attack or repeat reaches its peak.
                    let times = (0...300).map { span*Double($0)/300 } + trace.markers.filter { $0 <= span }
                    for time in times.sorted() {
                        let y = min(1,max(0,trace.level(time)))
                        let point = CGPoint(x: 6+w*time/span, y: 6+h*(1-y))
                        if path.isEmpty { path.move(to: point) } else { path.addLine(to: point) }
                    }
                    let open = index == 1
                    context.stroke(path, with: .color(LXRStyle.accent.opacity(open ? 0.75 : 1)),
                                   style: StrokeStyle(lineWidth: open ? 1.3 : 1.7, lineJoin: .round, dash: open ? [4,2] : []))
                }
                return
            }
#if FREAKIT_EURO_STANDARD
            let level = Double(techno_kick_value(UInt32(ASB_SUSTAIN_DISPLAY), UInt32(sustain))) / 100
            let rise = Double(techno_kick_value(UInt32(ASB_ATTACK_DISPLAY), UInt32(attack)))
            let fall = Double(techno_kick_value(TK_DECAY.rawValue, UInt32(decay)))
            let tail = Double(techno_kick_value(TK_RELEASE.rawValue, UInt32(release)))
#endif
            let edges = av_sample_edges(UInt32(attack), UInt32(decay), 1)
            var path = Path()
            for i in 0...300 {
                let t = Double(i)/300
                let y: Double
                switch kind {
                case .sample:
                    y = Double(av_sample_level(edges, Float(t), Float(1-t)))
                case .adsr:
#if FREAKIT_EURO_STANDARD
                    let time = t * (rise + fall + 200 + tail)
                    if time < rise { y = AEGTrace.smooth(time/rise) }
                    else if time < rise + fall { y = 1 - (1-level)*(time-rise)/fall }
                    else if time < rise + fall + 200 { y = level }
                    else { y = level*max(0, 1-(time-rise-fall-200)/max(1,tail)) }
#else
                    y = 0
#endif
                case .envelope: return
                case .lfo:
                    let cycles = t*2+min(127,max(0,phase))/127
                    let p = cycles.truncatingRemainder(dividingBy: 1)
                    switch waveform {
                    case 0: y = (1-cos(p*2*Double.pi))/2
                    case 1: y = 1-abs(p*2-1)
                    case 2: y = p
                    case 3: y = 1-p
                    case 4: y = p > 0.5 ? 1 : 0
                    case 5: y = [0.25,0.8,0.45,0.95][Int(cycles)]
                    case 6: y = p*p*p
                    default: y = pow(1-p,3)
                    }
                }
                let point = CGPoint(x: 6+t*w,y: 6+(1-max(0,min(1,y)))*h)
                if i == 0 { path.move(to: point) } else { path.addLine(to: point) }
            }
            context.stroke(path, with: .color(LXRStyle.accent), style: StrokeStyle(lineWidth: 1.7, lineJoin: .round))
        }
        .frame(height: LXRLayout.voiceSelectorHeight)
        .accessibilityLabel(kind != .lfo ? "Amplitude Envelope Shape" : "LFO Shape")
        .help(kind == .sample ? "Attack fades in from Start. Lower Decay for a longer fade to End. At 127 the original tail plays." : kind == .adsr ? "ADSR envelope with an illustrative 200 ms sustain stage." : kind == .envelope ? hint : "Two normalized LFO cycles. Random waveforms are shown for illustration.")
    }
}
