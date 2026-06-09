import SwiftUI

struct ContentView: View {

    @StateObject private var talk = Talk()
    @StateObject private var debug = DebugState()

    @State private var pulse = false
    @State private var wandSweep = false
    @State private var wandGlow = false

    @AppStorage("childAge") private var childAge = 13   // 13-14 band on install
    @AppStorage(avatarStyleKey) private var avatarStyleRaw =
        AvatarStyle.video.rawValue
    @State private var avatarJump = 0
    @AppStorage("agreedToTerms") private var agreed = false
    @AppStorage("accessAcknowledged") private var accessAcknowledged = false
    @State private var eulaDeclined = false
    @AppStorage("ageChosen") private var ageChosen = false
    @State private var showAgePicker = false
    @State private var ageAtOpen = 0 // to apply a new persona only if changed
    @State private var locked = false
    @State private var lockTip = false
    @State private var lockTipTask: Task<Void, Never>?
    @State private var showDino = false
    @State private var showOpening = false
    @AppStorage("openingShown") private var openingShown = false
    @AppStorage("storiesEnabled") private var storiesEnabled = true

    var body: some View {
        if eulaDeclined || talk.permissionDenied {
            Unusable(reason: eulaDeclined ? .eulaDeclined : .permissionDenied,
                     onClose: platformQuit)
        } else if !agreed {
            EULA(talk: talk, onAgree: { agreed = true },
                 onDecline: { eulaDeclined = true })
        } else if !accessAcknowledged {
            Access(talk: talk) { accessAcknowledged = true }
        } else if !ageChosen {
            Settings(age: $childAge, confirmTitle: "Continue") {
                ageChosen = true
                talk.setAge(childAge) // prime the persona for the chosen age
            }
        } else {
            // A sheet, not a body branch: replacing `main` tears down the
            // avatar player and churns the audio session, which leaves the
            // frog talking with no sound. The sheet keeps main alive.
            main.sheet(isPresented: $showAgePicker, onDismiss: {
                if childAge != ageAtOpen { talk.setAge(childAge) }
            }) {
                Settings(age: $childAge, showAudio: true) {
                    showAgePicker = false
                }
            }
        }
    }

    private var main: some View {
        VStack(spacing: 18) {
            Text("Talking Frog")
                .font(.largeTitle.bold())
                .padding(.top, 8)
            if talk.volumeLow { VolumeHint() }
            avatar
            CaptionScroller(caption: talk.caption)
            if !locked { statusLine }
            if talk.needsBrain && !talk.brainDownloading {
                magicWandButton.transition(.scale.combined(with: .opacity))
            }
            if talk.brainDownloading { downloadProgress }
            if !talk.hint.isEmpty && !locked { hintRow }
            if !locked { transcript }
        }
        .padding()
        .background(backdrop)
        .overlay(alignment: .topLeading) {
            if !locked {
                VStack(alignment: .leading, spacing: 0) {
                    settingsButton
                    dinoButton
                }
            }
        }
        .overlay(alignment: .topTrailing) {
            VStack(alignment: .trailing, spacing: 6) {
                lockButton
                if lockTip { lockTipBalloon }
            }
        }
        .modifier(LifecycleChrome(talk: talk, locked: locked,
                                  openSettings: {
            ageAtOpen = childAge
            showAgePicker = true
        }, showDino: { showDino = true }))
        .animation(.easeInOut(duration: 0.25), value: talk.hint)
        .animation(.easeInOut(duration: 0.3), value: talk.needsBrain)
        .animation(.easeInOut(duration: 0.25), value: talk.volumeLow)
        .animation(.easeInOut(duration: 0.2), value: lockTip)
        .task { talk.preload() }   // load model into RAM before first tap
        .onAppear {
            debug.startGate()      // hold Option ≥3s / shake ≥3s
            if !openingShown { showOpening = true }   // first-run croak intro
        }
        .animation(.easeInOut(duration: 0.4), value: showOpening)
        .overlay {
            if showDino {
                DinoPanel(isPresented: $showDino)
                    .transition(.opacity)
            }
        }
        .animation(.easeInOut(duration: 0.2), value: showDino)
        .overlay {
            if debug.showDebug {
                DebugOverlay(debug: debug, talk: talk)
                    .transition(.opacity)
            }
        }
        .animation(.easeInOut(duration: 0.2), value: debug.showDebug)
    }

