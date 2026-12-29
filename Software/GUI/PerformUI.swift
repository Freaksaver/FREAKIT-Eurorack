import SwiftUI

@MainActor
private final class PerformPresentation: ObservableObject {
    static let defaultRandomAmount = 30.0
    @Published var showKitMorph = false
    @Published var randomAmount = PerformPresentation.defaultRandomAmount
    @Published var randomType = 0
    @Published var randomLock = 0
    @Published var restoreTarget = 6
    @Published var randomStatus = ""
}

struct PerformView: View {
    @ObservedObject var audio: DrumAudio
    @StateObject private var presentation = PerformPresentation()
    @Environment(\.lxrSceneMorphPositions) private var morphPositions


    private let gap: CGFloat = 6
    private let inset: CGFloat = 8

    var body: some View {
        GeometryReader { geometry in
            let width = max(0, geometry.size.width - 2 * inset)
            let height = max(0, geometry.size.height - 2 * inset)
            let leftWidth = max(0, (width - gap) * (468.0 / 1410.0))
            let rightWidth = max(0, width - gap - leftWidth)
            let scenesHeight: CGFloat = 106
            let controlsHeight: CGFloat = audio.performanceConfig.source == 0 ? 144 : 168
            let rows = audio.sceneParameterRows(displayedScene)
            let targetsHeight = max(0, height - scenesHeight - controlsHeight - 2 * gap)

            VStack(spacing: gap) {
                sceneSelector(height: scenesHeight)
                HStack(spacing: gap) {
                    crossfader(height: controlsHeight).frame(width: leftWidth)
                    masterFX(height: controlsHeight).frame(width: rightWidth)
                }
                HStack(spacing: gap) {
                    randomizer(height: targetsHeight).frame(width: leftWidth)
                    sceneMacro(rows: rows, width: rightWidth, height: targetsHeight).frame(width: rightWidth)
                }
            }
            .padding(inset)
        }
        .disabled(!audio.storageReady)

    }

    private var displayedScene: Int { audio.editingScene ? audio.activeScene : (audio.pendingScene ?? audio.activeScene) }

