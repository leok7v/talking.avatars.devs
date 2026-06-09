import SwiftUI
import AVFoundation

// The video avatar: four transparent HEVC-with-alpha clips, each a forward+
// reverse ping-pong that begins and ends on the same neutral frame, so every
// loop is seamless and a one-shot ends exactly where idle resumes. One
// AVPlayer drives all of it; the alpha composites over the SwiftUI backdrop
// behind the player layer. The clips are gentle 5s behaviour loops (not snappy
// gestures), so idle is a looping blink rather than a frozen frame.

@MainActor
final class AvatarVideoModel: ObservableObject {

    enum Gesture: String, CaseIterable {
        case talking, jumping, blinking, sideways, idle
    }

    let player = AVPlayer()
    var rate: Float = 1.0   // tunable live from the debug panel
    @Published var current: Gesture?   // for the debug panel's active highlight

    private var assets: [Gesture: AVURLAsset] = [:]
    private var looping = true        // current item loops vs plays once
    private var speakingNow = false
    private var playRate: Float = 1.0   // rate the current item plays/reloops at
    private var thinkingStart = Date.distantPast
    private var pendingTalk: Gesture?   // talk loop to start after a pre-gesture
    private var pausedNow = false
    private var endObserver: NSObjectProtocol?

    private static let rest: Gesture = .idle    // the slow listening loop
    private static let idleRate: Float = 0.5    // listening plays at half speed
    private static let longThink: TimeInterval = 2   // jump in after a long wait
    private static let sidewaysChance = 0.25

    init() {
        player.isMuted = true
        for gesture in Gesture.allCases {
            if let url = Bundle.main.url(forResource: gesture.rawValue,
                                         withExtension: "mov") {
                assets[gesture] = AVURLAsset(url: url)
            }
        }
        endObserver = NotificationCenter.default.addObserver(
            forName: .AVPlayerItemDidPlayToEndTime, object: nil,
            queue: .main) { [weak self] note in
            MainActor.assumeIsolated {
                self?.handleEnd(note.object as? AVPlayerItem)
            }
        }
    }

    deinit {
        if let endObserver { NotificationCenter.default.removeObserver(endObserver) }
    }

    func begin() { loop(Self.rest, rate: Self.idleRate) }

    // The think starts here so speaking() can tell a long wait from a short one.
    func thinking(_ on: Bool) {
        if on { thinkingStart = Date() }
    }

    // Each turn picks talking or blinking and holds it for the whole turn. A
    // long think gets a jump first; otherwise a quarter of turns get a single
    // sideways glance first. The pre-gesture hands off to the held loop on end.
    // Paused is completely idle: the slow listening loop regardless of speech,
    // resuming the talk loop only when unpaused while still speaking.
    func paused(_ on: Bool) {
        pausedNow = on
        if on {
            pendingTalk = nil
            loop(Self.rest, rate: Self.idleRate)
        } else if speakingNow {
            loop(.talking, rate: 1.0)
        } else {
            loop(Self.rest, rate: Self.idleRate)
        }
    }

    func speaking(_ on: Bool) {
        speakingNow = on
        if pausedNow {
            // stay idle; paused() resumes the talk loop on unpause
        } else if !on {
            pendingTalk = nil
            loop(Self.rest, rate: Self.idleRate)
        } else {
            let loopClip: Gesture = Bool.random() ? .talking : .blinking
            if Date().timeIntervalSince(thinkingStart) > Self.longThink {
                pendingTalk = loopClip
                once(.jumping, rate: 1.0)
            } else if Double.random(in: 0 ..< 1) < Self.sidewaysChance {
                pendingTalk = loopClip
                once(.sideways, rate: 1.0)
            } else {
                pendingTalk = nil
                loop(loopClip, rate: 1.0)
            }
        }
    }

    // A tap hops once, then listening resumes; ignored mid-speech so a hop
    // never interrupts an answer.
    func jump() {
        if !speakingNow { once(.jumping, rate: 1.0) }
    }

    // The debug panel drives gestures directly for auditioning.
    func debugLoop(_ gesture: Gesture) { loop(gesture, rate: rate) }

    // Debug scrubbing: pause and step through a clip to mark frame positions.
    func togglePlay() {
        if player.timeControlStatus == .paused {
            player.playImmediately(atRate: rate)
        } else {
            player.pause()
        }
    }

    func seek(toSeconds seconds: Double) {
        player.seek(to: CMTime(seconds: seconds, preferredTimescale: 600),
                    toleranceBefore: .zero, toleranceAfter: .zero)
        player.pause()
    }

    // Live rate change so the debug slider audits playback speed while playing.
    func setRate(_ value: Float) {
        rate = value
        playRate = value
        if player.timeControlStatus != .paused { player.rate = value }
    }

    var durationSeconds: Double {
        var result = 0.0
        if let d = player.currentItem?.duration.seconds, d.isFinite {
            result = d
        }
        return result
    }

    var currentSeconds: Double {
        let t = player.currentTime().seconds
        return t.isFinite ? t : 0
    }

    private func loop(_ gesture: Gesture, rate: Float) {
        looping = true
        start(gesture, rate: rate)
    }

    private func once(_ gesture: Gesture, rate: Float) {
        looping = false
        start(gesture, rate: rate)
    }

    private func start(_ gesture: Gesture, rate: Float) {
        if let asset = assets[gesture] {
            current = gesture
            playRate = rate
            let item = AVPlayerItem(asset: asset)
            player.replaceCurrentItem(with: item)
            player.seek(to: .zero)
            player.playImmediately(atRate: rate)
        }
    }