    private var statusLine: some View {
        FrogLabel(text: talk.status, imageHeight: 22)
            .font(.callout)
            .foregroundStyle(.secondary)
            .multilineTextAlignment(.center)
            .frame(maxWidth: .infinity)
    }


    private var downloadProgress: some View {
        VStack(spacing: 6) {
            Text("Downloading the big brain… "
                 + "\(Int(talk.brainProgress * 100))%")
                .font(.caption)
                .foregroundStyle(.secondary)
            ProgressView(value: talk.brainProgress)
                .tint(.green)
        }
        .padding(.horizontal)
        .transition(.opacity)
    }

    private var hintRow: some View {
        hintLabel.hintStepper(previous: { talk.hintPrevious() },
                              next: { talk.hintNext() })
    }

    private var hintLabel: some View {
        Label(talk.hint, systemImage: "lightbulb")
            .font(.callout.weight(.medium))
            .multilineTextAlignment(.center)
            .padding(.horizontal, 14)
            .padding(.vertical, 9)
            .background(Color.yellow.opacity(0.18), in: Capsule())
            .foregroundStyle(.primary)
            .contentShape(Capsule())
            .onTapGesture { talk.askHint() }
            .gesture(hintGesture)
            .transition(.opacity.combined(with: .scale))
            .id(talk.hint)
    }

    private var hintGesture: some Gesture {
        DragGesture(minimumDistance: 24)
            .onEnded { value in applyHintSwipe(value.translation) }
    }

    private func applyHintSwipe(_ translation: CGSize) {
        let horizontal = abs(translation.width) > abs(translation.height)
        if horizontal && translation.width < 0 {
            talk.hintPrevious()
        } else if horizontal {
            talk.hintFreeze()
        }
    }

    private var settingsButton: some View {
        Button {
            haptic()
            ageAtOpen = childAge
            showAgePicker = true
        } label: {
            Image(systemName: "slider.horizontal.3").font(.title3)
                .foregroundStyle(.secondary).padding(12)
        }
        .buttonStyle(.plain)
        .help("Settings")
    }

    private var dinoButton: some View {
        Button {
            haptic()
            showDino = true
        } label: {
            Image(systemName: "lizard.fill").font(.title3)
                .foregroundStyle(.secondary).padding(12)
        }
        .buttonStyle(.plain)
        .help("Dino")
    }

    private var magicWandButton: some View {
        Button(action: { talk.fetchBrain() }) {
            Label("Fetch my brain", systemImage: "wand.and.stars")
                .font(.title3.weight(.semibold))
                .foregroundStyle(.white)
                .padding(.horizontal, 26)
                .padding(.vertical, 15)
                .background(wandFill, in: Capsule())
                .overlay(wandShine)
                .clipShape(Capsule())
                .overlay(Capsule()
                    .strokeBorder(.white.opacity(0.35), lineWidth: 1))
                .shadow(color: .purple.opacity(0.55),
                        radius: wandGlow ? 22 : 10,
                        y: wandGlow ? 8 : 4)
        }
        .buttonStyle(.plain)
        .scaleEffect(wandGlow ? 1.04 : 1.0)
        .onAppear {
            withAnimation(.easeInOut(duration: 1.1)
                .repeatForever(autoreverses: true)) { wandGlow = true }
            withAnimation(.linear(duration: 1.6)
                .repeatForever(autoreverses: false)) { wandSweep = true }
        }
    }

    private var wandFill: LinearGradient {
        LinearGradient(
            colors: [Color(red: 0.55, green: 0.28, blue: 0.95),
                     Color(red: 0.30, green: 0.45, blue: 0.98),
                     Color(red: 0.62, green: 0.31, blue: 0.93)],
            startPoint: .topLeading, endPoint: .bottomTrailing)
    }

    private var wandShine: some View {
        GeometryReader { geo in
            LinearGradient(
                colors: [.clear, .white.opacity(0.75), .clear],
                startPoint: .leading, endPoint: .trailing)
                .frame(width: geo.size.width * 0.5)
                .rotationEffect(.degrees(18))
                .offset(x: wandSweep ? geo.size.width : -geo.size.width)
        }
    }

    private var ringColor: Color {
        var color = Color.gray
        if talk.isPaused || talk.storyHeld {
            color = .gray
        } else if talk.is_speaking {
            color = .blue
        } else if talk.is_thinking {
            color = .purple
        } else if talk.is_listening {
            color = .green
        }
        return color
    }