    private func panel<Actions: View, Content: View>(
        _ title: String, detail: String = "", height: CGFloat,
        @ViewBuilder actions: () -> Actions, @ViewBuilder content: () -> Content
    ) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 8) {
                Rectangle().fill(LXRStyle.accent).frame(width: 4, height: 12)
                    .rotationEffect(.degrees(18)).accessibilityHidden(true)
                Text(title)
                    .font(.system(size: 11, weight: .semibold)).tracking(0.65)
                    .foregroundStyle(LXRStyle.heading)
                    .fixedSize(horizontal: true, vertical: false)
                Spacer(minLength: 4)
                if !detail.isEmpty {
                    Text(detail).font(.system(size: 11))
                        .foregroundStyle(LXRStyle.muted).lineLimit(1)
                }
                actions()
            }
            .padding(.horizontal, 10).frame(height: 34)
            .background(LXRStyle.header)
            content()
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
                .padding(.horizontal, 10)
        }
        .frame(height: height, alignment: .top)
        .background(LXRStyle.panel)
        .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
    }

    private func sceneSelector(height: CGFloat) -> some View {
        panel("PERFORMANCE SCENES", detail: "KIT \(audio.slot) · \(audio.kitName)", height: height) {
            if audio.editingScene {
                Button("CLEAR SCENE", action: audio.clearDraft).buttonStyle(LXRButtonStyle())
            }
            sceneManager
        } content: {
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: gap) {
                    ForEach(SceneBank.slots, id: \.self) { scenePad($0) }
                }
                .disabled(audio.editingScene)
                if let pending = audio.pendingScene {
                    Text("Scene \(pending + 1) queued · return Morph to 0%")
                        .foregroundStyle(LXRStyle.accent)
                } else if !audio.sceneNotice.isEmpty {
                    Text(audio.sceneNotice).foregroundStyle(LXRStyle.muted)
                        .lineLimit(1).help(audio.sceneNotice)
                }
            }
            .padding(.top, 8)
        }
    }

    private func scenePad(_ index: Int) -> some View {
        let active = audio.activeScene == index
        let pending = audio.pendingScene == index
        let title = audio.sceneTitle(index)
        let count = audio.sceneBank.scenes[index].count
        let targets = count == 0 ? "No targets" : count == 1 ? "1 target" : "\(count) targets"
        return Button { audio.selectScene(index) } label: {
            HStack(spacing: 8) {
                Text(String(format: "%02d", index + 1))
                    .font(.system(size: 19, weight: .medium)).monospacedDigit()
                    .foregroundStyle(active || pending ? LXRStyle.accent : LXRStyle.muted)
                VStack(alignment: .leading, spacing: 4) {
                    Text(title).font(.system(size: 13, weight: .medium)).lineLimit(1)
                    Text(targets).font(.system(size: 10)).foregroundStyle(LXRStyle.muted)
                }
                Spacer(minLength: 0)
                if pending {
                    Image(systemName: "clock").foregroundStyle(LXRStyle.accent).accessibilityHidden(true)
                }
            }
            .padding(.horizontal, 9)
            .frame(maxWidth: .infinity, minHeight: 46, alignment: .leading)
            .background(active ? LXRStyle.accent.opacity(0.12) : LXRStyle.background)
            .overlay(Rectangle().strokeBorder(active || pending ? LXRStyle.accent : LXRStyle.line,
                                               style: StrokeStyle(lineWidth: 1, dash: pending ? [4, 3] : [])))
            .overlay(alignment: .bottom) {
                if active { Rectangle().fill(LXRStyle.accent).frame(height: 3) }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel("Scene \(index + 1), \(title), \(targets)")
        .accessibilityAddTraits(active ? .isSelected : [])
        .accessibilityHint(pending ? "Waiting for Morph to return to 0%" : "")
        .help(title)
    }

    private func config<Value>(_ key: WritableKeyPath<PerformanceConfig, Value>) -> Binding<Value> {
        Binding(get: { audio.performanceConfig[keyPath: key] }, set: { value in
            var next = audio.performanceConfig
            next[keyPath: key] = value
            audio.updatePerformanceConfig(next)
        })
    }

    private func field<Content: View>(_ label: String, @ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(label).font(.system(size: 11, weight: .medium)).foregroundStyle(LXRStyle.muted)
            content()
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func crossfader(height: CGFloat) -> some View {
        let percent = audio.morphAmount.rounded() == audio.morphAmount
            ? "\(Int(audio.morphAmount))%" : String(format: "%.1f%%", audio.morphAmount)
        return panel("PERFORMANCE MORPH", height: height) {
            Button(audio.kitMorphAmount == 0 ? "KIT MORPH" : "KIT · \(audio.kitMorphAmount)") {
                presentation.showKitMorph.toggle()
            }
            .buttonStyle(LXRButtonStyle())
            .disabled(audio.editingScene)
            .popover(isPresented: $presentation.showKitMorph) {
                VStack(alignment: .leading, spacing: 12) {
                    Picker("Target kit", selection: Binding(
                        get: { audio.kitMorphSlot ?? -1 },
                        set: { audio.chooseKitMorphSlot($0) })) {
                        if audio.kitMorphSlot == nil { Text(audio.kitTitles.isEmpty ? "Load a kit folder" : "Choose a slot").tag(-1) }
                        ForEach(audio.kitTitles.keys.sorted(), id: \.self) { slot in
                            Text("\(slot) · \(audio.kitTitles[slot] ?? "Empty")").tag(slot)
                        }
                    }
                    .disabled(audio.kitTitles.isEmpty)
                    LXRHairline(label: "Kit Morph", value: Binding(
                        get: { Double(audio.kitMorphAmount) }, set: audio.setKitMorphAmount),
                        range: 0...255, onReset: { audio.setKitMorphAmount(0) },
                        step: 1, keyboardAdjustment: true)
                    .disabled(audio.kitMorphSlot == nil)
                    Button("Return to Scene Morph") { audio.setKitMorphAmount(0) }
                        .disabled(audio.kitMorphAmount == 0)
                }
                .padding().frame(width: 310)
            }
            Button("RESET MORPH", action: audio.resetMorph).buttonStyle(LXRButtonStyle())
                .disabled(audio.editingScene)
        } content: {
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("A · KIT").frame(maxWidth: .infinity, alignment: .leading)
                    Text(percent).font(.system(size: 17, weight: .semibold))
                        .monospacedDigit().foregroundStyle(LXRStyle.accent)
                    Text("B · SCENE \(audio.activeScene + 1)").frame(maxWidth: .infinity, alignment: .trailing)
                }
                .font(.system(size: 11, weight: .semibold))
                LXRHairline(label: "Morph Amount", value: audio.morphBinding, range: 0...100,
                            valueSuffix: "%", showsLabel: false, showsReadout: false,
                            onReset: audio.resetMorph, step: 0.1, keyboardAdjustment: true)
                    .disabled(audio.editingScene)
                    .disabled(audio.kitMorphAmount > 0)
                    .help("Scene Morph is active when Kit Morph is zero. MIDI CC 11 controls Scene Morph.")
                VStack(spacing: 6) {
                    HStack(spacing: 10) {
                        field("Morph Source") {
                            LXRPopup(label: "Morph Source",
                                     items: PerformanceConfig.sources.enumerated().map { ($0.offset, $0.element) },
                                     selection: config(\.source))
                        }
                        field("Priority") {
                            LXRPopup(label: "Perform Button Mode",
                                     items: [(false, "Module · Scene Priority"), (true, "Module · Mute Priority")],
                                     selection: config(\.mutePriority))
                        }
                    }
                    if audio.performanceConfig.source != 0 {
                        HStack(spacing: 10) {
                            LXRPopup(label: "CV Range", items: [(0, "0 to 5 V"), (1, "−5 to +5 V")],
                                     selection: config(\.range))
                            Toggle("CV Invert", isOn: config(\.invert))
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .help("The fader simulates CV morphing on the Mac. The input and range settings are saved for the module.")
                    }
                }
                .disabled(audio.editingScene)
            }
            .padding(.top, 7)
        }
    }

    private func masterFX(height: CGFloat) -> some View {
        let valueWidth: CGFloat = 32
        let readoutSpacing: CGFloat = 8
        let slots = audio.masterFXSlots
        let compact = slots.count == 2
        return panel("MASTER FX · ST1", height: height) {
            if !audio.hasSampleRateReducerSlot {
                LXRParameterControl(audio: audio, parameter: audio.sampleRateReducer,
                                    labelWidth: 130, valueWidth: valueWidth, fontSize: 11)
                    .frame(width: 228)
            }
        } content: {
            HStack(alignment: .top, spacing: 8) {
                ForEach(Array(slots.enumerated()), id: \.element.id) { column, slot in
                    VStack(spacing: 7) {
                        LXRPopup(label: "Master FX \(compact ? 2 * column + 1 : column + 1) Type", items: audio.masterFXTypes(for: slot),
                                 selection: Binding(get: { slot.type }, set: { audio.setMasterFXType($0, slot: slot.id) }),
                                 placeholder: "Unknown Type \(slot.type)")
                            .disabled(audio.editingScene)
                        if let amount = slot.amount {
                            LXRParameterControl(audio: audio, parameter: amount, showsLabel: false,
                                                valueWidth: valueWidth, columnSpacing: readoutSpacing)
                                .id(slot.type)
                            if let center = amount.displayCenter {
                                let position = Int((morphPositions[amount.id] ?? audio.controlValue(amount.id)).rounded())
                                let mode = position == center ? "NEUTRAL" : position < center ? "LOW PASS" : "HIGH PASS"
                                Text(mode).font(.system(size: 9, weight: .medium))
                                    .foregroundStyle(position == center ? LXRStyle.muted : LXRStyle.accent)
                                    .accessibilityLabel("\(amount.label) mode: \(mode)")
                            }
                        } else {
                            LXRHairline(label: "Amount", value: .constant(0), range: 0...200,
                                        showsLabel: false, showsReadout: false)
                                .padding(.trailing, valueWidth + readoutSpacing)
                                .opacity(0.45).disabled(true).accessibilityHidden(true)
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .top)
                    if compact && column == 0 {
                        fixedMasterControl(2)
                            .help("Drive after the Master FX chain.")
                    }
                }
                if !compact {
                    Rectangle().fill(LXRStyle.line).frame(width: 1, height: 55)
                    fixedMasterControl(2)
                        .help("Drive after the Master FX chain.")
                }
                if rack_safe_profile() == 0 || rack_safe_profile() >= 3 {
                    fixedMasterControl(1)
                        .help("Minimum ducking depth for voices and FX returns.")
                }
            }
            .padding(.top, 8)
        }
    }

    private func fixedMasterControl(_ column: Int) -> some View {
        let parameter = audio.fixedMasterParameter(column)
        let label = parameter.label
        return VStack(spacing: 7) {
            Text(label)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(LXRStyle.muted)
                .frame(height: 25)
            LXRHairline(label: "Master \(label)",
                        value: audio.binding(parameter),
                        range: 0...100, valueSuffix: column == 1 ? "%" : "",
                        showsLabel: false, valueWidth: 35, columnSpacing: 8,
                        onReset: { audio.binding(parameter).wrappedValue = 0 })
        }
        .frame(maxWidth: .infinity, alignment: .top)
    }

    private func randomizer(height: CGFloat) -> some View {
        let types = ["Variation", "Full", "Rhythmic", "Tonal", "Texture"]
        let locks = ["Off", "Pitch", "Timing", "Texture", "Pitch + Timing",
                     "Pitch + Texture", "Timing + Texture", "All"]
        let lockMasks: [UInt32] = [0, 2, 1, 4, 3, 6, 5, 7]
        let targets = (1...6).map { "Voice \($0)" } + ["Kit"]
        return panel("RANDOMIZER", height: height) { EmptyView() } content: {
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 10) {
                    Text("AMOUNT").font(.system(size: 10, weight: .semibold))
                    LXRHairline(label: "Randomizer Amount", value: $presentation.randomAmount, range: 0...100,
                                valueSuffix: "%", showsLabel: false, showsReadout: false,
                                onReset: { presentation.randomAmount = PerformPresentation.defaultRandomAmount },
                                keyboardAdjustment: true)
                    Text("\(Int(presentation.randomAmount))%").monospacedDigit()
                        .foregroundStyle(LXRStyle.accent).frame(width: 40, alignment: .trailing)
                }
                HStack(spacing: 10) {
                    field("Type") {
                        LXRPopup(label: "Type", items: types.enumerated().map { ($0.offset, $0.element) },
                                 selection: $presentation.randomType)
                    }
                    field("Lock") {
                        LXRPopup(label: "Lock", items: locks.enumerated().map { ($0.offset, $0.element) },
                                 selection: $presentation.randomLock)
                    }
                }
                HStack(spacing: gap) {
                    ForEach(0..<7) { target in
                        Button {
                            audio.randomize(target, amount: Int(presentation.randomAmount), type: presentation.randomType,
                                            locks: lockMasks[presentation.randomLock])
                            presentation.randomStatus = audio.status
                        } label: {
                            Text(target == 6 ? "KIT" : "\(target + 1)").frame(maxWidth: .infinity)
                        }
                        .buttonStyle(LXRButtonStyle(active: target == 6))
                        .accessibilityLabel(target == 6 ? "Randomize Kit" : "Randomize Voice \(target + 1)")
                    }
                }
                HStack(spacing: gap) {
                    LXRPopup(label: "Restore Target", items: targets.enumerated().map { ($0.offset, $0.element) },
                             selection: $presentation.restoreTarget)
                    Button("UNDO") {
                        audio.randomize(presentation.restoreTarget, action: .undo)
                        presentation.randomStatus = audio.status
                    }
                    .buttonStyle(LXRButtonStyle())
                    .disabled(audio.randomUndoMask & (1 << presentation.restoreTarget) == 0)
                    Button("REVERT") {
                        audio.randomize(presentation.restoreTarget, action: .revert)
                        presentation.randomStatus = audio.status
                    }
                    .buttonStyle(LXRButtonStyle())
                    .disabled(audio.randomRevertMask & (1 << presentation.restoreTarget) == 0)
                }
                if !presentation.randomStatus.isEmpty {
                    Text(presentation.randomStatus).foregroundStyle(LXRStyle.muted)
                        .lineLimit(1).help(presentation.randomStatus)
                }
            }
            .padding(.top, 9)
            .help("Randomizer changes the working kit. Scene targets stay as set.")
        }
    }

    private func sceneMacro(rows: [SceneParameterRow], width: CGFloat, height: CGFloat) -> some View {
        let index = displayedScene
        let queued = index != audio.activeScene
        let title = "\(index + 1) · \(audio.sceneTitle(index))"
        let needsScroll = CGFloat(rows.count) * LXRLayout.parameterRow > height - 68

        return panel("PERFORMANCE MACRO", detail: queued ? "QUEUED · \(title)" : title, height: height) {
            targetMenu
            if audio.editingScene {
                Button("CANCEL", action: audio.cancelSceneEdit).buttonStyle(LXRButtonStyle()).fixedSize()
                Button("DONE", action: audio.doneScene)
                    .buttonStyle(LXRButtonStyle(prominent: true)).fixedSize()
            } else {
                Button("EDIT SCENE") { audio.startSceneEdit(stayInPerform: true) }
                    .buttonStyle(LXRButtonStyle()).fixedSize()
            }
        } content: {
            VStack(alignment: .leading, spacing: 0) {
                macroColumns(width: width) {
                    Text("VOICE / FX")
                    Text("PARAMETER")
                    Text("KIT")
                    Text(audio.editingScene ? "TARGET AMOUNT" : "LIVE POSITION")
                    Text("LIVE")
                    Text("TARGET")
                    Color.clear
                }
                .font(.system(size: 10, weight: .semibold)).foregroundStyle(LXRStyle.muted)
                .frame(height: 34)
                if rows.isEmpty {
                    Text("This scene has no assigned parameters.")
                        .foregroundStyle(LXRStyle.muted).padding(.vertical, 12)
                } else {
                    ScrollViewReader { scroll in
                        ScrollView {
                            LazyVStack(spacing: 0) {
                                ForEach(rows) { row in
                                    macroRow(row, width: width)
                                        .frame(height: LXRLayout.parameterRow)
                                        .id(row.id)
                                }
                            }
                        }
                        .scrollIndicators(needsScroll ? .visible : .hidden)
                        .scrollBounceBehavior(.basedOnSize)
                        .onChange(of: rows.map(\.id)) { old, current in
                            if let added = current.last(where: { !old.contains($0) }), needsScroll {
                                scroll.scrollTo(added, anchor: .bottom)
                            }
                        }
                    }
                    .id(index)
                }
            }
        }
    }

    private var targetMenu: some View {
        let available = audio.availableSceneMacroControls()
        let groups = Dictionary(grouping: available, by: \.group)
        var seen = Set<String>()
        let orderedGroups = available.map(\.group).filter { seen.insert($0).inserted }
        return Menu("+ TARGET") {
            ForEach(orderedGroups, id: \.self) { group in
                Menu(group) {
                    ForEach(groups[group] ?? []) { control in
                        Button(control.parameter.label) { audio.addSceneTarget(control.parameter) }
                    }
                }
            }
        }
        .menuStyle(.borderedButton).fixedSize()
        .disabled(available.isEmpty)
        .help(audio.editingScene ? "Add a parameter to the scene" : "Choose Edit Scene before adding a target")
    }

    private func macroColumns<A: View, B: View, C: View, D: View, E: View, F: View, G: View>(
        width: CGFloat,
        @ViewBuilder contents: () -> TupleView<(A, B, C, D, E, F, G)>
    ) -> some View {
        let (group, parameter, kit, amount, live, target, action) = contents().value
        return HStack(spacing: 10) {
            group.frame(width: width * 0.19, alignment: .leading)
            parameter.frame(width: width * 0.18, alignment: .leading)
            kit.frame(width: width * 0.08, alignment: .trailing)
            amount.frame(maxWidth: .infinity)
            live.frame(width: width * 0.09, alignment: .trailing)
            target.frame(width: width * 0.09, alignment: .trailing)
            action.frame(width: 22)
        }
    }

    private func macroRow(_ row: SceneParameterRow, width: CGFloat) -> some View {
        let live = row.baseRaw.map { kit in
            morphPositions[row.id] ?? audio.values[row.id] ?? Double(kit)
        }
        let overridden = displayedScene == audio.activeScene && audio.isManuallyOverridden(row.id)
        return macroColumns(width: width) {
            Text(row.group).lineLimit(1).foregroundStyle(LXRStyle.muted).help(row.group)
            Text(row.name).lineLimit(1).help(row.name)
            Text(row.kitValue).monospacedDigit().lineLimit(1).minimumScaleFactor(0.8)
            macroSlider(row, live: live, overridden: overridden)
            Text(liveReadout(row, value: live)).monospacedDigit()
                .foregroundStyle(overridden ? LXRStyle.manualOverride : row.compatible ? LXRStyle.accent : LXRStyle.muted)
                .lineLimit(1).minimumScaleFactor(0.8)
            Text(row.targetValue).monospacedDigit().lineLimit(1).minimumScaleFactor(0.8)
                .help("Difference from kit · \(row.delta)")
            Group {
                if audio.editingScene {
                    Button { audio.removeSceneTarget(row.id) } label: {
                        Image(systemName: "minus.circle").frame(width: 22, height: LXRLayout.parameterRow)
                    }
                    .buttonStyle(.plain).foregroundStyle(LXRStyle.muted)
                    .accessibilityLabel("Remove \(row.group), \(row.name)")
                } else {
                    Color.clear
                }
            }
        }
        .font(.system(size: 13))
    }

    @ViewBuilder
    private func macroSlider(_ row: SceneParameterRow, live: Double?, overridden: Bool) -> some View {
        if let parameter = row.parameter {
            let minimum = Double(parameter.technoIndex.flatMap { techno_kick_control(UInt32($0))?.pointee.minimum } ?? 0)
            let maximum = Double(parameter.maximum)
            let editingTarget = audio.editingScene && audio.canEditSceneParameter(row.id)
            let canOverride = displayedScene == audio.activeScene && audio.canOverrideSceneParameter(row.id)
            let canAdjust = editingTarget || canOverride
            if minimum < maximum {
                let current = min(maximum, max(minimum, live ?? Double(row.targetRaw)))
                LXRHairline(
                    label: "\(editingTarget ? "Target" : "Live") Amount for \(row.group), \(row.name)",
                    value: canAdjust ? audio.binding(parameter) : .constant(current),
                    range: minimum...maximum,
                    displayOffset: Double(parameter.displayOffset), displayScale: parameter.displayScale,
                    technoIndex: parameter.technoIndex, modularHatIndex: parameter.modularHatIndex, clapIndex: parameter.clapIndex,
                    valueSuffix: parameter.displaysPercentValue ? "%" : "",
                    showsLabel: false, showsReadout: false,
                    onReset: { audio.resetParameter(parameter) },
                    secondaryPosition: editingTarget ? current : nil,
                    keyboardAdjustment: canAdjust,
                    manualOverride: overridden
                )
                .accessibilityValue(editingTarget ? row.targetValue : liveReadout(row, value: live))
                .disabled(!canAdjust)
            }
        }
    }

    private func liveReadout(_ row: SceneParameterRow, value: Double?) -> String {
        guard let value else { return "—" }
        let raw = UInt8(clamping: Int(value.rounded()))
        return row.parameter?.sceneReadout(raw) ?? String(raw)
    }

    private var sceneManager: some View {
        Menu("SCENE MANAGER") {
            Button("Rename Scene", action: audio.renameScene)
            Button("Clear Scene", action: audio.clearScene).disabled(audio.sceneBank.scenes[audio.activeScene].isEmpty)
            Divider()
            Button("Copy Scene", action: audio.copyScene)
            Button("Paste Scene", action: audio.pasteScene).disabled(audio.sceneClipboard == nil)
            Divider()
            Button("Clear All Scenes", action: audio.clearSceneBank)
                .disabled(audio.sceneBank.scenes.allSatisfy(\.isEmpty))
            Button("Copy All Scenes", action: audio.copySceneBank)
            Button("Paste All Scenes", action: audio.pasteSceneBank).disabled(audio.bankClipboard == nil)
            Divider()
            Button("Load Example Scenes", action: audio.loadSceneExamples)
        }
        .menuStyle(.borderedButton).fixedSize().disabled(audio.editingScene)
    }

}
