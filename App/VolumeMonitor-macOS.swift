import CoreAudio
import AudioToolbox

// Reports whether the default output device is muted or at near-zero
// volume so the UI can nudge the user to turn it up. macOS has no audio
// session; we read the default output device and listen for changes.
// Every CoreAudio read defaults to "audible" on error, so a failed query
// never raises a false alarm.
final class VolumeMonitor {

    private let onChange: (Bool) -> Void
    private let queue = DispatchQueue(label: "frog.volume")
    private var device = AudioObjectID(kAudioObjectUnknown)
    private var listener: AudioObjectPropertyListenerBlock?

    init(onChange: @escaping (Bool) -> Void) {
        self.onChange = onChange
    }

    func start() {
        if listener == nil {
            device = Self.defaultOutputDevice()
            if device != AudioObjectID(kAudioObjectUnknown) {
                let block: AudioObjectPropertyListenerBlock = {
                    [weak self] _, _ in self?.emit()
                }
                listener = block
                var volume = Self.volumeAddress()
                var mute = Self.muteAddress()
                AudioObjectAddPropertyListenerBlock(
                    device, &volume, queue, block)
                AudioObjectAddPropertyListenerBlock(
                    device, &mute, queue, block)
                emit()
            }
        }
    }

    func stop() {
        if let block = listener,
           device != AudioObjectID(kAudioObjectUnknown) {
            var volume = Self.volumeAddress()
            var mute = Self.muteAddress()
            AudioObjectRemovePropertyListenerBlock(
                device, &volume, queue, block)
            AudioObjectRemovePropertyListenerBlock(
                device, &mute, queue, block)
            listener = nil
        }
    }

    private func emit() {
        let low = Self.muted(device) || Self.mainVolume(device) < 0.05
        DispatchQueue.main.async { self.onChange(low) }
    }

    private static func defaultOutputDevice() -> AudioObjectID {
        var id = AudioObjectID(kAudioObjectUnknown)
        var size = UInt32(MemoryLayout<AudioObjectID>.size)
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultOutputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        let status = AudioObjectGetPropertyData(
            AudioObjectID(kAudioObjectSystemObject),
            &address, 0, nil, &size, &id)
        return status == noErr ? id : AudioObjectID(kAudioObjectUnknown)
    }

    private static func volumeAddress() -> AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(
            mSelector: kAudioHardwareServiceDeviceProperty_VirtualMainVolume,
            mScope: kAudioObjectPropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain)
    }

    private static func muteAddress() -> AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyMute,
            mScope: kAudioObjectPropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain)
    }

    private static func mainVolume(_ device: AudioObjectID) -> Float {
        var value = Float(1)
        var size = UInt32(MemoryLayout<Float>.size)
        var address = volumeAddress()
        let status = AudioObjectGetPropertyData(
            device, &address, 0, nil, &size, &value)
        return status == noErr ? value : 1
    }

    private static func muted(_ device: AudioObjectID) -> Bool {
        var value = UInt32(0)
        var size = UInt32(MemoryLayout<UInt32>.size)
        var address = muteAddress()
        let status = AudioObjectGetPropertyData(
            device, &address, 0, nil, &size, &value)
        return status == noErr && value != 0
    }

}