    @ViewBuilder private var avatar: some View {
        if showOpening {
            OpeningVideo(onEnd: {
                openingShown = true
                showOpening = false
            })
            .frame(width: 240, height: 240)
        } else {
            frogButton
                .overlay(alignment: .topLeading) {
                    if showOrbButtons {
                        helpBadge.offset(x: 8, y: 8)
                    }
                }
                .overlay(alignment: .topTrailing) {
                    if showOrbButtons { muteBadge.offset(x: -8, y: 8) }
                }
                .overlay(alignment: .bottomTrailing) {
                    if showOrbButtons { pauseBadge.offset(x: -8, y: -8) }
                }
                .overlay(alignment: .bottomLeading) {
                    if showOrbButtons && storiesEnabled {
                        bookBadge.offset(x: 8, y: -8)
                    }
                }
        }
    }

    // The orb controls appear only once the frog is actually listening with a
    // brain ready - never during the intro or the brain-fetch offer.
    private var showOrbButtons: Bool {
        talk.is_listening && talk.ready && !locked
    }

    // The four orb-corner controls share one round-icon shape.
    private func orbBadge(_ icon: String, _ help: String,
                          disabled: Bool = false,
                          action: @escaping () -> Void) -> some View {
        Button { haptic(); action() } label: {
            Image(systemName: icon)
                .font(.system(size: 28, weight: .bold))
                .foregroundStyle(.white)
                .padding(9)
                .background(disabled ? Color.gray.opacity(0.45) : ringColor,
                            in: Circle())
        }
        .buttonStyle(.plain)
        .disabled(disabled)
        .help(help)
    }

    // Top-left: never vanishes. Tappable only while the frog is idle and hints
    // are still off; the first tap turns them on for the session, all later
    // taps (and any tap while talking or thinking) are ignored.
    private var helpBadge: some View {
        let enabled = !talk.is_speaking && !talk.is_thinking
            && !talk.hintsEnabled
        return orbBadge("questionmark", "Show question hints",
                        disabled: !enabled) { talk.enableHints() }
    }

    // Top-right: mute / unmute the mic, independent of pause.
    private var muteBadge: some View {
        orbBadge(talk.micMuted ? "mic.slash.fill" : "mic.fill",
                 talk.micMuted ? "Unmute" : "Mute") { talk.toggleMute() }
    }

    // Bottom-left: tell a random age-appropriate story; only while idle.
    private var bookBadge: some View {
        let canTell = !talk.is_speaking && !talk.is_thinking
        return orbBadge("book.fill", "Tell me a story",
                        disabled: !canTell) { talk.tellStory() }
    }

    private var frogButton: some View {
        ZStack {
            Circle()
                .fill(ringColor.opacity(0.18))
                .frame(width: 240, height: 240)
                .scaleEffect(pulse && talk.is_listening ? 1.08 : 1.0)
            Circle()
                .strokeBorder(ringColor, lineWidth: 6)
                .frame(width: 210, height: 210)
            frogFace
                .frame(width: 180, height: 180)
                .clipShape(Circle())
            if talk.is_loading {
                ProgressView()
                    .scaleEffect(1.6)
                    .tint(.white)
            }
        }
        .contentShape(Circle())
        .onTapGesture(count: 2) { talk.restart() }
        .onTapGesture {
            if !locked {
                avatarJump += 1
                talk.toggle()
            }
        }
        .onAppear {
            withAnimation(.easeInOut(duration: 0.9)
                .repeatForever(autoreverses: true)) {
                pulse = true
            }
        }
    }

    // Bottom-right: pause / continue the frog's voice. ▷ to continue.
    private var pauseBadge: some View {
        let paused = talk.isPaused || talk.storyHeld
        return orbBadge(paused ? "play.fill" : "pause.fill",
                        paused ? "Continue" : "Pause") { talk.togglePause() }
    }

    private var lockButton: some View {
        Image(systemName: locked ? "lock.fill" : "lock.open")
            .font(.title3)
            .foregroundStyle(.secondary)
            .padding(12)
            .contentShape(Rectangle())
            .onLongPressGesture(minimumDuration: locked ? 3 : 0.5) {
                toggleLock()
            }
            .lockTipTap { flashLockTip() }
            .help("Press for 3 seconds")
    }

    // Locking a sleeping frog wakes it first, so it is never locked while
    // not listening; unlocking just clears the lock.
    private func toggleLock() {
        haptic()
        if locked {
            withAnimation { locked = false }
        } else {
            if !talk.is_running { talk.toggle() }
            withAnimation { locked = true }
        }
    }

