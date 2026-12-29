import SwiftUI
import Combine
import AppKit

// Resolve the version from the image containing this class, including inside a DAW.
private final class EditorRelease: NSObject {
    struct Release: Decodable {
        struct Asset: Decodable { let name: String }
        let draft, prerelease: Bool
        let assets: [Asset]
    }

    struct Version: Codable, Comparable {
        let number: String
        let beta: Bool

        init?(_ text: String, beta: Bool) {
            let parts = text.split(separator: ".", omittingEmptySubsequences: false)
            guard parts.count == 3, parts.allSatisfy({
                (1...6).contains($0.utf8.count) && ($0.count == 1 || $0.first != "0")
                    && $0.utf8.allSatisfy { (48...57).contains($0) }
            }) else { return nil }
            number = text
            self.beta = beta
        }

        static func < (lhs: Version, rhs: Version) -> Bool {
            if lhs.number == rhs.number { return lhs.beta && !rhs.beta }
            return lhs.number.compare(rhs.number, options: .numeric) == .orderedAscending
        }

        var label: String { number + (beta ? " Beta" : "") }
    }

    static func newest(_ data: Data, plugin: Bool) throws -> Version? {
        let releases = try JSONDecoder().decode([Release].self, from: data)
        let prefix = plugin ? "freakit-vst3-" : "freakit-editor-"
        var latest: Version?
        for release in releases where !release.draft {
            for asset in release.assets {
                let file = asset.name.lowercased() as NSString
                guard ["zip", "dmg", "pkg"].contains(file.pathExtension),
                      file.deletingPathExtension.hasPrefix(prefix) else { continue }
                var name = file.deletingPathExtension.dropFirst(prefix.count)
                // Only accept the supported Mac packages or the original unsuffixed names.
                let platform = "-macos-arm64"
                if name.hasSuffix(platform) { name = name.dropLast(platform.count) }
                let markedBeta = name.hasSuffix("-beta")
                if markedBeta { name = name.dropLast("-beta".count) }
                guard let candidate = Version(String(name), beta: markedBeta || release.prerelease) else { continue }
                latest = latest.map { max($0, candidate) } ?? candidate
            }
        }
        return latest
    }

    struct Manifest: Decodable {
        let product: String
        let version: String
        let beta: Bool
    }

    static func published(_ data: Data, plugin: Bool) throws -> Version {
        let manifest = try JSONDecoder().decode(Manifest.self, from: data)
        guard manifest.product == (plugin ? "Freakit VST3" : "Freakit Editor"),
              let value = Version(manifest.version, beta: manifest.beta) else {
            throw URLError(.cannotParseResponse)
        }
        return value
    }

    static func latest(plugin: Bool) async throws -> Version? {
        let session = URLSession(configuration: .ephemeral)
        defer { session.finishTasksAndInvalidate() }
        func request(_ address: String) async throws -> (Data, Int) {
            var request = URLRequest(url: URL(string: address)!, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 12)
            request.setValue("Freakit-Update-Check", forHTTPHeaderField: "User-Agent")
            let (data, response) = try await session.data(for: request)
            return (data, (response as? HTTPURLResponse)?.statusCode ?? 0)
        }
        let product = plugin ? "vst3" : "editor"
        let (manifest, status) = try await request("https://raw.githubusercontent.com/Freaksaver/FREAKIT-Eurorack/main/updates/\(product).json")
        if status == 200 {
            guard manifest.count <= 16384 else { throw URLError(.dataLengthExceedsMaximum) }
            return try published(manifest, plugin: plugin)
        }
        guard status == 404 else { throw URLError(.badServerResponse) }
        let (data, code) = try await request("https://api.github.com/repos/Freaksaver/FREAKIT-Eurorack/releases?per_page=100")
        guard code == 200 else { throw URLError(.badServerResponse) }
        return try newest(data, plugin: plugin)
    }
}

// One request per product, even when several DAW windows open together.
private actor UpdateService {
    static let shared = UpdateService()
    private struct Cache: Codable {
        let checked: Date
        let version: EditorRelease.Version?
    }
    private var pending: [Bool: Task<EditorRelease.Version?, Error>] = [:]

    func check(plugin: Bool, manual: Bool) async throws -> EditorRelease.Version? {
        if let task = pending[plugin] { return try await task.value }
        let task = Task<EditorRelease.Version?, Error> {
            let folder = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
                .appendingPathComponent("Freaksaver/Freakit", isDirectory: true)
            let file = folder.appendingPathComponent(plugin ? "vst3-v2.json" : "editor-v2.json")
            try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            let fd = Darwin.open(file.path + ".lock", O_CREAT | O_RDWR, 0o600)
            defer { if fd >= 0 { Darwin.close(fd) } }
            if fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0 { throw URLError(.resourceUnavailable) }
            let previous = try? JSONDecoder().decode(Cache.self, from: Data(contentsOf: file))
            let cached = previous?.version.flatMap { EditorRelease.Version($0.number, beta: $0.beta) }
            if !manual, let previous, (0..<86400).contains(Date().timeIntervalSince(previous.checked)) {
                return cached
            }
            func remember(_ value: EditorRelease.Version?) {
                try? JSONEncoder().encode(Cache(checked: Date(), version: value)).write(to: file, options: .atomic)
            }
            do {
                let latest = try await EditorRelease.latest(plugin: plugin)
                remember(latest)
                return latest
            } catch {
                remember(cached)
                if manual { throw error }
                return cached
            }
        }
        pending[plugin] = task
        defer { pending[plugin] = nil }
        return try await task.value
    }
}

struct UpdateNotice: View {
    let version: String
    let later: () -> Void
#if LXR_PLUGIN
    private let title = "Update available"
    private let downloadURL = URL(string: "https://www.freaksaver.cz/pages/freakit")!
#else
    private let title = "Editor update available"
    private let downloadURL = URL(string: "https://www.freaksaver.cz/pages/freakit#editor")!
#endif
    var body: some View {
        HStack(spacing: 10) {
            Text(title + " · " + version)
                .font(.system(size: 11, weight: .semibold)).foregroundStyle(LXRStyle.accent)
            Button("GET UPDATE") {
                NSWorkspace.shared.open(downloadURL)
            }.buttonStyle(LXRButtonStyle(prominent: true))
            Button("LATER", action: later).buttonStyle(LXRButtonStyle())
        }
        .fixedSize().padding(.horizontal, 8).padding(.vertical, 2)
        .background(LXRStyle.header)
    }
}

private struct FirmwareNotice: ViewModifier {
    let freakit: Bool
    // Shared by Standalone and VST3. Change the key only when file compatibility changes.
    @AppStorage("eurorack.firmwareNotice.fkt-lxcp3", store: UserDefaults(suiteName: "cz.freaksaver.freakit"))
    private var acknowledged = false

    func body(content: Content) -> some View {
        let visible = freakit && !acknowledged
        content.disabled(visible).overlay {
            if visible {
                Color.black.opacity(0.35)
                VStack(alignment: .leading, spacing: 14) {
                    Text("Module firmware").font(.headline)
                    Text("Install the latest FREAKIT firmware on your module to use FREAKIT kits and presets.\n\nNo firmware update is needed for the editor or for factory and custom LXR ORIGINAL kits.")
                        .font(.body).fixedSize(horizontal: false, vertical: true)
                    HStack {
                        Button("Download Firmware") {
                            if NSWorkspace.shared.open(URL(string: "https://www.freaksaver.cz/pages/freakit")!) {
                                acknowledged = true
                            }
                        }.buttonStyle(LXRButtonStyle())
                        Spacer()
                        Button("Got it") { acknowledged = true }
                            .buttonStyle(LXRButtonStyle(prominent: true)).keyboardShortcut(.defaultAction)
                    }
                }
                .foregroundStyle(LXRStyle.text)
                .padding(20).frame(width: 370).background(LXRStyle.panel)
                .overlay(Rectangle().strokeBorder(LXRStyle.line))
            }
        }
    }
}

@MainActor
private final class EditorPresentation: ObservableObject {
#if !LXR_PLUGIN
    @Published var libraryTransfer: LibraryTransfer?
    @Published var sequencerExpanded = false
    @Published var screenHeight: CGFloat?
#endif
    @Published var zoom = LXREditorZoom.actualSize
    @Published var presetManager = false
    @Published var cardBackup = false
    @Published var cpuWarning = false
    @Published private(set) var checkingVersion = false

    @Published var availableVersion: String?
    private var dismissedVersion: String?

    func later() {
        dismissedVersion = availableVersion
        availableVersion = nil
    }

    func checkVersion(plugin: Bool, manual: Bool = true) async {
        guard !checkingVersion else { return }
        checkingVersion = true
        defer { checkingVersion = false }
        let product = plugin ? "Freakit VST3" : "Freakit Editor"
        let alert = manual ? NSAlert() : nil
        do {
            let bundle = Bundle(for: EditorRelease.self)
            let beta = bundle.object(forInfoDictionaryKey: "FreakitBeta") as? Bool ?? false
            guard let number = bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String,
                  let current = EditorRelease.Version(number, beta: beta) else { throw URLError(.cannotParseResponse) }
            let latest = try await UpdateService.shared.check(plugin: plugin, manual: manual)
            guard !Task.isCancelled else { return }
            if let latest, latest > current {
                if manual || dismissedVersion != latest.label { availableVersion = latest.label }
                return
            }
            availableVersion = nil
            let noRelease = plugin ? "No public release for \(product) yet" : "No updates available."
            alert?.messageText = latest == nil ? noRelease : "\(product) is up to date"
            alert?.informativeText = "Installed: \(product) \(current.label)"
        } catch {
            alert?.messageText = "Could not check for updates"
            alert?.informativeText = error.localizedDescription
        }
        alert?.runModal()
    }
    @Published var utility: EditorUtility?
    @Published var dawOutputs = DAWOutputs()
    @Published private(set) var focusedFXBus: Int?
    private var fxHighlightTask: Task<Void, Never>?
    private var triggerMonitor: Any?

    func highlightFX(_ bus: Int) {
        fxHighlightTask?.cancel()
        withAnimation(nil) { focusedFXBus = bus }
        fxHighlightTask = Task { [weak self] in
            do { try await Task.sleep(for: .seconds(2)) }
            catch { return }
            withAnimation(.easeOut(duration: 0.35)) { self?.focusedFXBus = nil }
        }
    }

    func startSpaceTrigger(_ audio: DrumAudio) {
        guard triggerMonitor == nil else { return }
        triggerMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { [weak audio] event in
            guard let audio, audio.storageReady, !audio.midiConfigPresented, event.keyCode == 49,
                  event.modifierFlags.intersection([.command, .option, .control, .shift]).isEmpty,
                  let window = event.window, window === NSApp.mainWindow, window.isKeyWindow,
                  NSApp.modalWindow == nil, window.attachedSheet == nil else { return event }
            if !event.isARepeat { audio.trigger() }
            return nil
        }
    }

    func stopSpaceTrigger() {
        if let triggerMonitor {
            NSEvent.removeMonitor(triggerMonitor)
            self.triggerMonitor = nil
        }
    }
}

private struct LXRStandaloneWindowSize: NSViewRepresentable {
    let size: CGSize
    var screenHeightChanged: ((CGFloat) -> Void)? = nil

    func makeNSView(context: Context) -> WindowAttachment { WindowAttachment() }
    func updateNSView(_ view: WindowAttachment, context: Context) {
        view.screenHeightChanged = screenHeightChanged
        view.target = size
    }

    final class WindowAttachment: NSView {
        var target = CGSize.zero {
            didSet {
                if oldValue != target { scheduleResize() }
            }
        }
        private var resizePending = false
        private var reportedHeight: CGFloat?
        var screenHeightChanged: ((CGFloat) -> Void)?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            let notifications = NotificationCenter.default
            notifications.removeObserver(self, name: NSWindow.didChangeScreenNotification, object: nil)
            if let window {
                notifications.addObserver(self, selector: #selector(screenChanged),
                                          name: NSWindow.didChangeScreenNotification, object: window)
            }
            scheduleResize()
        }

        @objc private func screenChanged() { scheduleResize() }

        private func scheduleResize() {
            guard !resizePending else { return }
            resizePending = true
            Task { @MainActor [weak self] in
                guard let self else { return }
                self.resizePending = false
                self.applySize()
            }
        }

