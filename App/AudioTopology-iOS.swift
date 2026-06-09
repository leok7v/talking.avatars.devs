import AVFoundation
import os

// One shared engine: VPIO cancels the frog's own output from the mic, so
// sustained input energy while the frog speaks is the child — yield the
// floor to them and resume after a short silence (macOS cannot: no
// cancellation, its mic hears the frog). Enter needs ~100ms of
// continuous energy so transients do not flutter playback; a yield is
// capped and then cools down so room noise cannot freeze the frog.

final class AudioTopology {

    let inputEngine = AVAudioEngine()
    var outputEngine: AVAudioEngine { inputEngine }

    var onYield: ((Bool) -> Void)?
    var duckBusy: () -> Bool = { false }
    var onInterruptionEnded: (() -> Void)?

    private var monitor: VolumeMonitor?
    private let duckState = OSAllocatedUnfairLock(
        initialState: (active: false, last: Date.distantPast,
                       entered: Date.distantPast, hot: 0,
                       cooldownUntil: Date.distantPast))
    private static let duckThreshold: Float = 0.02
    private static let duckConfirm = 5            // ~100ms of mic buffers
    private static let duckHangover: TimeInterval = 0.5
    private static let duckCap: TimeInterval = 2.5
    private static let duckCooldown: TimeInterval = 1.5

    init() {
        NotificationCenter.default.addObserver(
            forName: AVAudioSession.interruptionNotification,
            object: AVAudioSession.sharedInstance(),
            queue: .main) { [weak self] note in
            if let self {
                let raw = note.userInfo?[AVAudioSessionInterruptionTypeKey]
                    as? UInt
                let began = raw == AVAudioSession.InterruptionType
                    .began.rawValue
                trace(.info, "audio interruption began=\(began)")
                if !began { self.onInterruptionEnded?() }
            }
        }
    }

    func wireVolumeMonitor(_ onChange: @escaping (Bool) -> Void) {
        monitor = VolumeMonitor(onChange: onChange)
    }

    deinit { monitor?.stop() }

    func configureSession() {
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playAndRecord, mode: .voiceChat,
                options: [.defaultToSpeaker, .allowBluetoothA2DP])
            try session.setActive(true)
        } catch {
            trace(.error, "session config failed: \(error)")
        }
        monitor?.start()
    }

    // Playback only, no mic - so reading the EULA aloud never trips the
    // record-permission prompt before the user has agreed.
    func configurePlaybackSession() {
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playback, mode: .default)
            try session.setActive(true)
        } catch {
            trace(.error, "playback session failed: \(error)")
        }
    }

    func startOutput() throws { }   // shared engine: input start covers it

    func stopAll() { inputEngine.stop() }

    // Reading outputNode.outputFormat right after the VP flip pulls the
    // output IO unit up mid-transition and fires a spurious engine restart.

    func logVPFormats(_ input: AVAudioInputNode) { }

    func onMicBuffer(_ mono: AVAudioPCMBuffer) { duck(Self.level(of: mono)) }

    private static func level(of buffer: AVAudioPCMBuffer) -> Float {
        var sum: Float = 0
        let n = Int(buffer.frameLength)
        if let p = buffer.floatChannelData?[0], n > 0 {
            for i in 0..<n { sum += abs(p[i]) }
            sum /= Float(n)
        }
        return sum
    }

    private func duck(_ level: Float) {
        let busy = duckBusy()
        let now = Date()
        let change = duckState.withLock { st -> Bool? in
            var transition: Bool? = nil
            if level > Self.duckThreshold && busy {
                st.hot += 1
                st.last = now
                if !st.active, st.hot >= Self.duckConfirm,
                   now >= st.cooldownUntil {
                    st.active = true
                    st.entered = now
                    transition = true
                } else if st.active,
                          now.timeIntervalSince(st.entered)
                              > Self.duckCap {
                    st.active = false
                    st.cooldownUntil = now + Self.duckCooldown
                    transition = false
                }
            } else {
                st.hot = 0
                if st.active,
                   !busy || now.timeIntervalSince(st.last)
                       > Self.duckHangover {
                    st.active = false
                    transition = false
                }
            }
            return transition
        }
        if let change {
            onYield?(change)
            trace(.info, "yield \(change ? "on" : "off")")
        }
    }

    // A routing verdict (gate-1 No) ends a yield at once instead of
    // waiting out the silence window.
    func endYield() {
        let was = duckState.withLock { st -> Bool in
            let active = st.active
            st.active = false
            st.hot = 0
            return active
        }
        if was {
            onYield?(false)
            trace(.info, "yield ended by verdict")
        }
    }

}