    private var lockTipBalloon: some View {
        Text("Hold for 3 seconds to lock or unlock")
            .font(.title3.weight(.medium))
            .multilineTextAlignment(.trailing)
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .frame(maxWidth: 260, alignment: .trailing)
            .background(.regularMaterial,
                        in: RoundedRectangle(cornerRadius: 16))
            .shadow(radius: 8, y: 4)
            .padding(.trailing, 8)
            .allowsHitTesting(false)
            .transition(.opacity.combined(
                with: .scale(scale: 0.9, anchor: .topTrailing)))
    }

    private func flashLockTip() {
        lockTipTask?.cancel()
        withAnimation { lockTip = true }
        lockTipTask = Task { @MainActor in
            try? await Task.sleep(for: .seconds(3))
            if !Task.isCancelled { withAnimation { lockTip = false } }
        }
    }

    @ViewBuilder private var frogFace: some View {
        switch AvatarStyle(rawValue: avatarStyleRaw) ?? .still {
            case .still:
            if let img = platformFrogImage {
                img.resizable().scaledToFill()
            } else {
                frogEmoji
            }
            case .glb:
            AvatarGLBFace(speaking: talk.is_speaking)
            case .usdz:
            AvatarUSDZFace(speaking: talk.is_speaking, jump: avatarJump,
                           busy: talk.brainDownloading)
            case .video:
            AvatarVideoFace(speaking: talk.is_speaking,
                            thinking: talk.is_thinking,
                            paused: talk.isPaused || talk.storyHeld,
                            jump: avatarJump)
        }
    }

    private var frogEmoji: some View {
        Image("Froggy")
            .resizable()
            .scaledToFit()
            .fillContainer()
            .background(Color.green.opacity(0.25))
    }

    private var transcript: some View {
        ScrollViewReader { proxy in
            ScrollView {
                VStack(alignment: .leading, spacing: 8) {
                    ForEach(Array(talk.transcript_log.enumerated()),
                            id: \.offset) { _, line in
                        transcriptRow(line)
                            .padding(10)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .background(Color.secondary.opacity(0.10),
                                        in: RoundedRectangle(cornerRadius: 12))
                    }
                }
                .padding(.vertical, 4)
            }
            .onChange(of: talk.transcript_log.count) { _, _ in
                if !talk.transcript_log.isEmpty {
                    withAnimation {
                        proxy.scrollTo(talk.transcript_log.count - 1,
                                       anchor: .bottom)
                    }
                }
            }
        }
        .fillContainer()
    }

    // Frog lines carry a "🐸" marker; FrogLabel swaps it for the froggy image
    // sized to the child's 🧸 emoji. User lines keep the emoji as text.
    private func transcriptRow(_ line: String) -> some View {
        FrogLabel(text: line, imageHeight: 22, alignment: .top)
    }

    private var backdrop: some View {
        LinearGradient(
            colors: [Color.purple.opacity(0.12),
                     Color.blue.opacity(0.10)],
            startPoint: .top, endPoint: .bottom)
        .ignoresSafeArea()
    }
}


private struct CaptionScroller: View {

    let caption: Caption? // A single karaoke line under the avatar

    @State private var textWidth: CGFloat = 0
    @State private var offset: CGFloat = 0

    var body: some View {
        GeometryReader { geo in
            if let caption {
                Text(caption.text)
                    .font(.system(size: 34, weight: .bold))
                    .foregroundStyle(caption.kind == .question
                                     ? Color.yellow : Color.cyan)
                    .lineLimit(1)
                    .fixedSize()
                    .background(widthReader)
                    .offset(x: offset)
                    .onAppear { restart(caption, width: geo.size.width) }
                    .onChange(of: caption.id) { _, _ in
                        restart(caption, width: geo.size.width)
                    }
            }
        }
        .frame(height: 46)
        .clipped()
    }

    private var widthReader: some View {
        GeometryReader { proxy in
            Color.clear
                .onAppear { textWidth = proxy.size.width }
                .onChange(of: proxy.size.width) { _, w in textWidth = w }
        }
    }

    private func restart(_ caption: Caption, width: CGFloat) {
        offset = width
        withAnimation(.linear(duration: max(caption.seconds, 0.4))) {
            offset = -max(textWidth, width)
        }
    }
}

#Preview { ContentView() }
