import AVFoundation

// Two engines: VPIO cancels only audio rendered through its own engine's
// output, and single-engine VP fails to init (-10875) when mic and
// speaker hardware formats differ — so playback runs on a separate
// engine and the word-overlap EchoGuard covers what VP cannot.

final class AudioTopology {

    let inputEngine = AVAudioEngine()
    private let playerEngine = AVAudioEngine()
    var outputEngine: AVAudioEngine { playerEngine }

    var onYield: ((Bool) -> Void)?
    var duckBusy: () -> Bool = { false }
    var onInterruptionEnded: (() -> Void)?

    private var monitor: VolumeMonitor?

    func wireVolumeMonitor(_ onChange: @escaping (Bool) -> Void) {
        monitor = VolumeMonitor(onChange: onChange)
        monitor?.start()
    }

    deinit { monitor?.stop() }

    func configureSession() { }   // macOS has no audio session

    func startOutput() throws {
        playerEngine.prepare()
        try playerEngine.start()
    }

    func stopAll() {
        inputEngine.stop()
        playerEngine.stop()
    }

    // Diagnostic for the -10875 / echo question: if mic and speaker
    // hardware formats differ, the single-engine VP aggregate can't form.

    func logVPFormats(_ input: AVAudioInputNode) {
        let micFmt = input.inputFormat(forBus: 0)
        let spkFmt = inputEngine.outputNode.outputFormat(forBus: 0)
        let vpFmt = input.outputFormat(forBus: 0)
        trace(.info, "audio fmt: mic=\(Int(micFmt.sampleRate))/" +
                     "\(micFmt.channelCount)ch spk=\(Int(spkFmt.sampleRate))/" +
                     "\(spkFmt.channelCount)ch vpIn=\(Int(vpFmt.sampleRate))/" +
                     "\(vpFmt.channelCount)ch")
    }

    // No yield: the mic hears the frog here, so input energy is not
    // evidence of the child.

    func onMicBuffer(_ mono: AVAudioPCMBuffer) { }

    func endYield() { }

    func configurePlaybackSession() { }   // macOS has no audio session

}
