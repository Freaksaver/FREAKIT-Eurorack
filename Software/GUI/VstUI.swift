import AppKit
import SwiftUI

struct PluginSession {
    let read: (Int32) -> Data
    let write: (Int32, Data) -> Bool
    let revision: () -> UInt32
    let randomizer: () -> OpaquePointer?
    let parameter: (Int32) -> Int32
    let voiceActivity: (UInt32) -> Float
    let setParameter: (Int32, Int32) -> Void
    let trigger: (Int32, Int32, Int32) -> Void
    let armMidiLearn: (Bool) -> Void
    let midiMonitor: (UnsafeMutablePointer<UInt32>) -> Void
    let automation: (Int32, Bool) -> String?
    let missingModule: () -> Bool

    func replacePreset(kit: Data, scenes: Data, stockSlot: UInt8? = nil) -> Bool {
        var length = UInt32(kit.count).littleEndian
        var document = withUnsafeBytes(of: &length) { Data($0) }
        document.append(kit)
        document.append(scenes)
        if let stockSlot {
            document.insert(stockSlot, at: 0)
            return write(Self.stockPreset, document)
        }
        return write(Self.preset, document)
    }

    func auditionKit(_ kit: Data, baseline: Data) -> Bool {
        var length = UInt32(baseline.count).littleEndian
        var document = withUnsafeBytes(of: &length) { Data($0) }
        document.append(baseline)
        document.append(kit)
        return write(Self.randomizerAudition, document)
    }

    func previewSceneEdit(_ index: Int, updating: Bool, bank: Data) -> Bool {
        // The high bit marks updates to an active draft, even if the host loads a state between UI polls.
        var document = Data([UInt8(index) | (updating ? 0x80 : 0)])
        document.append(bank)
        return write(Self.sceneEdit, document)
    }

    func overrideSceneParameter(_ id: Int, module: UInt8, value: UInt8, generation: UInt32) -> Bool {
        var token = generation.littleEndian
        var parameter = UInt16(id).littleEndian
        var document = withUnsafeBytes(of: &token) { Data($0) }
        withUnsafeBytes(of: &parameter) { document.append(contentsOf: $0) }
        document.append(contentsOf: [module, value])
        return write(Self.sceneOverride, document)
    }

    private static let stockPreset: Int32 = 17
    static let stockEdit: Int32 = 18
    static let kitGeneration: Int32 = -5
    static let stockSlot: Int32 = 19
    static let soundPreview: Int32 = 16
    static let kitMorph: Int32 = 15
    static let fxPreview: Int32 = 14
    static let samplePreload: Int32 = 13
    static let sceneOverride: Int32 = 12
    static let overrideGeneration: Int32 = -4
    private static let sceneEdit: Int32 = 10
    static let endSceneEdit: Int32 = 11
    static let sceneEditIndex: Int32 = -3
    private static let randomizerAudition: Int32 = 6
    static let randomizerReference: Int32 = 7
    static let saveKit: Int32 = 8
    static let kit: Int32 = 0
    static let scenes: Int32 = 1
    static let replaceKit: Int32 = 2
    static let preview: Int32 = 3
    static let midi: Int32 = 4
    private static let preset: Int32 = 5
    static let morph: Int32 = -1
    static let activeScene: Int32 = -2
    static let mute1: Int32 = -10
    static let soloMask: Int32 = -20
    static let fxMuteMask: Int32 = -21
    static let fxSoloMask: Int32 = -22
    static let cpuWarning: Int32 = -24
}

#if LXR_PLUGIN
@MainActor
@_cdecl("lxr_vst_create_editor")
func createPluginEditor(_ owner: UnsafeMutableRawPointer, _ editor: UnsafeMutableRawPointer) -> UnsafeMutableRawPointer {
    let session = PluginSession(
        read: { kind in
            var data = Data(count: lxr_vst_read(owner, kind, nil, 0))
            let size = data.withUnsafeMutableBytes { bytes in
                lxr_vst_read(owner, kind, bytes.bindMemory(to: UInt8.self).baseAddress, bytes.count)
            }
            return size == data.count ? data : Data()
        }, write: { kind, data in
            data.withUnsafeBytes { bytes in
                lxr_vst_write(owner, kind, bytes.bindMemory(to: UInt8.self).baseAddress, bytes.count) != 0
            }
        }, revision: { lxr_vst_revision(owner) },
        randomizer: { lxr_vst_randomizer(owner) },
        parameter: { lxr_vst_parameter(owner, $0) },
        voiceActivity: { lxr_vst_voice_activity(owner, $0) },
        setParameter: { lxr_vst_set_parameter(owner, $0, $1) },
        trigger: { lxr_vst_trigger(owner, $0, $1, $2) },
        armMidiLearn: { lxr_vst_arm_midi_learn(owner, $0 ? 1 : 0) },
        midiMonitor: { lxr_vst_midi_monitor(owner, $0) },
        automation: { raw, assign in
            var name = [CChar](repeating: 0, count: 72)
            let found = name.withUnsafeMutableBufferPointer {
                lxr_vst_automation(owner, raw, $0.baseAddress, $0.count, assign ? 1 : 0)
            }
            return found < 0 ? nil : name.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }
        }, missingModule: { lxr_vst_has_missing_module(owner) != 0 })
    let view = NSHostingView(rootView: ContentView(audio: DrumAudio(plugin: session), resizeHostEditor: { size in
        lxr_vst_resize_editor(editor, Int32(size.width), Int32(size.height))
    }))
    view.sizingOptions = []
    return Unmanaged.passRetained(view).toOpaque()
}

@MainActor
@_cdecl("lxr_vst_release_editor")
func releasePluginEditor(_ view: UnsafeMutableRawPointer) {
    Unmanaged<NSView>.fromOpaque(view).release()
}
#endif