        private func applySize() {
            guard let window, target.width > 0, target.height > 0 else { return }
            var behavior = window.collectionBehavior
            behavior.subtract([.fullScreenPrimary, .fullScreenAuxiliary])
            behavior.insert(.fullScreenNone)
            window.collectionBehavior = behavior
            window.styleMask.remove(.resizable)
            window.standardWindowButton(.zoomButton)?.isEnabled = false
            let screen = window.screen ?? NSScreen.main
            if let screen {
                let height = window.contentRect(forFrameRect: screen.visibleFrame).height
                if height != reportedHeight {
                    reportedHeight = height
                    screenHeightChanged?(height)
                }
            }
            let current = window.frame
            let size = window.frameRect(forContentRect: NSRect(origin: .zero, size: target)).size
            guard size != current.size else { return }

            // Keep the title bar and size menu reachable when enlarging the window.
            var x = current.minX
            var top = current.maxY
            if let screen {
                let area = screen.visibleFrame
                x = min(max(x, area.minX), max(area.minX, area.maxX - size.width))
                top = min(max(top, area.minY + min(size.height, area.height)), area.maxY)
            }
            window.setFrame(NSRect(x: x, y: top - size.height, width: size.width, height: size.height),
                            display: true)
        }
    }
}

private enum EditorUtility: String, Identifiable {
    case status, credits
    var id: Self { self }
}

private struct DAWOutputs: Equatable {
    // Reserved PluginSession parameter IDs shared with the VST3 processor.
    static let modeID: Int32 = -30
    static let activeBusesID: Int32 = -31
    static func routeID(_ source: Int) -> Int32 { -40 - Int32(source) }

    static let modeItems: [(Int32, String)] = [
        (0, "Main Stereo"), (1, "Separate Voices"), (2, "Full Multi-Out"), (3, "Hardware"), (4, "Custom")
    ]
    static let busNames = ["Main Stereo", "Voice 1", "Voice 2", "Voice 3", "Voice 4",
                           "Voice 5", "Voice 6", "FX A", "FX B", "FX C"]
    static let busItems = busNames.enumerated().map { (Int32($0.offset), $0.element) }

    var mode: Int32 = 0
    var activeBuses: Int32 = 1
    var routes = Array(repeating: Int32(0), count: 9)

    func isInactive(_ destination: Int32) -> Bool {
        destination > 0 && activeBuses & (1 << destination) == 0
    }
}

@MainActor
private final class VoiceActivitySnapshot: ObservableObject {
    @Published var levels = [UInt8](repeating: 0, count: 6)

    func refresh(_ plugin: PluginSession?) {
        let sampled = (0..<6).map { voice in
            let channel = UInt32(voice)
            let level = plugin?.voiceActivity(channel) ?? lxr_mac_voice_activity(channel)
            return UInt8((level * 32).rounded(.up))
        }
        if levels != sampled { levels = sampled }
    }
}

private struct VoiceActivityRefresh<Content: View>: View {
    let plugin: PluginSession?
    let content: ([UInt8]) -> Content
    @StateObject private var snapshot = VoiceActivitySnapshot()
    private let timer = Timer.publish(every: 1.0 / 30, on: .main, in: .common).autoconnect()

    var body: some View {
        content(snapshot.levels)
            .onAppear { snapshot.refresh(plugin) }
            .onReceive(timer) { _ in snapshot.refresh(plugin) }
    }
}

private struct EditorWindowObserver: NSViewRepresentable {
    let attach: (NSWindow) -> Void
    final class Probe: NSView {
        var attach: ((NSWindow) -> Void)?
        override func viewDidMoveToWindow() {
            if let window { attach?(window) }
        }
    }
    func makeNSView(context: Context) -> Probe {
        let view = Probe()
        view.attach = attach
        return view
    }
    func updateNSView(_ view: Probe, context: Context) {}
}

@MainActor
struct ContentView: View {
    @StateObject private var audio: DrumAudio
    private let resizeHostEditor: ((CGSize) -> Void)?

    private var onWindow: ((NSWindow, DrumAudio) -> Void)?
    init(onWindow: ((NSWindow, DrumAudio) -> Void)? = nil) {
        self.onWindow = onWindow
        _audio = StateObject(wrappedValue: DrumAudio())
        resizeHostEditor = nil
    }

    init(audio: DrumAudio, resizeHostEditor: ((CGSize) -> Void)? = nil) {
        _audio = StateObject(wrappedValue: audio)
        self.resizeHostEditor = resizeHostEditor
    }
    @StateObject private var ui = EditorPresentation()
    private let channelInset = LXRLayout.inset
    private let channelSpacing = LXRLayout.gap
    private var availableFX: Range<Int> {
        if rack_safe_profile() == 0 { return 0..<3 }
        return 0..<(rack_safe_profile() == 1 && audio.engines[2] == 2 ? 1 : 2)
    }
    private let fxNames = ["A", "B", "C"]
    private let cpuTimer = Timer.publish(every: 0.5, on: .main, in: .common).autoconnect()
    private var voice: [SoundParameter] { audio.controls(for: audio.selected) }
    private var isTechnoKick: Bool { techno_kick_is_engine(UInt32(audio.engines[audio.selected])) != 0 }
    private var isModularHat: Bool { audio.engines[audio.selected] == Int(MH_ENGINE) }
    private var hasOpenHat: Bool { audio.engines[audio.selected] == 5 || isModularHat }
    private func section(_ index: Int) -> [SoundParameter] { voice.filter { $0.section == index } }
    private func parameter(_ label: String, in section: Int) -> SoundParameter? { self.section(section).first { $0.label == label } }
    private func raw(_ label: String, in section: Int) -> Double {
        guard let parameter = parameter(label,in: section) else { return 0 }
        return min(Double(parameter.maximum), max(0, audio.controlValue(parameter.id)))
    }
    var body: some View {
#if !LXR_PLUGIN
        let layout = SequencerLayout(expanded: ui.sequencerExpanded, screenHeight: ui.screenHeight, scale: ui.zoom.factor)
        let viewport = CGSize(width: ui.zoom.size.width, height: (layout.height * ui.zoom.factor).rounded(.down))
        scaledViewport(standaloneSurface(layout), size: viewport)
            .alert("Kit Library", isPresented: Binding(get: { audio.startupWarning != nil },
                                                      set: { if !$0 { audio.startupWarning = nil } })) {
                Button("OK") { audio.startupWarning = nil }
            } message: { Text(audio.startupWarning ?? "") }
            .background {
                LXRStandaloneWindowSize(size: viewport, screenHeightChanged: { ui.screenHeight = $0 })
                    .allowsHitTesting(false)
            }
#else
        scaledViewport(editorSurface.frame(width: LXRLayout.editorSize.width, height: LXRLayout.editorSize.height),
                       size: ui.zoom.size)
            .overlay(alignment: .bottom) {
                if let version = ui.availableVersion {
                    UpdateNotice(version: version, later: ui.later)
                        .overlay(Rectangle().strokeBorder(LXRStyle.line))
                        .padding(.bottom, 4)
                }
            }
#endif
    }

    private func scaledViewport<Content: View>(_ content: Content, size: CGSize) -> some View {
        content
            .task {
                try? await Task.sleep(nanoseconds: 3_000_000_000)
                while !Task.isCancelled {
                    await ui.checkVersion(plugin: audio.plugin != nil, manual: false)
                    try? await Task.sleep(nanoseconds: 86_400_000_000_000)
                }
            }
            .environment(\.lxrSceneMorphPositions, audio.sceneMorphPositions)
            .modifier(LXRPopupLayer())
            .modifier(FirmwareNotice(freakit: audio.stockKit == nil))
            .scaleEffect(ui.zoom.factor, anchor: .topLeading)
            .frame(width: size.width, height: size.height, alignment: .topLeading)
            .background(LXRStyle.background)
            .clipped()
    }

#if !LXR_PLUGIN
    private func standaloneSurface(_ layout: SequencerLayout) -> some View {
        VStack(spacing: 0) {
            if layout.editorHeight < LXRLayout.editorSize.height {
                ScrollView(.vertical) {
                    editorSurface.frame(width: LXRLayout.editorSize.width, height: LXRLayout.editorSize.height)
                }
                .frame(height: layout.editorHeight)
            } else {
                editorSurface.frame(width: LXRLayout.editorSize.width, height: LXRLayout.editorSize.height)
            }
            SequencerPanel(sequencer: audio.sequencer, tracks: audio.sequencerTrackNames,
                           expanded: $ui.sequencerExpanded, gridHeight: layout.gridHeight,
                           togglePlayback: audio.toggleSequencerPlayback, updateVersion: ui.availableVersion, later: ui.later)
                .disabled(!audio.storageReady)
        }
        .frame(width: LXRLayout.editorSize.width, height: layout.height, alignment: .top)
        .foregroundStyle(LXRStyle.text)
        .preferredColorScheme(.dark)
    }
#endif

