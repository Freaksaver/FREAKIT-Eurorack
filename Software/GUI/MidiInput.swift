import CoreMIDI
import Foundation

struct MidiInputSource {
    let endpoint: MIDIEndpointRef
    let id: Int32
    let name: String
}

final class MidiInput {
    private var client: MIDIClientRef = 0
    private var port: MIDIPortRef = 0
    private var endpoint: MIDIEndpointRef = 0
    var connected: Bool { endpoint != 0 }

    static func sources() -> [MidiInputSource] {
        (0..<MIDIGetNumberOfSources()).compactMap { index in
            let source = MIDIGetSource(index)
            var id: Int32 = 0
            guard source != 0, MIDIObjectGetIntegerProperty(source, kMIDIPropertyUniqueID, &id) == noErr else { return nil }
            var name: Unmanaged<CFString>?
            MIDIObjectGetStringProperty(source, kMIDIPropertyDisplayName, &name)
            return MidiInputSource(endpoint: source, id: id,
                                   name: name.map { $0.takeRetainedValue() as String } ?? "MIDI \(index + 1)")
        }
    }

    func connect(_ newEndpoint: MIDIEndpointRef) throws {
        if newEndpoint == endpoint { return }
        if newEndpoint != 0 {
            if client == 0 {
                try check(MIDIClientCreateWithBlock("LXR MIDI" as CFString, &client) { _ in })
            }
            if port == 0 {
                try check(MIDIInputPortCreateWithProtocol(client, "LXR Input" as CFString, ._1_0, &port) { events, _ in
                    MIDIEventListForEachEvent(events, { _, _, message in
                        guard message.type.rawValue == 2 else { return }
                        let event = message.channelVoice1
                        let status = event.status.rawValue
                        let channelStatus = (status << 4) | UInt32(event.channel)
                        if status == 8 || status == 9 {
                            lxr_mac_input_midi(channelStatus, UInt32(event.note.number), UInt32(event.note.velocity))
                        } else if status == 11 {
                            lxr_mac_input_midi(channelStatus, UInt32(event.controlChange.index),
                                               UInt32(event.controlChange.data))
                        }
                    }, nil)
                })
            }
            try check(MIDIPortConnectSource(port, newEndpoint, nil))
        }
        if endpoint != 0 {
            MIDIPortDisconnectSource(port, endpoint)
#if FREAKIT_EURO_STANDARD
            lxr_mac_release_midi_keys()
#endif
        }
        endpoint = newEndpoint
    }

    private func check(_ status: OSStatus) throws {
        if status != noErr { throw NSError(domain: NSOSStatusErrorDomain, code: Int(status)) }
    }

    deinit {
        if port != 0 { MIDIPortDispose(port) }
        if client != 0 { MIDIClientDispose(client) }
    }
}