    // Seamless loop is a seek to zero on the ping-pong's matching end frame; a
    // finished pre-gesture hands off to the held talk loop if still speaking,
    // otherwise it returns to the slow listening loop.
    private func handleEnd(_ item: AVPlayerItem?) {
        if item === player.currentItem {
            if looping {
                player.seek(to: .zero)
                player.playImmediately(atRate: playRate)
            } else if speakingNow, let clip = pendingTalk {
                pendingTalk = nil
                loop(clip, rate: 1.0)
            } else {
                loop(Self.rest, rate: Self.idleRate)
            }
        }
    }

}

// The main-view face: render-only (taps fall through to the frog button),
// clip driven by the speaking flag and the tap counter.

struct AvatarVideoFace: View {

    let speaking: Bool
    var thinking = false
    var paused = false
    var jump = 0
    @StateObject private var model = AvatarVideoModel()

    var body: some View {
        AvatarPlayer(player: model.player)
            .allowsHitTesting(false)
            .onChange(of: thinking) { _, on in model.thinking(on) }
            .onChange(of: paused) { _, on in model.paused(on) }
            .onChange(of: speaking) { _, on in model.speaking(on) }
            .onChange(of: jump) { _, _ in model.jump() }
            .task { model.begin() }
    }

}

// First run: the croaking opening clip (with its own audio) plays once over
// the backdrop while the app spins up, in place of the orb. The clip is a
// centered square, shown unclipped (a circle clip cropped it strangely).

struct OpeningVideo: View {

    let onEnd: () -> Void
    @State private var player = OpeningVideo.make()

    var body: some View {
        AvatarPlayer(player: player)
            .onAppear {
                player.seek(to: .zero)
                player.play()
            }
            .onDisappear { player.pause() }
            .onReceive(NotificationCenter.default.publisher(
                for: .AVPlayerItemDidPlayToEndTime)) { _ in onEnd() }
    }

    private static func make() -> AVPlayer {
        let player = AVPlayer()
        if let url = Bundle.main.url(forResource: "opening",
                                     withExtension: "mov") {
            player.replaceCurrentItem(with: AVPlayerItem(url: url))
        }
        return player
    }

}

// Debug-overlay panel: gesture buttons (active one highlighted), a scrubber
// that reports the source-frame under the playhead, frame marks for feedback,
// and a speed slider. The .mov is a ping-pong, so the scrubber maps the mov
// frame back to the raw clip's frame.

struct AvatarDebugVideo: View {

    @StateObject private var model = AvatarVideoModel()
    @State private var speed = 1.0
    @State private var position = 0.0
    @State private var scrubbing = false
    @State private var marks: [Int] = []

    private static let fps = 24.0
    private let tick = Timer.publish(every: 0.1, on: .main, in: .common)
        .autoconnect()

    var body: some View {
        VStack(spacing: 10) {
            AvatarPlayer(player: model.player)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            gestureButtons
            scrubber
            marksRow
            speedRow
        }
        .task { model.begin() }
        .onChange(of: speed) { _, value in model.setRate(Float(value)) }
        .onReceive(tick) { _ in
            if !scrubbing { position = model.currentSeconds }
        }
    }

    private var gestureButtons: some View {
        HStack(spacing: 8) {
            ForEach(AvatarVideoModel.Gesture.allCases, id: \.rawValue) {
                gesture in
                Button(gesture.rawValue) { model.debugLoop(gesture) }
                    .buttonStyle(.bordered)
                    .tint(model.current == gesture ? .green : .secondary)
            }
        }
    }

    private var scrubber: some View {
        HStack(spacing: 8) {
            Button { model.togglePlay() } label: {
                Image(systemName: "playpause.fill")
            }
            .buttonStyle(.bordered)
            Slider(value: $position,
                   in: 0 ... max(model.durationSeconds, 0.1)) { editing in
                scrubbing = editing
                model.seek(toSeconds: position)
            }
            .onChange(of: position) { _, value in
                if scrubbing { model.seek(toSeconds: value) }
            }
            Text("f\(sourceFrame)/\(sourceFrames - 1)")
                .font(.caption.monospacedDigit())
                .frame(width: 70, alignment: .trailing)
        }
    }

    private var marksRow: some View {
        HStack(spacing: 8) {
            Button("Mark \(sourceFrame)") { marks.append(sourceFrame) }
                .buttonStyle(.bordered)
            Button("Clear") { marks.removeAll() }
                .buttonStyle(.bordered)
            Text(marks.isEmpty
                 ? "no marks"
                 : marks.map(String.init).joined(separator: ", "))
                .font(.caption.monospacedDigit())
                .textSelection(.enabled)
            Spacer()
        }
    }

    private var speedRow: some View {
        HStack(spacing: 8) {
            Text("speed").font(.caption)
            Slider(value: $speed, in: 0.2 ... 1.5)
            Text(String(format: "%.2fx", speed))
                .font(.caption.monospacedDigit())
        }
    }

    private var movFrames: Int {
        Int((model.durationSeconds * Self.fps).rounded())
    }

    private var sourceFrames: Int { max(movFrames / 2, 1) }

    // The mov plays forward then reverse; fold the second half back so a mark
    // names the same frame in the raw source clip.
    private var sourceFrame: Int {
        let mov = min(Int((position * Self.fps).rounded()),
                      max(movFrames - 1, 0))
        return mov < sourceFrames ? mov : max(movFrames - 1 - mov, 0)
    }

}