    private var editorSurface: some View {
        VStack(spacing: 0) {
            topBar
                .zIndex(1)
                .overlay {
                    if ui.cpuWarning {
                        Text("Mac DSP overload · Reduce FX load")
                            .font(.system(size: 12, weight: .bold))
                            .padding(.horizontal, 12).padding(.vertical, 4)
                            .foregroundStyle(.black).background(.orange, in: Capsule())
                            .allowsHitTesting(false)
                    }
                }
            navigation
            if audio.midiConfigPresented && audio.stockKit == nil {
                MidiConfigPanel(audio: audio).frame(maxHeight: .infinity)
            } else if audio.panel == 0 {
                soundEditor.padding(6).frame(maxHeight: .infinity)
            } else if audio.panel == 1 {
                lfoFxEditor.frame(maxHeight: .infinity, alignment: .top)
            } else if audio.panel == 4 {
                PerformView(audio: audio).frame(maxHeight: .infinity)
            } else {
                mixerEditor.padding(.vertical, 6).padding(.horizontal, channelInset)
                    .frame(maxHeight: .infinity, alignment: .top)
            }
        }
        .background(LXRStyle.background).foregroundStyle(LXRStyle.text)
        .font(.system(size: 11))
        .tint(LXRStyle.accent).preferredColorScheme(.dark)
        .onAppear {
            if let plugin = audio.plugin { refreshDAWOutputs(plugin) }
            else { ui.startSpaceTrigger(audio) }
        }
        .background {
            if let onWindow { EditorWindowObserver { onWindow($0, audio) } }
        }
        .onDisappear { ui.stopSpaceTrigger() }
        .onReceive(cpuTimer) { _ in
            audio.refreshSamples()
            audio.updateKitAvailability()
            let warning = audio.cpuWarning
            if warning != ui.cpuWarning { ui.cpuWarning = warning }
            if let plugin = audio.plugin {
                audio.syncPlugin()
                refreshDAWOutputs(plugin)
            }
        }
        .onReceive(morphTimer) { _ in audio.syncMorphRuntime() }
        .onChange(of: audio.selected) { _, _ in audio.persist() }
        .onChange(of: audio.panel) { _, _ in audio.persist() }
        .onChange(of: audio.openHat) { _, _ in audio.persist(); if hasOpenHat { audio.trigger() } }
        .onChange(of: audio.velocity) { _, _ in audio.persist() }
    }
    private let morphTimer = Timer.publish(every: 0.05, on: .main, in: .common).autoconnect()
    private func kitArrow(_ folder: KitFolder, direction: Int) -> some View {
        let target = folder.neighbor(of: audio.folderSelection, offset: direction)
        let label = direction < 0 ? "Previous kit" : "Next kit"
        return Button { audio.selectFolderKit(target) } label: {
            Image(systemName: direction < 0 ? "chevron.left" : "chevron.right")
                .font(.system(size: 11, weight: .semibold))
                .frame(width: 29, height: 29)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
        .disabled(target == nil)
        .accessibilityLabel(label).help(label)
    }

    private var kitSourceMenu: some View {
        let local = audio.usingEditorKits
        let project = audio.kitFolder?.projectTitle ?? "Choose Project"
        let label = (local ? "LOCAL" : audio.kitOffline ? "OFFLINE" : "EXTERNAL") + " · " + project
        return HStack(spacing: 8) {
            Text(label).lineLimit(1).truncationMode(.tail).foregroundStyle(local ? LXRStyle.text : .orange)
            Spacer(minLength: 0)
            Image(systemName: "chevron.down").font(.system(size: 8, weight: .medium))
        }
            .font(.system(size: 10, weight: .semibold))
            .padding(.horizontal, 11).padding(.vertical, 8)
            .background(LXRStyle.panel)
            .overlay(Rectangle().strokeBorder(LXRStyle.line))
            .overlay(ProjectKitMenu(audio: audio, title: label))
            .frame(width: 216)
            .overlay(Rectangle().strokeBorder(local ? Color.clear : .orange.opacity(0.65)).allowsHitTesting(false))
            .disabled(audio.editingScene)
            .help(audio.externalKitPath?.path ?? "Local projects · Open External Project")
            .background(Button("Open External Project", action: audio.openKitFolder).keyboardShortcut("o").hidden())
    }

    private var kitControls: some View {
        HStack(spacing: 0) {
            if let folder = audio.kitFolder {
                kitArrow(folder, direction: -1).disabled(audio.kitOffline)
            }
            KitSelector(audio: audio).frame(width: 141)
            if let folder = audio.kitFolder {
                kitArrow(folder, direction: 1).disabled(audio.kitOffline)
            }
        }
        .disabled(audio.editingScene || audio.kitOffline)
    }

    private var topBar: some View {
        HStack(spacing: 10) {
            HStack(spacing: 7) {
                VStack(alignment: .leading, spacing: 0) {
                    Text("Freakit").font(.system(size: 21, weight: .black)).italic()
                    caption(audio.stockKit == nil ? "FREAKIT EURORACK" : "LXR ORIGINAL", color: LXRStyle.accent)
                }
            }.padding(.trailing, 8)
            LXRPopup(label: "Editor Size", items: LXREditorZoom.allCases.map { ($0, $0.title) },
                     selection: Binding(get: { ui.zoom }, set: { zoom in
                         guard zoom != ui.zoom else { return }
                         ui.zoom = zoom
                         resizeHostEditor?(zoom.size)
                     }))
                .frame(width: 64)
                .help("Editor Size")
            kitSourceMenu
            kitControls
            LXRCommandMenu(title: "NEW KIT…", entries: [
                .command("New FREAKIT Kit", action: audio.newFreakit),
                .command("New LXR Original Kit", action: audio.newStock)
            ], inEditor: true).fixedSize().disabled(audio.editingScene).help("New kit")
            if audio.stockKit != nil {
                Button("Unlock FREAKIT…", action: audio.unlockStock)
                    .buttonStyle(LXRButtonStyle()).fixedSize()
                    .help("Unlock FREAKIT Features…")
            }
            Spacer(minLength: 0)
            if audio.editingScene {
                HStack(spacing: 8) {
                    caption("EDIT S\(audio.activeScene + 1)", color: LXRStyle.accent)
                        .help("Scene \(audio.activeScene + 1) · \(audio.sceneTitle(audio.activeScene))")
                    Button("CANCEL", action: audio.cancelSceneEdit).buttonStyle(LXRButtonStyle())
                    Button("DONE", action: audio.doneScene).buttonStyle(LXRButtonStyle(active: true))
                }
                .fixedSize()
            } else {
                Button("SAVE", action: audio.saveKit).buttonStyle(LXRButtonStyle(active: audio.canSaveKit))
                    .keyboardShortcut("s")
                    .disabled(!audio.canSaveKit).opacity(audio.canSaveKit ? 1 : 0.48)

                Button("SAVE AS…", action: audio.saveKitAs).buttonStyle(LXRButtonStyle())
                    .keyboardShortcut("s", modifiers: [.command, .shift])

            }

            Button("LIBRARY MANAGER") { ui.presetManager = true }
                .buttonStyle(LXRButtonStyle()).disabled(!audio.sharedLibraryAvailable)
                .fixedSize().help("Manage projects, kits, presets and samples")
                .sheet(isPresented: $ui.presetManager) { PresetManagerView(audio: audio) }
            LXRCommandMenu(title: "TOOLS", entries: toolEntries, inEditor: audio.plugin != nil)
                .sheet(isPresented: $ui.cardBackup) { CardBackupPanel(audio: audio) }
#if !LXR_PLUGIN
                .sheet(item: $ui.libraryTransfer) { LibraryTransferPanel(audio: audio, transfer: $0) }
#endif
                .popover(item: $ui.utility) { utility in
                    editorUtility(utility)
                }
            Button("MIDI", action: audio.showNoteMapping)
                .buttonStyle(LXRButtonStyle(active: audio.midiConfigPresented))
                .disabled(audio.editingScene).lockedForStock(audio.stockKit != nil)
        }
        .padding(.horizontal, 12).frame(height: 47)
        .background(LXRStyle.panel)
        .overlay(alignment: .bottom) { Rectangle().fill(LXRStyle.line).frame(height: 1) }
        .disabled(!audio.storageReady)
    }
    private var toolEntries: [LXRMenuEntry] {
        var entries: [LXRMenuEntry] = [.command("BACK UP SD CARD…") { ui.cardBackup = true }]
#if !LXR_PLUGIN
        entries.append(.command("BACK UP LIBRARY…", disabled: !audio.virtualSDAvailable) {
            ui.libraryTransfer = LibraryTransfer.choose(restoring: false)
        })
        entries.append(.command("RESTORE LIBRARY…", disabled: !audio.virtualSDAvailable) {
            ui.libraryTransfer = LibraryTransfer.choose(restoring: true)
        })
#endif
        return entries + [
            .command("EDITOR STATUS…") { ui.utility = .status },
            .command("CREDITS…") { ui.utility = .credits },
            .command("CHECK FOR UPDATES…", disabled: ui.checkingVersion) {
                Task { await ui.checkVersion(plugin: audio.plugin != nil) }
            }
        ]
    }

    private var navigation: some View {
        VoiceActivityRefresh(plugin: audio.plugin, content: navigationTiles)
        .padding(.horizontal, channelInset).frame(height: 52)
        .background(LXRStyle.background)
        .overlay(alignment: .bottom) { Rectangle().fill(LXRStyle.line).frame(height: 1) }
        .disabled(!audio.storageReady)
    }

    private func navigationTiles(_ levels: [UInt8]) -> some View {
        GeometryReader { geometry in
            let available = geometry.size.width - 8 * channelSpacing
            let voiceWidth = max(149, available * 0.12)
            HStack(spacing: channelSpacing) {
                ForEach(0..<6) { index in
                    HStack(spacing: 4) {
                        let dimmed = audio.channelIsSilent(index)
                        navigationTile(audio.voiceName(index).uppercased(),
                                       subtitle: "VOICE \(index + 1)",
                                       active: audio.panel == 0 && audio.selected == index,
                                       dimmed: dimmed,
                                       activity: dimmed ? 0 : levels[index]) {
                            audio.selected = index
                            audio.panel = 0
                        }
                        LXRChannelMuteSolo(audio: audio, channel: index, vertical: true)
                    }
                    .frame(width: voiceWidth)
                }
                navigationTile("LFO / FX", active: audio.panel == 1) {
                    audio.panel = 1
                }
                navigationTile("MIXER", active: audio.panel == 2 || audio.panel == 3) {
                    audio.panel = 2
                }
                navigationTile(audio.stockKit == nil ? "PERFORM" : "PERFORM · Locked", active: audio.panel == 4) {
                    audio.panel = 4
                }.lockedForStock(audio.stockKit != nil).help("Performance Scenes require FREAKIT.")
            }
            .frame(maxHeight: .infinity)
        }
    }

    private func activityLED(_ level: UInt8) -> some View {
        let brightness = Double(level) / 32
        return Circle().fill(Color(white: 0.22))
            .overlay {
                Circle().fill(Color.red.opacity(brightness))
                    .shadow(color: .red.opacity(brightness * 0.28), radius: 2)
            }
            .frame(width: 4, height: 4)
            .accessibilityHidden(true)
    }

    private func navigationTile(_ title: String, subtitle: String? = nil, active: Bool,
                                dimmed: Bool = false, activity: UInt8? = nil,
                                action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 4) {
                if let subtitle {
                    Text(subtitle).font(.system(size: 9, weight: .medium))
                        .foregroundStyle(active ? LXRStyle.accent : LXRStyle.muted)
                }
                Text(title).font(.system(size: 11, weight: .semibold))
                    .lineLimit(1).minimumScaleFactor(0.8)
                    .foregroundStyle(dimmed ? LXRStyle.muted :
                                     active && subtitle == nil ? LXRStyle.accent : LXRStyle.text)
            }
            .padding(.horizontal, 5)
            .frame(maxWidth: .infinity).frame(height: LXRLayout.navigationTileHeight)
            .background(active ? LXRStyle.header : LXRStyle.panel)
            .overlay(Rectangle().strokeBorder(active ? LXRStyle.accent : LXRStyle.line, lineWidth: 1))
            .overlay(alignment: .topLeading) {
                if let activity {
                    activityLED(activity)
                        .padding(4)
                        .allowsHitTesting(false)
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(active ? .isSelected : [])
    }
    private var soundBrowser: some View {
        HStack(spacing: 4) {
            caption("BANK")
            LXRPopup(label: "Sound bank", items: ComponentLibrary.banks.map { ($0, $0) },
                     selection: Binding(get: { audio.soundBank }, set: { audio.selectSoundBank($0) }),
                     menuMinimumWidth: 56)
                .frame(width: 56)
                .help("Sound bank · A–H")
            Button("‹") { audio.stepSound(-1) }.accessibilityLabel("Previous sound")
            LXRPopup(label: "Load Sound", items: audio.soundChoices.map { (Optional($0.url), $0.name) },
                     selection: Binding(get: { audio.selectedSoundURL }, set: { audio.selectSound($0) }),
                     compactTitle: audio.soundTitle, prepare: audio.prepareSounds,
                     preview: audio.previewSound, stopPreview: audio.endSoundPreview)
                .frame(width: 142)
                .help("Load Sound · Browse compatible sounds in this bank")
            Button("›") { audio.stepSound(1) }.accessibilityLabel("Next sound")
            Button("SAVE SOUND") { audio.saveComponent(nil) }
        }
        .buttonStyle(LXRButtonStyle())
        .fixedSize(horizontal: true, vertical: false)
        .disabled(audio.editingScene || !audio.sharedLibraryAvailable)
    }

    private var soundEditor: some View {
        VStack(spacing: 8) {
            HStack(spacing: 8) {
                Rectangle().fill(LXRStyle.accent).frame(width: 5,height: 21)
                Text("VOICE \(audio.selected+1) / \(audio.voiceName(audio.selected).uppercased())")
                    .font(.system(size: 13, weight: .semibold)).lineLimit(1)
                caption("ENGINE")
                let order = Array(0..<6) + [Int(TKC_ENGINE), Int(ACP_ENGINE), Int(MH_ENGINE), Int(ASP_ENGINE)]
#if FREAKIT_EURO_STANDARD
                let choices = audio.engineChoices(order + [Int(ASB_ENGINE)])
#else
                let choices = audio.engineChoices(order)
#endif
                LXRPopup(label: "Engine", items: choices.map { engine in
                    (engine, engine == Int(RACK_CHOICE_CLAP4) ? "AV Clap" : rack_safe_profile() != 0 && engine == Int(ACP_ENGINE)
                        ? (rack_flexible_layout() != 0 || audio.selected == 3 ? "AV Snare" : "AV Clap") : audio.names[engine])
                },
                         selection: Binding(get: { audio.selectedEngineChoice }, set: { audio.chooseEngine($0) }),
                         placeholder: audio.voiceName(audio.selected))
                    .frame(width: 156).disabled(audio.editingScene).lockedForStock(audio.stockKit != nil)
                soundBrowser
                MidiQuickControls(audio: audio).disabled(audio.editingScene).lockedForStock(audio.stockKit != nil)
                Spacer(minLength: 0)
            }.padding(.horizontal, 10).frame(height: 34).background(LXRStyle.header)
            soundGrid
        }.disabled(!audio.storageReady)
    }

    private var soundGrid: some View {
        GeometryReader { geometry in
            let gap = LXRLayout.gap
            let width = (geometry.size.width - 2 * gap) / 3
            let height = (geometry.size.height - 2 * gap) / 3
            let size = CGSize(width: width, height: height)
            let parameters = audio.soundEditSections(for: audio.selected)
            Grid(horizontalSpacing: gap, verticalSpacing: gap) {
                GridRow {
                    soundSection(.oscillator, title: "OSC", parameters[.oscillator] ?? [], size: size)
                    soundSection(.amplitude, title: "AEG", parameters[.amplitude] ?? [], size: size)
                    soundSection(.modulation, title: "MOD", parameters[.modulation] ?? [], size: size)
                }
                GridRow {
                    soundSection(.fm, title: "FM", parameters[.fm] ?? [], size: size)
                    soundSection(.click, title: "CLICK", parameters[.click] ?? [], size: size)
                    soundSection(.filter, title: "FILTER", parameters[.filter] ?? [], size: size)
                }
                GridRow {
                    soundPanel("MODULATION", size: size) { soundModulationMatrix }
                    soundPanel("FX SEND", size: size) {
                        VStack(spacing: 0) {
#if !FREAKIT_EURO_STANDARD
                            sendControls(for: audio.selected, labelWidth: 108, valueWidth: 59)
#endif
                            LXRParameterControl(audio: audio, parameter: audio.duckDepthParameter(audio.selected),
                                                labelWidth: 108, valueWidth: 59)
#if FREAKIT_EURO_STANDARD
                            sendControls(for: audio.selected, labelWidth: 108, valueWidth: 59)
#endif
                        }
                        .padding(.top, LXRLayout.voiceSelectorHeight + 3)
                    }
                    soundPanel("MIX", size: size) { soundMix(parameters[.mix] ?? []) }
                }
            }
        }
    }

    private func soundPanel<Content: View>(_ title: String, size: CGSize, dimmed: Bool = false,
                                            @ViewBuilder content: () -> Content) -> some View {
        LXRPanel(title: title, fillHeight: true, accented: true, dimmed: dimmed,
                 headingHeight: LXRLayout.voiceHeading, headingFontSize: 12) {
            content().padding(.horizontal, 7)
        }
        .frame(width: size.width, height: size.height)
    }

    // Each entry is one fixed cell. Alternatives occupy the same role in different engines.
    private func voicePositions(_ section: SoundEditSection) -> (choices: [[String]], knobs: [[String]]) {
        if audio.engines[audio.selected] == Int(ASP_ENGINE) {
            switch section {
            case .oscillator: return ([], [["Pitch"], ["Start"], ["End"]])
            case .amplitude: return ([], [["Attack"], ["Decay"]])
            case .modulation: return ([], [["Pitch amount"], ["Pitch decay"]])
            default: break
            }
        }
#if FREAKIT_EURO_STANDARD
        if audio.engines[audio.selected] == Int(ASB_ENGINE) {
            switch section {
            case .oscillator: return ([["Waveform"], ["Octave"]], [["Pitch"], ["SUB"]])
            case .amplitude: return ([], [["Attack"], ["Decay"], ["Sustain"], ["Release"]])
            case .modulation: return ([["Pitch direction"]], [["Bend depth"], ["Bend time"], ["Bend curve"]])
            default: break
            }
        }
#endif
        if audio.engines[audio.selected] == Int(TKC_ENGINE) {
            switch section {
            case .oscillator: return ([["Waveform"]], [["Pitch"]])
            case .modulation: return ([], [["Pitch depth"], ["Pitch decay"], ["Pitch curve"]])
            default: break
            }
        }
        if isModularHat {
            switch section {
            case .oscillator: return ([["Source"]], [["Pitch"], ["Tone"], ["HPF"]])
            case .amplitude: return ([], [["Hold"], ["Decay"], ["Open Decay"]])
            case .modulation: return ([], [["Body"], ["Closed volume"], ["Open volume"]])
            default: break
            }
        }
        if audio.engines[audio.selected] == Int(ACP_ENGINE) {
            switch section {
            case .oscillator: return ([], [["Snare Mix"], ["Decay Time"], ["Gate Time"], ["Gate Amount"]])
            case .amplitude: return ([], [["Clap Pitch"], ["Clap Spacing"], ["Accent"], ["Clap Tone"], ["Clap Room"]])
            case .modulation: return ([], [["Body Pitch"], ["Head Shape"], ["Snare Body"]])
            case .fm: return ([], [["Wires"], ["Noise Pitch"]])
            case .click: return ([], [["Snare Snap"], ["Snare Tone"]])
            default: break
            }
        }
        switch section {
        case .oscillator:
            return ([["Waveform", "Source"], ["Pitch direction"]],
                    [["Pitch"], ["Fine tune", "Pitch depth", "Tone"], ["Pulse width", "Pitch decay"], ["Pitch curve", "Noise frequency"],
                     ["Noise mix"]])
        case .amplitude:
            return ([], [["Attack", "Hold"], ["Decay", "Closed decay"], ["Slope", "Amp curve"],
                         ["Repeat", "Release", "Open decay", "Transient"], ["FAT"]])
        case .modulation:
            return ([["Velocity → volume"]], [["Pitch decay", "Low"], ["Slope", "LowCut"], ["Pitch amount"]])
        case .fm:
            return ([["Waveform", "Mod 1 waveform", "Drive type"], ["FM / Mix", "Mod 2 waveform", "Low cut routing"], ["Drive symmetry"], ["Mix boost"]],
                    [["FM amount", "Mod 1 pitch", "Drive"], ["FM pitch", "Mod 2 pitch", "Drive mix"],
                     ["Mod 1 gain", "Drive low cut"], ["Mod 2 gain", "Drive high cut"], ["Saturation"]])
        case .click:
            return ([["Transient", "Clip mode", "Attack type"], ["Post compensation"]],
                    [["Transient level", "Clip amount", "Attack"], ["Transient pitch", "Extra wet gain", "Attack pitch"],
                     ["Body"]])
        case .filter:
            return ([["Filter type"]], [["Cutoff"], ["Cutoff Offset"], ["Resonance"], ["Filter drive"],
                                        ["Env Attack"], ["Env Decay"], ["Env Amount"]])
        case .mix:
            return ([["Output"]], [["Volume"], ["Pan"], ["Sample rate"], ["Drive"]])
        }
    }

    private func voiceSlots(_ names: [[String]], in parameters: [SoundParameter]) -> [SoundParameter?] {
        names.map { labels in
            parameters.first { labels.contains($0.label) }
        }
    }

    private func soundSection(_ section: SoundEditSection, title: String, _ parameters: [SoundParameter],
                              size: CGSize) -> some View {
        let positions = voicePositions(section)
        let choices = voiceSlots(Array(positions.choices.prefix(2)), in: parameters.filter { !$0.options.isEmpty })
        let rows: [SoundParameter?]
        if let index = parameters.first?.clapIndex, rack_acp_panel_position(UInt32(index)) >= 0 {
            // Keep empty knob positions, including AEG 2 on AV Snare.
            rows = (0..<4).map { knob in
                parameters.first { parameter in
                    guard let id = parameter.clapIndex else { return false }
                    return Int(rack_acp_panel_position(UInt32(id))) == 4 * section.rawValue + knob
                }
            }
        } else {
            rows = voiceSlots(positions.knobs, in: parameters.filter { $0.options.isEmpty })
        }
        let placed = Set((choices + rows).compactMap { $0?.id })
        let additionalRows = parameters.filter { !placed.contains($0.id) && $0.options.isEmpty }
        let orderedRows = rows + additionalRows.map(Optional.some)
        let filterRows = Array(orderedRows.prefix(8))
        let visibleRows = Array(orderedRows.compactMap { $0 }.prefix(8))
        let visibleIDs = placed.union(section == .filter ? filterRows.compactMap { $0?.id } : visibleRows.map(\.id))
        var extras = parameters.filter { !visibleIDs.contains($0.id) }
        if let stock = audio.stockKit {
            let channel = audio.selected
            let placed = Set(voice.map(\.id))
            let prefix = ["OSC", "Amp", "Mod", "FM", "Transient", "Filter", "Mix"][section.rawValue] + " · "
            let missing = StockKit.controls.filter { $0.group == channel && $0.label.hasPrefix(prefix) && !placed.contains($0.id) }
            extras += missing.compactMap { stock.editorParameter($0.id, label: String($0.label.dropFirst(prefix.count))) }
            if section == .oscillator, let cv = stock.editorParameter(221 + channel, label: "Pitch CV") { extras.append(cv) }
            if section == .modulation {
                extras += [(143 + channel, "Velocity amount"), (149 + channel, "Velocity destination")].compactMap {
                    stock.editorParameter($0.0, label: $0.1)
                }
            }
        }
        return soundPanel(title, size: size, dimmed: parameters.isEmpty) {
            VStack(alignment: .leading, spacing: 3) {
                if section == .amplitude {
                    if !parameters.isEmpty { envelope.background(LXRStyle.background) }
                } else {
                    voiceChoices(choices, sample: section == .oscillator && audio.engines[audio.selected] == Int(ASP_ENGINE))
                }
                if section == .filter {
                    splitVoiceRows(filterRows, labelWidth: 70, valueWidth: 29)
                } else if visibleRows.count > 4 {
                    let hasUnits = visibleRows.contains { $0.technoIndex != nil || $0.modularHatIndex != nil || $0.clapIndex != nil }
                    splitVoiceRows(visibleRows.map(Optional.some), labelWidth: 95, valueWidth: hasUnits ? 46 : 29)
                } else if additionalRows.isEmpty && rows.dropFirst(4).allSatisfy({ $0 == nil }) {
                    voiceRows(Array(rows.prefix(4)))
                } else {
                    voiceRows(visibleRows.map(Optional.some))
                }
            }
        }
        .overlay(alignment: .topTrailing) {
            if !extras.isEmpty {
                VoiceExtraControls(audio: audio, section: title, parameters: extras)
                    .padding(.trailing, 7).frame(height: LXRLayout.voiceHeading)
            }
        }
    }

    private var sampleChoice: some View {
        let filename = audio.sampleLabel
        return HStack(spacing: 6) {
            caption("WAV")
            Button(action: audio.chooseSample) {
                HStack(spacing: 7) {
                    Image(systemName: "folder").foregroundStyle(LXRStyle.muted)
                    Text(filename).lineLimit(1).truncationMode(.middle)
                }
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(LXRStyle.text)
                .padding(.horizontal, 8)
                .frame(maxWidth: .infinity, minHeight: LXRLayout.voiceSelectorHeight,
                       maxHeight: LXRLayout.voiceSelectorHeight, alignment: .leading)
                .background(LXRStyle.background)
                .overlay(Rectangle().strokeBorder(LXRStyle.line))
            }
            .buttonStyle(.plain).disabled(audio.editingScene).help(filename)
        }
    }

    private func voiceChoices(_ choices: [SoundParameter?], sample: Bool) -> some View {
        GeometryReader { geometry in
            let gap = 8.0
            let width = (geometry.size.width - gap) / 2
            HStack(spacing: gap) {
                ForEach(0..<2, id: \.self) { index in
                    Group {
                        if sample && index == 0 {
                            sampleChoice
                        } else if choices.indices.contains(index), let parameter = choices[index] {
                            HStack(spacing: 6) {
                                caption(parameter.label.uppercased())
                                LXRParameterControl(audio: audio, parameter: parameter, showsLabel: false)
                            }
                        } else {
                            Color.clear.accessibilityHidden(true)
                        }
                    }
                    .frame(width: width)
                }
            }
        }
        .frame(height: LXRLayout.voiceSelectorHeight)
    }

    private func splitVoiceRows(_ rows: [SoundParameter?], labelWidth: CGFloat, valueWidth: CGFloat) -> some View {
        HStack(alignment: .top, spacing: 7) {
            voiceRows(Array(rows.prefix(4)), labelWidth: labelWidth, valueWidth: valueWidth, fontSize: 12)
                .frame(maxWidth: .infinity)
            Rectangle().fill(LXRStyle.line).frame(width: 1, height: 4 * LXRLayout.parameterRow)
            voiceRows(Array(rows.dropFirst(4)), labelWidth: labelWidth, valueWidth: valueWidth, fontSize: 12)
                .frame(maxWidth: .infinity)
        }
    }

    private func voiceRows(_ parameters: [SoundParameter?], labelWidth: CGFloat = 108, valueWidth: CGFloat = 59,
                           fontSize: CGFloat = 13) -> some View {
        VStack(spacing: 0) {
            ForEach(parameters.indices, id: \.self) { index in
                if let parameter = parameters[index] {
                    LXRParameterControl(audio: audio, parameter: parameter,
                                        labelWidth: labelWidth, valueWidth: valueWidth, fontSize: fontSize)
                } else {
                    Color.clear.frame(height: LXRLayout.parameterRow).accessibilityHidden(true)
                }
            }
        }
    }

    private var soundModulationMatrix: some View {
        let width: CGFloat = 96
        return VStack(spacing: 7) {
            HStack(spacing: 9) {
                caption("SOURCE").frame(width: width, alignment: .leading)
                caption("AMOUNT").frame(maxWidth: .infinity, alignment: .leading)
                caption("DESTINATION").frame(width: width, alignment: .leading)
            }
            ForEach(0..<3, id: \.self) { slot in
                let controls = modulationControls(slot)
                HStack(spacing: 9) {
                    modulationCell("Source", parameters: controls).frame(width: width)
                    modulationCell("Amount", parameters: controls)
                    modulationCell("Destination", parameters: controls).frame(width: width)
                }
            }
        }
        .help("lf1–lf6 are shared LFOs. External CV inputs are 0 V in the editor. Set CV Save to Kit on the module to use the kit’s modulation matrix.")
    }

    @ViewBuilder private func modulationCell(_ label: String, parameters: [SoundParameter]) -> some View {
        if let parameter = parameters.first(where: { $0.label == label }) {
            let percent = label == "Amount"
            LXRParameterControl(audio: audio, parameter: percent ? percentAmount(parameter) : parameter,
                                showsLabel: false, valueWidth: 37)
        } else {
            Color.clear
        }
    }

    private func percentAmount(_ parameter: SoundParameter) -> SoundParameter {
        var result = parameter
        result.displaysPercent = true
        return result
    }

    private func soundMix(_ parameters: [SoundParameter]) -> some View {
        let positions = voicePositions(.mix)
        return VStack(spacing: 3) {
            HStack(spacing: 9) {
                if let output = parameters.first(where: { $0.label == "Output" }) {
                    hardwareOutput(output, inline: true)
                    if audio.plugin == nil { Color.clear.frame(maxWidth: .infinity).accessibilityHidden(true) }
                }
                dawOutput(for: audio.selected, compact: true, inline: true)
            }
            voiceRows(voiceSlots(positions.knobs, in: parameters))
        }
    }

    @MainActor private struct VoiceExtraControls: View {
        let audio: DrumAudio
        let section: String
        let parameters: [SoundParameter]
        private final class Presentation: ObservableObject {
            @Published var presented = false
        }
        @StateObject private var presentation = Presentation()

        var body: some View {
            Button("MORE") { presentation.presented.toggle() }
                .buttonStyle(.borderless)
                .font(.system(size: 10, weight: .semibold))
                .accessibilityLabel("More \(section) parameters")
                .popover(isPresented: $presentation.presented) {
                    VStack(alignment: .leading, spacing: 5) {
                        ForEach(parameters) { parameter in
                            LXRParameterControl(audio: audio, parameter: parameter)
                        }
                    }
                    .padding(12)
                    .frame(width: 330)
                }
        }
    }

    private var envelope: some View {
        if audio.engines[audio.selected] == Int(ASP_ENGINE) {
            return LXRShape(kind: .sample, attack: raw("Attack", in: 1), decay: raw("Decay", in: 1))
        }
#if FREAKIT_EURO_STANDARD
        if audio.engines[audio.selected] == Int(ASB_ENGINE) {
            return LXRShape(kind: .adsr, attack: raw("Attack", in: 1), decay: raw("Decay", in: 1),
                            sustain: raw("Sustain", in: 1), release: raw("Release", in: 1))
        }
#endif
        let hatHint = "Solid · closed hi-hat. Dashed · open hi-hat."
        if isTechnoKick {
            let duration = techno_kick_value(TK_DECAY.rawValue, UInt32(raw("Decay", in: 1)))
            let curve = techno_kick_value(TK_AMP_CURVE.rawValue, UInt32(raw("Amp curve", in: 1)))
            return LXRShape(kind: .envelope, traces: [.kick(decay: Double(duration), curve: Double(curve))],
                            padding: 120, hint: "Kick body envelope before click and transient processing.")
        }
        let controls = voice
        if isModularHat {
            func hat(_ index: UInt32) -> Double {
                guard let p = controls.first(where: { $0.modularHatIndex == Int(index) }) else { return 0 }
                return Double(modular_hat_value(index, UInt32(clamping: Int(audio.controlValue(p.id).rounded()))))
            }
            let traces = AEGTrace.hat(hold: hat(MH_BODY.rawValue), decay: hat(MH_TAIL.rawValue),
                                      openDecay: hat(MH_OPEN_DECAY.rawValue), pitch: hat(MH_PITCH.rawValue),
                                      source: Int(hat(MH_SOURCE.rawValue)))
            return LXRShape(kind: .envelope, traces: traces, padding: 35, hint: hatHint)
        }
        if audio.engines[audio.selected] == Int(ACP_ENGINE) {
            func value(_ index: Int) -> Double {
                guard let p = controls.first(where: { $0.clapIndex == index }) else { return 0 }
                return Double(acp_value(UInt32(index), UInt32(clamping: Int(audio.controlValue(p.id).rounded()))))
            }
            let trace = AEGTrace.percussion(decay: value(Int(ACP_DECAY_TIME)), hold: value(Int(ACP_GATE_TIME)),
                                             depth: value(Int(ACP_GATE_AMOUNT))/100, spacing: value(Int(ACP_CLAP_SPACING)),
                                             accent: value(Int(ACP_ACCENT))/100, room: value(Int(ACP_CLAP_ROOM))/100,
                                             body: value(Int(ACP_SNARE_BODY))/100)
            return LXRShape(kind: .envelope, traces: [trace], padding: 60, hint: "Illustrative decay, clap spacing and gate.")
        }
        let attack = raw("Attack", in: 1), slope = raw("Slope", in: 1)
        let repeats = Int(raw("Repeat", in: 1))
        let labels = hasOpenHat ? ["Closed decay","Open decay"] : ["Decay"]
        let traces = labels.map { AEGTrace.stock(attack: attack, decay: raw($0, in: 1), slope: slope, repeats: repeats) }
        return LXRShape(kind: .envelope, traces: traces, hint: hasOpenHat ? hatHint : "Amplitude envelope · normalized time")
    }

    private var lfoFxEditor: some View {
        GeometryReader { geometry in
            let gap = LXRLayout.gap
            let width = (geometry.size.width - 2 * gap) / 3
            let lfoPairs = audio.lfos.count / 2
            let lfoHeight: CGFloat = 208
            let duckHeight: CGFloat = 28
            let effectHeight = geometry.size.height - lfoHeight - duckHeight - 2 * gap
            VStack(spacing: gap) {
                HStack(spacing: gap) {
                    ForEach(0..<lfoPairs, id: \.self) { pair in
                        HStack(spacing: 0) {
                            lfoColumn(pair * 2)
                            Rectangle().fill(LXRStyle.line).frame(width: 1)
                            lfoColumn(pair * 2 + 1)
                        }
                        .frame(width: width, height: lfoHeight)
                        .background(LXRStyle.panel)
                        .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
                    }
                }
                duckControls.frame(height: duckHeight).lockedForStock(audio.stockKit != nil)
                HStack(spacing: gap) {
                    ForEach(availableFX, id: \.self) { bus in
                        fxRackPanel(bus, width: width)
                            .frame(width: width, height: effectHeight)
                            .lockedForStock(audio.stockKit != nil && bus != 0)
                    }
                }
            }
        }
        .padding(.vertical, 6)
        .padding(.horizontal, channelInset)
        .disabled(!audio.storageReady)
    }

    private func rackTitle(_ title: String, dimmed: Bool = false) -> some View {
        HStack(spacing: 8) {
            Rectangle().fill(dimmed ? LXRStyle.muted : LXRStyle.accent)
                .frame(width: 4, height: 14).rotationEffect(.degrees(15))
                .accessibilityHidden(true)
            Text(title).font(.system(size: 12, weight: .semibold)).tracking(1)
                .foregroundStyle(dimmed ? LXRStyle.muted : LXRStyle.heading)
        }
    }

    private func lfoColumn(_ index: Int) -> some View {
        let lfo = audio.lfos[index]
        return VStack(spacing: 0) {
            HStack {
                rackTitle("LFO \(index + 1)")
                if let stock = audio.stockKit {
                    Spacer()
                    let extras = [(121, "Amount"), (161, "Voice"), (167, "Destination"), (179, "Sync")].compactMap {
                        stock.editorParameter($0.0 + index, label: $0.1)
                    }
                    VoiceExtraControls(audio: audio, section: "LFO", parameters: extras)
                }
            }
                .padding(.horizontal, 12).frame(height: 28)
                .frame(maxWidth: .infinity, alignment: .leading).background(LXRStyle.header)
            VStack(spacing: 4) {
                lfoGraph(index, lfo: lfo)
                LXRParameterControl(audio: audio, parameter: lfo.waveform)
                voiceRows([lfo.frequency, lfo.phaseOffset], labelWidth: 79, valueWidth: 28, fontSize: 12)
                LXRParameterControl(audio: audio, parameter: lfo.retrigger)
            }
            .padding(.horizontal, 10).padding(.vertical, 6)
        }
        .frame(maxWidth: .infinity)
        .accessibilityElement(children: .contain)
        .accessibilityLabel("LFO \(index + 1)")
    }

    private func lfoGraph(_ index: Int, lfo: LFOParameters) -> some View {
        let waveform = Int(audio.controlValue(lfo.waveform.id))
        let phase = audio.controlValue(lfo.phaseOffset.id) / Double(max(1, lfo.phaseOffset.maximum))
        let rate = audio.controlValue(lfo.frequency.id) / Double(max(1, lfo.frequency.maximum))
        // Show the configured shape at a normalized time scale so very slow LFOs remain visible.
        let cycles = 1 + 4 * rate
        return Canvas { context, size in
            var grid = Path()
            for step in 1..<8 {
                let x = size.width * Double(step) / 8
                grid.move(to: CGPoint(x: x, y: 0))
                grid.addLine(to: CGPoint(x: x, y: size.height))
            }
            grid.move(to: CGPoint(x: 0, y: size.height / 2))
            grid.addLine(to: CGPoint(x: size.width, y: size.height / 2))
            context.stroke(grid, with: .color(LXRStyle.line.opacity(0.62)), lineWidth: 0.5)

            var trace = Path()
            for sample in 0...200 {
                let fraction = Double(sample) / 200
                let time = fraction * cycles + phase
                let p = time - floor(time)
                let value: Double
                switch waveform {
                case 0: value = (1 + sin(p * 2 * .pi)) / 2
                case 1: value = 1 - abs(2 * p - 1)
                case 2: value = p
                case 3: value = 1 - p
                case 4: value = p > 0.5 ? 1 : 0
                case 5: value = 0.5 + 0.37 * sin(7.7 * (floor(time) + 1) + Double(index) * 2.7)
                case 6: value = p * p * p
                case 7: value = pow(1 - p, 3)
                default: value = 0
                }
                let point = CGPoint(x: fraction * size.width, y: size.height * (0.86 - 0.72 * value))
                if sample == 0 { trace.move(to: point) } else { trace.addLine(to: point) }
            }
            var underTrace = trace
            underTrace.addLine(to: CGPoint(x: size.width, y: size.height))
            underTrace.addLine(to: CGPoint(x: 0, y: size.height))
            underTrace.closeSubpath()
            context.fill(underTrace, with: .color(LXRStyle.accent.opacity(0.05)))
            context.stroke(trace, with: .color(LXRStyle.accent), lineWidth: 1.8)
        }
        .frame(height: 38)
        .background(LXRStyle.background)
        .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
        .accessibilityLabel("LFO \(index + 1) waveform preview")
        .help("Preview of the current waveform, frequency and phase offset on a normalized time axis. Random steps are illustrative.")
    }

    private func fxPresetRow(_ bus: Int) -> some View {
        let title = audio.fxPresetTitle(bus)
        return HStack(spacing: 5) {
            Button("‹") { audio.stepFX(bus, by: -1) }.accessibilityLabel("Previous preset").disabled(title == nil)
            Button { audio.chooseComponent(bus) } label: {
                HStack {
                    Text(title ?? "Load FX").lineLimit(1)
                    Spacer()
                    Image(systemName: "chevron.down").font(.system(size: 9))
                }
            }
            Button("›") { audio.stepFX(bus, by: 1) }.accessibilityLabel("Next preset").disabled(title == nil)
            Button("SAVE FX") { audio.saveComponent(bus) }.disabled(title == nil)
        }
        .buttonStyle(LXRButtonStyle())
        .disabled(audio.editingScene)
        .frame(height: 24)
    }

    private func fxRackPanel(_ bus: Int, width: CGFloat) -> some View {
        let column = (width - 24) / 4
        let parameters = fxParameters(bus: bus)
        let selectors = parameters.filter { !$0.options.isEmpty }
        let amounts = parameters.filter(\.options.isEmpty)
        let title = fxTypeName(bus)
        let bypassed = fxIsBypassed(bus)
        let highlighted = ui.focusedFXBus == bus
        return VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 8) {
                rackTitle("FX \(fxNames[bus])", dimmed: audio.fxIsSilent(bus))
                Rectangle().fill(LXRStyle.line).frame(width: 1, height: 14)
                Text(title.uppercased()).font(.system(size: 12, weight: .semibold)).lineLimit(1)
                Spacer(minLength: 4)
                if bus == 0, let stock = audio.stockKit {
                    let extras = [(114, "Master sample rate"), (127, "Bank change"), (246, "Morph kit destination")].compactMap {
                        stock.editorParameter($0.0, label: $0.1)
                    }
                    VoiceExtraControls(audio: audio, section: "LXR Original kit", parameters: extras)
                }
                LXRChannelMuteSolo(audio: audio, channel: bus, effect: true)
                fxBypass(bus)
            }
            .padding(.horizontal, 12).frame(height: 28).background(LXRStyle.header)
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 12) {
                    if let type = fxHeader(bus, control: LXR_FX_TYPE, label: "FX Type") {
                        LXRParameterControl(audio: audio, parameter: type)
                    }
                    ForEach(selectors) { parameter in
                        LXRParameterControl(audio: audio, parameter: parameter)
                    }
                    if selectors.isEmpty { Color.clear.frame(maxWidth: .infinity).accessibilityHidden(true) }
                }
                .frame(height: 42)
                fxPresetRow(bus).lockedForStock(audio.stockKit != nil)
                HStack(spacing: 0) {
                    voiceRows([
                        fxHeader(bus, control: LXR_FX_RETURN, label: "Return Level"),
                        fxHeader(bus, control: LXR_FX_MIX, label: "Dry/Wet"),
                        audio.duckDepthParameter(6 + bus)
                    ], labelWidth: 87, valueWidth: 30, fontSize: 12)
                    .frame(width: 2 * column)
                    VStack(spacing: 5) {
                        if let output = fxHeader(bus, control: LXR_FX_OUTPUT, label: "Hardware Output") {
                            hardwareOutput(output, inline: true)
                        }
                        dawOutput(for: 6 + bus, compact: true, inline: true)
                    }
                    .padding(.leading, 10)
                    .frame(width: 2 * column, alignment: .trailing)
                }
                voiceRows(amounts.map(Optional.some))
                .opacity(bypassed ? 0.55 : 1)
            }
            .padding(.horizontal, 10).padding(.vertical, 4)
        }
        .frame(maxHeight: .infinity, alignment: .top)
        .background(LXRStyle.panel)
        .overlay {
            Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false)
            Rectangle().strokeBorder(LXRStyle.accent).opacity(highlighted ? 1 : 0).allowsHitTesting(false)
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel("FX \(fxNames[bus]) \(title)")
    }

    private func fxTypeName(_ bus: Int) -> String {
        let id = lxr_mac_fx_header(Int32(bus), LXR_FX_TYPE)
        let type = Int32(audio.controlValue(Int(id)))
        return lxr_mac_option(id, type).map { String(cString: $0) } ?? "Unknown"
    }

    private func fxIsBypassed(_ bus: Int) -> Bool {
        audio.controlValue(Int(lxr_mac_fx_header(Int32(bus), LXR_FX_BYPASS))) != 0
    }

    @ViewBuilder private func fxBypass(_ bus: Int) -> some View {
        if let parameter = fxHeader(bus, control: LXR_FX_BYPASS, label: "Bypass") {
            let bypassed = fxIsBypassed(bus)
            Button("BYPASS") { audio.binding(parameter).wrappedValue = bypassed ? 0 : 1 }
                .buttonStyle(LXRButtonStyle(active: bypassed))
                .disabled(audio.editingScene && !audio.canEditSceneParameter(parameter.id)).lockedForStock(audio.stockKit != nil)
                .accessibilityLabel("FX \(fxNames[bus]) Bypass")
                .accessibilityAddTraits(bypassed ? .isSelected : [])
                .contextMenu { mixerParameterActions(parameter) }
        }
    }

    private func modulationControls(_ slot: Int) -> [SoundParameter] {
        let parameters = section(8).filter { $0.label.hasPrefix("\(slot+1) ·") }
        return ["Source", "Destination", "Amount"].compactMap { name in
            if name == "Destination", audio.stockKit == nil { return audio.matrixDestination(channel: audio.selected, slot: slot) }
            guard let p = parameters.first(where: { $0.label.hasSuffix(" · \(name)") }) else { return nil }
            return SoundParameter(id: p.id, section: p.section, label: name, maximum: p.maximum, options: p.options)
        }
    }

    private func directFX(for channel: Int) -> Int? {
        let output = Int32(audio.controlValue(Int(lxr_mac_output_parameter(Int32(channel)))))
        if audio.stockKit != nil { return lxr_mac_is_direct_output(output, 0) != 0 ? 0 : nil }
        let directA = Int(audio.values[Int(lxr_mac_direct_a_parameter())] ?? 0)
        return fxNames.indices.first {
            lxr_mac_is_direct_output(output, Int32($0)) != 0 &&
                ($0 != 0 || directA & (1 << channel) != 0)
        }
    }

    private func sendControls(for channel: Int, labelWidth: CGFloat, valueWidth: CGFloat,
                              fontSize: CGFloat = 13) -> some View {
        let directBus = directFX(for: channel)
        return VStack(spacing: 0) {
            ForEach(availableFX, id: \.self) { bus in
                let direct = bus == directBus
                let id = lxr_mac_send_parameter(Int32(bus), Int32(channel))
                let parameter = SoundParameter(id: Int(id), section: 6, label: "Send \(fxNames[bus])",
                                               maximum: Int(lxr_mac_max(id)), options: [])
                if direct {
                    LXRHairline(label: parameter.label, value: .constant(100), range: 0...100,
                                labelWidth: labelWidth, valueWidth: valueWidth, fontSize: fontSize)
                        .opacity(audio.stockKit == nil ? 1 : 0.48)
                        .accessibilityLabel("FX \(fxNames[bus]) Direct")
                        .help("Direct routing to FX \(fxNames[bus]).")
                        .disabled(true)
                } else {
                    LXRParameterControl(audio: audio, parameter: parameter,
                                        labelWidth: labelWidth, valueWidth: valueWidth, fontSize: fontSize)
                }
            }
        }
    }

    private func refreshDAWOutputs(_ plugin: PluginSession) {
        var snapshot = DAWOutputs()
        snapshot.mode = max(0, plugin.parameter(DAWOutputs.modeID))
        snapshot.activeBuses = max(1, plugin.parameter(DAWOutputs.activeBusesID))
        snapshot.routes = snapshot.routes.indices.map { source in
            let destination = plugin.parameter(DAWOutputs.routeID(source))
            return DAWOutputs.busNames.indices.contains(Int(destination)) ? destination : 0
        }
        if snapshot != ui.dawOutputs { ui.dawOutputs = snapshot }
    }

    private func dawOutputMode(_ plugin: PluginSession) -> some View {
        HStack(spacing: 10) {
            caption("DAW OUTPUT MODE")
            LXRPopup(label: "DAW Output Mode", items: DAWOutputs.modeItems, selection: Binding(
                get: { ui.dawOutputs.mode },
                set: { mode in
                    plugin.setParameter(DAWOutputs.modeID, mode)
                    refreshDAWOutputs(plugin)
                }
            ))
            .frame(width: 142)
            if ui.dawOutputs.mode == 3 {
                caption("Stereo 1 / Mono 1–2 → Voice 1     Stereo 2 / Mono 3–4 → Voice 2")
            }
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 8)
    }

    private func hardwareOutput(_ output: SoundParameter, inline: Bool = false) -> some View {
        let parameter = SoundParameter(id: output.id, section: output.section, label: "Hardware Output",
                                       maximum: output.maximum, options: output.options, optionValues: output.optionValues)
        return HStack(spacing: 6) {
            if inline { caption("HARDWARE OUTPUT") }
            LXRParameterControl(audio: audio, parameter: parameter, showsLabel: !inline)
        }
        .frame(maxWidth: .infinity)
    }

    @ViewBuilder private func dawOutput(for source: Int, compact: Bool = false, inline: Bool = false) -> some View {
        if let plugin = audio.plugin {
            let owner = source < 6 ? "Voice \(source + 1)" : "FX \(fxNames[source - 6])"
            let directBus = source < 6 ? directFX(for: source) : nil
            let destination = ui.dawOutputs.routes[source]
            let inactive = directBus == nil && ui.dawOutputs.isInactive(destination)
            let name = DAWOutputs.busNames[Int(destination)]
            let warning = "Activate \(name) in the host. This signal uses Main Stereo until the output is active."
            let layout = inline ? AnyLayout(HStackLayout(spacing: 6))
                : AnyLayout(VStackLayout(alignment: .leading, spacing: 5))
            layout {
                caption(compact && inactive ? "DAW OUTPUT · USES MAIN" : "DAW OUTPUT",
                        color: compact && inactive ? LXRStyle.accent : LXRStyle.muted)
                if let bus = directBus {
                    let label = "Routed through FX \(fxNames[bus])"
                    caption(label.uppercased())
                        .multilineTextAlignment(.center)
                        .frame(maxWidth: .infinity, minHeight: 25)
                        .background(LXRStyle.background)
                        .overlay(Rectangle().strokeBorder(LXRStyle.line, lineWidth: 1))
                        .accessibilityLabel("\(owner) DAW Output. \(label)")
                        .help("Change the DAW Output of FX \(fxNames[bus]) to route this signal.")
                } else {
                    LXRPopup(label: "\(owner) DAW Output", items: DAWOutputs.busItems, selection: Binding(
                        get: { ui.dawOutputs.routes[source] },
                        set: { destination in
                            plugin.setParameter(DAWOutputs.routeID(source), destination)
                            refreshDAWOutputs(plugin)
                        }
                    ))
                    .accessibilityValue(name + (inactive ? ", inactive. Using Main Stereo" : ""))
                    .help(inactive ? warning : "Select the DAW output for \(owner).")
                    if inactive && !compact {
                        caption("INACTIVE → MAIN", color: LXRStyle.accent)
                            .help(warning)
                    }
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    private var mixerEditor: some View {
        GeometryReader { geometry in
            let gap = LXRLayout.gap
            let stripWidth = (geometry.size.width - 8 * gap) / 9
            VStack(spacing: gap) {
                if let plugin = audio.plugin {
                    HStack {
                        dawOutputMode(plugin)
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 8)
                    .frame(height: 28)
                }
                HStack(spacing: gap) {
                    ForEach(0..<(6 + availableFX.count), id: \.self) { source in
                        mixerStrip(source, width: stripWidth)
                            .lockedForStock(audio.stockKit != nil && source > 6)
                            .frame(width: stripWidth)
                    }
                }
            }
        }
        .disabled(!audio.storageReady)
    }

    private var duckControls: some View {
        HStack(spacing: 12) {
            rackTitle("DUCK")
            duckMenu("Source", .source, items: ["Off"] + (1...7).map { "Trig \($0)" } + (1...5).map { "CV \($0)" })
            duckMenu("Time", .tempo, items: ["TRIG", "BPM"])
                .help("TRIG estimates timing from the source. BPM follows the sequencer or DAW tempo.")
            duckRow("SHP", .shape).frame(width: 149)
                .help("Shape of the shared envelope, from sawtooth to square.")
            duckRow("Offset", .offset).frame(width: 174)
                .help("Negative opens earlier, positive opens later. Double-click to reset to zero.")
            duckMenu("Exclude voice", .excludedVoice, items: ["None"] + (0..<6).map {
                "V\($0 + 1) · \(audio.voiceName($0))"
            }, width: 178)
            .help("The selected voice retains its individual DCK and is excluded from Master DCK.")
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 12)
        .background(LXRStyle.panel)
        .overlay(Rectangle().strokeBorder(LXRStyle.line).allowsHitTesting(false))
    }

    private func duckMenu(_ label: String, _ field: DuckControl, items: [String], width: CGFloat = 82) -> some View {
        HStack(spacing: 5) {
            caption(label.uppercased())
            LXRPopup(label: label, items: items.enumerated().map { ($0.offset, $0.element) },
                     selection: Binding(get: { audio.duckValue(field) }, set: { audio.setDuck(field, $0) }))
                .frame(width: width)
        }
        .disabled(audio.editingScene)
    }

    private func duckRow(_ label: String, _ field: DuckControl) -> some View {
        let bipolar = field == .offset
        let limit = Double(DUCK_OFFSET_MAX)
        return LXRHairline(label: label, value: Binding(get: { Double(audio.duckValue(field)) },
                                                       set: { audio.setDuck(field, Int($0.rounded())) }),
                           range: bipolar ? -limit...limit : 0...100, referenceValue: bipolar ? 0 : nil,
                           labelWidth: MixerColumns.soundLabel, valueWidth: MixerColumns.value,
                           fontSize: MixerColumns.fontSize, onReset: { audio.setDuck(field, 0) },
                           secondaryPosition: bipolar ? 0 : nil)
            .disabled(audio.editingScene)
    }

    private enum MixerColumns {
        static let fontSize: CGFloat = 12
        private static let labelFont = NSFont.systemFont(ofSize: fontSize)
        static let soundLabel = width(of: [LXRLayout.sampleRateLabel], font: labelFont)
        static let sendLabel = width(of: ["Send A", "Send B", "Send C"], font: labelFont)
        static let value = width(of: ["127", "-64"], font: .monospacedDigitSystemFont(ofSize: fontSize, weight: .regular))

        private static func width(of strings: [String], font: NSFont) -> CGFloat {
            ceil(strings.map { ($0 as NSString).size(withAttributes: [.font: font]).width }.max() ?? 0)
        }
    }

    private func mixerStrip(_ source: Int, width: CGFloat) -> some View {
        let isVoice = source < 6
        let bus = max(0, source - 6)
        let parameters = isVoice ? audio.controls(for: source).filter { $0.section == 6 } : []
        let title = isVoice ? "VOICE \(source + 1)" : "FX \(fxNames[bus]) RETURN"
        let subtitle = isVoice ? audio.voiceName(source) : fxTypeName(bus)
        let silent = isVoice ? audio.channelIsSilent(source) : audio.fxIsSilent(bus)
        let level = isVoice ? parameters.first { $0.label == "Volume" } :
            fxHeader(bus, control: LXR_FX_RETURN, label: "Return Level")
        let output = isVoice ? parameters.first { $0.label == "Output" } :
            fxHeader(bus, control: LXR_FX_OUTPUT, label: "Hardware Output")
        return VStack(spacing: 0) {
            VStack(spacing: 3) {
                caption(title, color: isVoice ? LXRStyle.muted : LXRStyle.accent)
                Text(subtitle.uppercased())
                    .font(.system(size: 12, weight: .semibold)).lineLimit(1).minimumScaleFactor(0.78)
                    .foregroundStyle(silent ? LXRStyle.muted : LXRStyle.text)
            }
            .padding(.horizontal, 4)
            .frame(maxWidth: .infinity).frame(height: 40)
            .background(isVoice ? LXRStyle.header : Color(red: 0.19, green: 0.14, blue: 0.15))

            Group {
                if isVoice {
                    voiceRows(["Pan", "Sample rate", "Drive"].map { label in
                        parameters.first { $0.label.caseInsensitiveCompare(label) == .orderedSame }
                    }, labelWidth: MixerColumns.soundLabel, valueWidth: MixerColumns.value, fontSize: MixerColumns.fontSize)
                } else {
                    VStack(spacing: 5) {
                        LXRHairline(label: "Pan", value: audio.returnBinding(bus: bus, field: 0),
                                    range: 0...127, displayOffset: -Double(LXR_RETURN_PAN_CENTER),
                                    labelWidth: MixerColumns.soundLabel, valueWidth: MixerColumns.value, fontSize: MixerColumns.fontSize,
                                    onReset: { audio.returnBinding(bus: bus, field: 0).wrappedValue = Double(LXR_RETURN_PAN_CENTER) })
                            .disabled(audio.editingScene).lockedForStock(audio.stockKit != nil)
                        HStack(spacing: 4) {
                            fxBypass(bus).fixedSize(horizontal: true, vertical: false)
                            Button("EDIT FX") {
                                ui.highlightFX(bus)
                                audio.panel = 1
                            }
                            .buttonStyle(LXRButtonStyle())
                            .fixedSize(horizontal: true, vertical: false)
                            .accessibilityLabel("Edit FX \(fxNames[bus])")
                        }
                        .padding(.horizontal, -4)
                    }
                }
            }
            .padding(.horizontal, 7)
            .frame(height: 77)
            Group {
                if isVoice {
                    sendControls(for: source, labelWidth: MixerColumns.sendLabel, valueWidth: MixerColumns.value, fontSize: MixerColumns.fontSize)
                } else {
                    VStack(spacing: 0) {
                        ForEach(rack_safe_profile() == 0 ? availableFX : 0..<0, id: \.self) { destination in
                            let binding = audio.returnBinding(bus: bus, field: destination + 1)
                            LXRHairline(label: "Send \(fxNames[destination])", value: binding,
                                        range: 0...100, labelWidth: MixerColumns.sendLabel, valueWidth: MixerColumns.value, fontSize: MixerColumns.fontSize,
                                        onReset: { binding.wrappedValue = 0 })
                                .disabled(audio.editingScene)
                        }
                    }
                }
            }
            .padding(.horizontal, 7)
            .frame(height: 70)
            .background(.white.opacity(0.018))
            .overlay(alignment: .top) { Rectangle().fill(LXRStyle.line.opacity(0.65)).frame(height: 1) }
            .overlay(alignment: .bottom) { Rectangle().fill(LXRStyle.line.opacity(0.65)).frame(height: 1) }

            LXRParameterControl(audio: audio, parameter: audio.duckDepthParameter(source),
                                labelWidth: MixerColumns.sendLabel, valueWidth: 39, fontSize: MixerColumns.fontSize)
                .padding(.horizontal, 7)
                .frame(height: 26)

            if let level {
                MixerFader(parameter: level, owner: title, value: audio.binding(level),
                           trackHeight: audio.plugin == nil ? 102 : 74,
                           manualOverride: audio.isManuallyOverridden(level.id), reset: { audio.resetParameter(level) })
                    .padding(.top, 7)
                    .disabled(audio.editingScene && !audio.canEditSceneParameter(level.id)).lockedForStock(audio.stockKit != nil && !isVoice)
                    .overlay {
                        if audio.isSceneTarget(level.id) {
                            Rectangle().strokeBorder(LXRStyle.accent).allowsHitTesting(false)
                        }
                    }
                    .contextMenu { mixerParameterActions(level) }
            } else {
                Color.clear.frame(height: audio.plugin == nil ? 154 : 126).accessibilityHidden(true)
            }

            HStack(spacing: 5) {
                LXRChannelMuteSolo(audio: audio, channel: isVoice ? source : bus, effect: !isVoice)
                if isVoice {
                    Button("TRIG") { audio.selected = source; audio.trigger() }
                        .buttonStyle(LXRButtonStyle())
                        .accessibilityLabel("Trigger Voice \(source + 1)")
                }
            }
            .frame(height: 40)

            Spacer(minLength: 0)
            VStack(alignment: .leading, spacing: 5) {
                if let output { hardwareOutput(output) }
                dawOutput(for: source)
            }
            .padding(.horizontal, 9)
            .frame(height: audio.plugin == nil ? 49 : 98, alignment: .top)
        }
        .frame(maxHeight: .infinity, alignment: .top)
        .background(LXRStyle.panel)
        .overlay(Rectangle().strokeBorder(isVoice ? LXRStyle.line : Color(red: 0.34, green: 0.25, blue: 0.26))
            .allowsHitTesting(false))
        .accessibilityElement(children: .contain)
        .accessibilityLabel(title)
    }

    @ViewBuilder private func mixerParameterActions(_ parameter: SoundParameter) -> some View {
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

    private final class MixerFaderEntry: ObservableObject {
        @Published var showingEntry = false
        @Published var entered = ""
    }

    private struct MixerFader: View {
        let parameter: SoundParameter
        let owner: String
        @Binding var value: Double
        let trackHeight: CGFloat
        let manualOverride: Bool
        let reset: () -> Void
        @Environment(\.lxrSceneMorphPositions) private var morphPositions
        @StateObject private var entry = MixerFaderEntry()
        @FocusState private var focused: Bool
        private var displayPosition: Double { morphPositions[parameter.id] ?? value }

        var body: some View {
            VStack(spacing: 6) {
                HStack(spacing: 10) {
                    Text("Volume")
                    Text(readout(displayPosition))
                        .foregroundStyle(manualOverride ? LXRStyle.manualOverride :
                                         morphPositions[parameter.id] == nil ? LXRStyle.text : LXRStyle.accent)
                }
                .font(.system(size: 13, weight: .regular)).monospacedDigit()
                .frame(height: 18)
                GeometryReader { geometry in
                    let padding = LXRTrackInput.verticalInset
                    let length = trackHeight
                    let center = geometry.size.width / 2
                    let maximum = Double(max(1, parameter.maximum))
                    let fraction = min(1, max(0, displayPosition / maximum))
                    let capY = padding + (1 - fraction) * length
                    ZStack {
                        ticks(center: center, padding: padding, length: length)
                        RoundedRectangle(cornerRadius: 4).fill(Color(white: 0.046))
                            .overlay(RoundedRectangle(cornerRadius: 4).strokeBorder(.black.opacity(0.7)))
                            .frame(width: 7.5, height: length)
                            .position(x: center, y: geometry.size.height / 2)
                        RoundedRectangle(cornerRadius: 2).fill(manualOverride ? LXRStyle.manualOverride : LXRStyle.accent)
                            .frame(width: 3.75, height: fraction * length)
                            .position(x: center, y: padding + length - fraction * length / 2)
                        cap.position(x: center, y: capY)
                    }
                    .overlay {
                        LXRTrackInput(fraction: value / maximum, focus: { focused = true },
                                      setFraction: { set($0 * maximum) }, doubleClick: doubleClick,
                                      vertical: .init(capFraction: fraction, maximum: maximum))
                            .accessibilityHidden(true)
                    }
                }
                .frame(height: trackHeight + 28)
            }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("\(owner) \(parameter.label)")
            .accessibilityValue(readout(displayPosition))
            .accessibilityAdjustableAction { direction in
                set(value + (direction == .increment ? 1 : -1))
            }
            .accessibilityAction { openEntry() }
            .accessibilityAction(named: Text("Reset to Default")) { reset() }
            .help("Drag to adjust \(parameter.label). Hold Shift for finer control. Double-click to reset. Option-double-click for numeric entry.")
            .focusable()
            .focused($focused)
            .focusEffectDisabled()
            .onKeyPress(keys: [.upArrow, .downArrow, .home, .end, .pageUp, .pageDown]) { press in
                switch press.key {
                case .upArrow: set(value + 1)
                case .downArrow: set(value - 1)
                case .home: set(0)
                case .end: set(Double(parameter.maximum))
                case .pageUp: set(value + 10)
                case .pageDown: set(value - 10)
                default: return .ignored
                }
                return .handled
            }
            .popover(isPresented: $entry.showingEntry) {
                VStack(alignment: .leading, spacing: 10) {
                    Text(parameter.label).font(.headline)
                    TextField("Value", text: $entry.entered)
                        .textFieldStyle(.roundedBorder)
                        .onSubmit { commitEntry() }
                    HStack {
                        Button("Cancel") { entry.showingEntry = false }.keyboardShortcut(.cancelAction)
                        Spacer()
                        Button("Apply") { commitEntry() }.keyboardShortcut(.defaultAction)
                            .disabled(enteredRaw == nil)
                    }
                }
                .padding().frame(width: 190)
            }
        }

        private var enteredRaw: Double? {
            let digits = entry.entered.trimmingCharacters(in: .whitespaces)
                .replacingOccurrences(of: "%", with: "")
                .replacingOccurrences(of: ",", with: ".")
            guard let display = Double(digits), display.isFinite, parameter.displayRange.contains(display) else { return nil }
            return (display - Double(parameter.displayOffset)) / parameter.displayScale
        }

        private func openEntry() {
            entry.entered = readout(value)
            entry.showingEntry = true
        }

        private func doubleClick(option: Bool) {
            if option { openEntry() } else { reset() }
        }

        private func commitEntry() {
            guard let enteredRaw else { return }
            set(enteredRaw)
            entry.showingEntry = false
        }

        private func ticks(center: CGFloat, padding: CGFloat, length: CGFloat) -> some View {
            Canvas { context, _ in
                for index in 0...16 {
                    let major = index.isMultiple(of: 4)
                    let y = padding + length * CGFloat(index) / 16
                    let near: CGFloat = major ? 28 : 30
                    let far: CGFloat = major ? 37 : 34
                    var marks = Path()
                    marks.move(to: CGPoint(x: center - far, y: y))
                    marks.addLine(to: CGPoint(x: center - near, y: y))
                    marks.move(to: CGPoint(x: center + near, y: y))
                    marks.addLine(to: CGPoint(x: center + far, y: y))
                    context.stroke(marks, with: .color(LXRStyle.muted.opacity(major ? 0.8 : 0.45)), lineWidth: 0.5)
                    if major {
                        let top = parameter.maximum
                        let step = (top + 1).isMultiple(of: 4) ? (top + 1) / 4 : top / 4
                        let raw = index == 0 ? top : (4 - index / 4) * step
                        context.draw(Text("\(raw)").font(.system(size: 10)).foregroundStyle(LXRStyle.muted),
                                     at: CGPoint(x: center - far - 5, y: y), anchor: .trailing)
                    }
                }
            }
            .allowsHitTesting(false)
        }

        private var cap: some View {
            RoundedRectangle(cornerRadius: 2)
                .fill(Color(white: 0.47))
                .frame(width: 40, height: 14)
                .allowsHitTesting(false)
        }

        private func readout(_ raw: Double) -> String {
            parameter.sceneReadout(UInt8(clamping: Int(raw.rounded())))
        }

        private func set(_ raw: Double) {
            let next = min(Double(parameter.maximum), max(0, raw.rounded()))
            if next != value { value = next }
        }
    }

    private func fxHeader(_ bus: Int, control: LxrFxControl, label: String) -> SoundParameter? {
        let id = Int(lxr_mac_fx_header(Int32(bus), control))
        guard var parameter = audio.master.first(where: { $0.id == id }) else { return nil }
        parameter = SoundParameter(id: id, section: parameter.section, label: label, maximum: parameter.maximum,
                                   options: parameter.options, optionValues: parameter.optionValues,
                                   displayCenter: parameter.displayCenter, displaysPercent: parameter.displaysPercent,
                                   displayScale: parameter.displayScale)
        return parameter
    }

    private func fxParameters(bus: Int) -> [SoundParameter] {
        if bus == 0, let stock = audio.stockKit { return stock.effectControls }
        let bus = Int32(bus)
        let typeID = lxr_mac_fx_header(bus, LXR_FX_TYPE)
        let type = Int32(audio.controlValue(Int(typeID)))
        let delay = lxr_mac_fx_module_id(type).map { String(cString: $0) } == "lxr.fx.delay"
        return (0..<6).compactMap { index -> SoundParameter? in
            if delay && index == 2 { return nil }
            let id = lxr_mac_fx_control_id(bus, type, Int32(index))
            guard let label = lxr_mac_fx_control_label(type, Int32(index)),
                  let control = audio.master.first(where: { $0.id == Int(id) }) else { return nil }
            let name = delay && index == 3 ? "Tone" : String(cString: label)
            if delay && index == 1 {
                return SoundParameter(id: control.id, section: control.section, label: "Time",
                                      maximum: 127, options: [], delayModeID: Int(lxr_mac_fx_control_id(bus, type, 0)))
            }
            if index == 5 {
                return SoundParameter(id: control.id, section: control.section, label: "Stereo ms",
                                      maximum: 30, options: [])
            }
            // The six-position selector is shared with Ratio on the compressor.
            let choices = name == "Low Cut" ? ["Off", "80 Hz", "120 Hz", "180 Hz", "250 Hz", "400 Hz"] : control.options
            return SoundParameter(id: control.id, section: control.section, label: name,
                                  maximum: control.maximum, options: choices, optionValues: control.optionValues,
                                  displayCenter: control.displayCenter, displaysPercent: control.displaysPercent,
                                  displayScale: control.displayScale)
        }
    }

    private func editorUtility(_ utility: EditorUtility) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            switch utility {
            case .status:
                Text("Editor Status").font(.headline)
                Grid(alignment: .leading, horizontalSpacing: 18, verticalSpacing: 9) {
                    GridRow {
                        Text("Mode").foregroundStyle(.secondary)
                        Text(audio.stockKit == nil ? "FREAKIT Eurorack" : "LXR ORIGINAL")
                    }
                    GridRow {
                        Text("Project").foregroundStyle(.secondary)
                        Text((audio.usingEditorKits ? "Local · " : "External · ") + (audio.kitFolder?.projectTitle ?? "No project"))
                            .lineLimit(2).truncationMode(.middle)
                    }
                    GridRow {
                        Text("Kit").foregroundStyle(.secondary)
                        Text(audio.currentFile?.shortTitle ?? audio.kitName)
                    }
                    GridRow {
                        Text("Status").foregroundStyle(.secondary)
                        Text(audio.dirty ? "Unsaved changes" : audio.currentFile == nil ? "Not saved" : "Saved")
                            .foregroundStyle(audio.dirty ? LXRStyle.accent : LXRStyle.text)
                    }
                }.textSelection(.enabled)
                if !audio.usingEditorKits, let url = audio.currentFile?.url {
                    Text(url.path).font(.caption).foregroundStyle(.secondary).textSelection(.enabled)
                }
                if audio.plugin != nil {
                    Text("Project state is saved by the VST3 host.").foregroundStyle(.secondary)
                }
                Divider()
                HStack {
                    Button("Credits…") { ui.utility = .credits }.buttonStyle(.link)
                    Spacer()
                    Link("Freaksaver ↗", destination: URL(string: "https://www.freaksaver.cz/pages/freakit")!)
                }
            case .credits:
                let bundle = Bundle(for: EditorRelease.self)
                let version = bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
                let beta = bundle.object(forInfoDictionaryKey: "FreakitBeta") as? Bool ?? false
                Text((audio.plugin == nil ? "Freakit Editor " : "Freakit VST3 ") + version + (beta ? " Beta" : "")).font(.headline)
                Text("Adam Vandal / Freaksaver")
                Text("Based on the LXR DRUM Eurorack firmware by Erica Synths and Sonic Potions.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Divider()
                HStack {
                    Link("Freakit website ↗", destination: URL(string: "https://www.freaksaver.cz/pages/freakit")!)
                    Spacer()
                    Link("GNU GPL v3 ↗", destination: URL(string: "https://www.gnu.org/licenses/gpl-3.0.en.html")!)
                }
#if !LXR_PLUGIN
                Link("Report a bug on GitHub ↗", destination: URL(string: "https://github.com/Freaksaver/FREAKIT-Eurorack/issues/new?template=02-editor-bug.yml")!)
#endif
            }
        }
        .padding(14).frame(width: 350, alignment: .leading)
    }
    private func caption(_ text: String,color: Color = LXRStyle.muted) -> some View {
        Text(text).font(.system(size: 9,weight: .medium)).foregroundStyle(color).lineLimit(2)
    }

}

enum CardBackup {
    static func copy(source: URL, parent: URL, progress: (Int) -> Void) throws -> URL {
        let fm = FileManager.default
        let root = source.standardizedFileURL.resolvingSymlinksInPath()
        let folder = parent.standardizedFileURL.resolvingSymlinksInPath()
        try VirtualSD.ensureLocalExport(folder)
        guard root.path != "/", try SoundBank.directoryExists(root), try SoundBank.directoryExists(folder),
              root.path != folder.path, !folder.path.hasPrefix(root.path + "/") else {
            throw StockKit.Failure("Choose a destination outside the source.")
        }
        var relation = FileManager.URLRelationship.other
        try fm.getRelationship(&relation, ofDirectoryAt: root, toItemAt: folder)
        guard relation == .other else { throw StockKit.Failure("Choose a destination outside the source.") }
        let date = DateFormatter()
        date.locale = Locale(identifier: "en_US_POSIX")
        date.dateFormat = "yyyy-MM-dd HH-mm-ss"
        let target = folder.appendingPathComponent("Freakit SD " + date.string(from: Date()))
        let staging = folder.appendingPathComponent(".freakit-backup-" + UUID().uuidString)
        try fm.createDirectory(at: staging, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: staging) }
        let volumeMetadata: Set<String> = [".Spotlight-V100", ".Trashes", ".fseventsd",
                                           ".TemporaryItems", ".DocumentRevisions-V100", ".VolumeIcon.icns"]
        var count = 0
        func visit(_ input: URL, _ output: URL) throws {
            let entries = try fm.contentsOfDirectory(at: input, includingPropertiesForKeys: [])
            for item in entries {
                try Task.checkCancellation()
                // Skip protected macOS metadata before requesting attributes or entering a directory.
                let name = item.lastPathComponent
                if name == ".DS_Store" || name.hasPrefix("._") || (input == root && volumeMetadata.contains(name)) {
                    continue
                }
                let destination = output.appendingPathComponent(name)
                let info = try item.resourceValues(forKeys: [.isDirectoryKey, .isRegularFileKey, .isSymbolicLinkKey])
                if info.isSymbolicLink == true {
                    try fm.copyItem(at: item, to: destination)
                } else if info.isDirectory == true {
                    try fm.createDirectory(at: destination, withIntermediateDirectories: false)
                    try visit(item, destination)
                } else if info.isRegularFile == true {
                    try fm.copyItem(at: item, to: destination)
                    guard fm.contentsEqual(atPath: item.path, andPath: destination.path) else {
                        throw StockKit.Failure("Verification failed for " + item.path)
                    }
                } else { throw StockKit.Failure("Cannot copy " + item.path) }
                count += 1
                if count == 1 || count % 32 == 0 { progress(count) }
            }
        }
        try visit(root, staging)
        try Task.checkCancellation()
        try fm.moveItem(at: staging, to: target)
        return target
    }
}

#if !LXR_PLUGIN
@MainActor private final class LibraryTransfer: ObservableObject, Identifiable {
    let id = UUID()
    let url: URL
    let restoring: Bool

    private var started = false
    @Published private(set) var finished = false
    @Published private(set) var failure: String?

    init(url: URL, restoring: Bool) {
        self.url = url
        self.restoring = restoring
    }

    func run(_ audio: DrumAudio) async {
        guard !started else { return }
        started = true
        do { try await audio.transferLibrary(at: url, restoring: restoring) }
        catch { failure = error.localizedDescription }
        finished = true
    }

    static func choose(restoring: Bool) -> LibraryTransfer? {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.canCreateDirectories = !restoring
        panel.title = restoring ? "Restore Library" : "Back Up Library"
        panel.prompt = restoring ? "Continue" : "Back Up"
        panel.message = restoring ? "Choose a Freakit library backup folder."
            : "Choose where to back up saved local projects, kits, sound and FX presets, WAV files, MIDI presets and patterns."
        guard panel.runModal() == .OK, let folder = panel.url else { return nil }
        if restoring {
            guard let backup = VirtualSD.libraryArchive(at: folder) else {
                let alert = NSAlert()
                alert.messageText = "Choose a backup created with Back Up Library."
                alert.runModal()
                return nil
            }
            guard KitConfirmation.ask("Restore “\(backup.lastPathComponent)”?",
                detail: "Merge with your local library. Projects with matching names are added as numbered copies. You’ll be asked before replacing files.",
                action: "Restore") else { return nil }
            return LibraryTransfer(url: backup, restoring: true)
        }
        let date = DateFormatter()
        date.locale = Locale(identifier: "en_US_POSIX")
        date.dateFormat = "yyyy-MM-dd HH-mm-ss"
        let name = "Freakit Library " + date.string(from: Date())
        return LibraryTransfer(url: folder.appendingPathComponent(name, isDirectory: true), restoring: false)
    }
}

private struct LibraryTransferPanel: View {
    let audio: DrumAudio
    @ObservedObject var transfer: LibraryTransfer
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text(transfer.restoring ? "Restore Library" : "Back Up Library").font(.headline)
            if transfer.finished {
                Text(transfer.failure ?? (transfer.restoring ? "Library restored." : "Backup complete · " + transfer.url.lastPathComponent))
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                HStack {
                    if transfer.failure == nil && !transfer.restoring {
                        Button("Show in Finder") { NSWorkspace.shared.activateFileViewerSelecting([transfer.url]) }
                    }
                    Spacer()
                    Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
                }
            } else {
                ProgressView(transfer.restoring ? "Restoring saved data…" : "Backing up saved data…")
                    .progressViewStyle(.linear)
            }
        }
        .padding(20).frame(width: 440).interactiveDismissDisabled(!transfer.finished)
        .task { await transfer.run(audio) }
    }
}
#endif

