import AVFoundation

// Reports whether the output is effectively silent (at or near zero) so
// the UI can nudge the user to turn it up. iOS exposes the system output
// volume on the shared session, KVO-observable; `.initial` covers startup.
final class VolumeMonitor {

    private let onChange: (Bool) -> Void
    private var observation: NSKeyValueObservation?

    init(onChange: @escaping (Bool) -> Void) {
        self.onChange = onChange
    }

    func start() {
        if observation == nil {
            let session = AVAudioSession.sharedInstance()
            observation = session.observe(\.outputVolume,
                                          options: [.initial, .new]) {
                [weak self] observed, _ in
                let low = observed.outputVolume < 0.05
                DispatchQueue.main.async { self?.onChange(low) }
            }
        }
    }

    func stop() { observation = nil }

}