@MainActor private final class BackupSelection: ObservableObject {
    @Published var source: URL?
    @Published var parent: URL?
    @Published var result: URL?
    @Published var message = "Select the card root and a destination on your Mac."
    @Published var job: Task<URL, Error>?

}

private struct CardBackupPanel: View {
    let audio: DrumAudio
    @Environment(\.dismiss) private var dismiss
    @StateObject private var model = BackupSelection()
    private func pick(_ title: String, _ selected: Binding<URL?>, canCreate: Bool = false) -> some View {
        HStack {
            Button(title) {
                let panel = NSOpenPanel()
                panel.canChooseDirectories = true
                panel.canChooseFiles = false
                panel.canCreateDirectories = canCreate
                panel.prompt = "Choose"
                if panel.runModal() == .OK {
                    selected.wrappedValue = panel.url
                    model.result = nil
                    model.message = "All files except macOS metadata will be copied into a new dated folder."
                }
            }.frame(width: 132, alignment: .leading)
            Text(selected.wrappedValue?.path ?? "Not selected").lineLimit(1).truncationMode(.middle)
        }.disabled(model.job != nil)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("Back up SD card").font(.headline)
            if let result = model.result {
                Text(model.message).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                HStack {
                    Button("Show in Finder") { NSWorkspace.shared.activateFileViewerSelecting([result]) }
                    Spacer()
                    Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
                }
            } else {
                pick("Choose card…", $model.source)
                pick("Destination…", $model.parent, canCreate: true)
                HStack {
                    if model.job != nil { ProgressView().controlSize(.small) }
                    Text(model.message).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                HStack {
                    Spacer()
                    Button(model.job != nil ? "Cancel" : "Done") {
                        if let job = model.job { job.cancel() } else { dismiss() }
                    }.keyboardShortcut(.cancelAction)
                    Button("Back Up") {
                        guard let source = model.source, let parent = model.parent else { return }
                        model.message = "Copying and verifying…"
                        audio.backupRunning = true
                        let worker = Task.detached(priority: .utility) {
                            try CardBackup.copy(source: source, parent: parent) { count in
                                DispatchQueue.main.async { if model.job != nil { model.message = "Copied and verified · \(count) items" } }
                            }
                        }
                        model.job = worker
                        Task {
                            defer { model.job = nil; audio.backupRunning = false }
                            do {
                                let saved = try await worker.value
                                model.result = saved
                                model.message = "Backup complete · " + saved.lastPathComponent
                            } catch is CancellationError { model.message = "Backup cancelled." }
                            catch { model.message = "Backup failed · " + error.localizedDescription }
                        }
                    }.keyboardShortcut(.defaultAction).disabled(model.job != nil || model.parent == nil || model.source == nil)
                }
            }
        }.padding(20).frame(width: 480).interactiveDismissDisabled(model.job != nil)
    }
}
