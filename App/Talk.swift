import Speech
import Combine
import AVFoundation
import NaturalLanguage
import os

struct Interaction: Identifiable {
    enum Kind { case heard, frog, decision, event }
    let id: Int
    let at: Date
    let kind: Kind
    let text: String
}

struct Caption: Equatable {
    enum Kind { case question, answer }
    let text: String
    let kind: Kind
    let seconds: Double
    let id: Int
}

private struct Utterance {
    let text: String     // as written: transcript + caption
    let spoken: String   // as voiced: numbers/abbreviations expanded
    let pcm: [Float]
    let mark: Int        // KV position through this sentence's tokens
    let speed: Float     // synthesis speed; a change forces a re-synth
}

final class Talk: NSObject, ObservableObject {

    @Published var transcript_log: [String] = []
    @Published var interactions: [Interaction] = []
    private var interactionSeq = 0
    @Published var is_running: Bool = false   // session on
    @Published var is_listening: Bool = false // mic + analyzer live
    @Published var is_speaking: Bool = false  // frog is talking
    @Published var is_thinking: Bool = false  // generating, not yet speaking
    @Published var is_loading: Bool = false   // models loading
    @Published var isPaused: Bool = false     // user paused the frog's voice
    @Published var micMuted: Bool = false     // user muted the mic (independent)
    @Published var storyHeld: Bool = false    // story paused by voice ("stop")
    @Published var hint: String = ""          // suggested question when idle
    // Hints stay hidden behind the (?) badge until asked for; resets
    // every launch on purpose.
    @Published var hintsEnabled = false
    // iOS yield A/B: ON pauses playback while the child speaks, OFF is
    // the old volume duck. Flipped from the debug console.
    @Published var voiceYield: Bool =
        UserDefaults.standard.object(forKey: "voiceYield") as? Bool ?? true {
        didSet {
            UserDefaults.standard.set(voiceYield, forKey: "voiceYield")
            if !voiceYield { audio.endYield() }
        }
    }
    // A/B by ear: ON round-trips every spoken buffer through Float16,
    // auditioning fp16 as the future cache/storage default.
    @Published var audioFP16: Bool =
        UserDefaults.standard.bool(forKey: "audioFP16") {
        didSet { UserDefaults.standard.set(audioFP16, forKey: "audioFP16") }
    }
    @Published var status: String = "Tap the frog to start"
    @Published var volumeLow = false          // output muted or near-zero
    @Published var permissionDenied = false   // mic or speech access refused
    @Published var spokenTextDone = false     // a read-aloud (EULA/Access) ended

    private var hints: HintManager?

    private var convoTimer: Timer?
    private var lastTurnAt = Date()
    private var conversationActive = false
    private static let idleResetAfter: TimeInterval = 5 * 60

    let brainStore = ModelStore()
    @Published var brainDownloading = false
    @Published var brainProgress: Double = 0
    @Published var brainAvailable = false
    // True once the brain is loaded AND the frog has greeted ("All done…" on
    // first run, or the opening on a return launch). The orb controls key off
    // this, not brainAvailable, which flips at mere download completion.
    @Published var ready = false
    @Published var needsBrain = false
    private var downloadStartedAt = Date()
    private var storyTold = false
    private var autoWoke = false   // first-run auto-start fired once
    private var commandsIntroduced = false   // voice-commands intro, per launch
    private var brainOffered = false   // brain-fetch line spoken once per launch
    private var speakGen = 0   // generation token for onboarding read-aloud
    private static let onboardingSpeed: Float = 1.2   // EULA / Access only

    private var brain: Brain?
    private var tts: TTS?
    @Published var brainLabel = "No brain yet" // which model is answering
    @Published var lastMetrics: TurnMetrics?   // last turn's pp/tg stats
    @Published var ttfsAvg: Double = 0   // ask -> first sound EMA (s)
    @Published var ttftAvg: Double = 0   // prefill seconds EMA
    @Published var caption: Caption?           // karaoke line under the avatar
    private var captionSeq = 0                 // bumped per line

    private let questionVoice = "Kiki"      // narrator for hint prompts
    // The per-voice prior lives in Swift, not the engine: raw speed 1.0
    // plays Kiki at her hot native rate.
    private var questionSpeed: Float {
        Float(Voice(rawValue: questionVoice)?.prior ?? 1.0)
    }

    private var currentVoice: String {
        UserDefaults.standard.string(forKey: "frogVoice")
            ?? Voice.luna.rawValue
    }

    private var currentSpeed: Float {
        let stored = UserDefaults.standard.double(forKey: "frogSpeed")
        let control = stored > 0 ? stored : 1.0
        let prior = Voice(rawValue: currentVoice)?.prior ?? 1.0
        return Float(control * prior)
    }

    private let audio = AudioTopology()
    private let playback: Playback

    private let listener = Listener()

    private var lastUserLineIndex: Int?

    private let turnQueue = DispatchQueue(label: "frog.turn")
    // Serializes raw backend compute only (a turn's generate, the gate's
    // ctx decode, reprime). turnQueue cannot serve: runTurn holds it until
    // the last sentence is PLAYED, which would starve mid-speech gating.
    private let brainQueue = DispatchQueue(label: "frog.brain")
    private let synthQueue = DispatchQueue(label: "frog.synth")
    private let playbackQueue = DispatchQueue(label: "frog.playback")
    private let promptVolume: Float = 0.5
    private let liveQueue = OSAllocatedUnfairLock<SentenceQueue?>(
        initialState: nil)
    private let speechCache = SpeechCache()
    private let warming = OSAllocatedUnfairLock(initialState: false)
    // Set when an answer turn is committed, cleared at its first voiced
    // sentence - non-nil therefore means "asked, nothing voiced yet".
    private let askedStamp = OSAllocatedUnfairLock<Date?>(
        initialState: nil)
    private let turnText = OSAllocatedUnfairLock<String?>(
        initialState: nil)
    // Mirrors ttfsAvg for reads off the main thread (filler policy).
    private let ttfsState: OSAllocatedUnfairLock<Double>

    // The cross-thread control bits. Each is an independent concept; they
    // share one mutex only to shrink the lock zoo, never read or written as a
    // group, so the single lock changes no observable ordering.
    private struct Flags {
        var consent    = false
        var barge      = false
        var injecting  = false
        var storyPaused = false
        var assistant  = false
        var replay     = false   // restart the sentence being voiced
        var yielding   = false   // auto-paused while the child speaks
    }
    private let flags = OSAllocatedUnfairLock(initialState: Flags())

    private let router = IntentRouter()
    private var intentAnalyzer: Analyzer?
    // VAD.md gate 1: mid-speech utterances ask "needs attention?" before
    // they may barge; No lets the story keep going. Off when nil.
    private var gates: Gates?
    // Tier-2 LLM router — ABLATED everywhere for now: even with the echo
    // guard its routing adds no value over the cheap tiers, while costing a
    // second KV, a primed few-shot, and ~0.7s per analyzed utterance.
    // Keep the code; re-enable (was: ramTotal > 4GB) once the prompt or the
    // model is smarter. The cheap tiers route everything (unmatched -> answer).
    private let analyzerEnabled = false
    private var utterBuffer = ""
    private var bufferTimer: Timer?
    private var bufferStart = Date()
    private var controlActed = false   // a partial already handled this utterance

    private func setBarge(_ v: Bool) {
        flags.withLock { f in f.barge = v }
        if v { liveQueue.withLock { q in q }?.close() }
    }

    private func barged() -> Bool { flags.withLock { f in f.barge } }

    private func setStoryPaused(_ v: Bool) {
        let was = flags.withLock { f -> Bool in
            let old = f.storyPaused
            f.storyPaused = v
            return old
        }
        if was != v { trace(.info, "storyPaused \(was) -> \(v)") }
        DispatchQueue.main.async { self.storyHeld = v }
    }

    private func storyPaused() -> Bool {
        flags.withLock { f in f.storyPaused }
    }

    private func setInjecting(_ v: Bool) {
        flags.withLock { f in f.injecting = v }
    }

    private func isInjecting() -> Bool { flags.withLock { f in f.injecting } }

    private func setConsent(_ v: Bool) {
        flags.withLock { f in f.consent = v }
    }

    private func consentOpen() -> Bool { flags.withLock { f in f.consent } }

    private func setAssistant(_ v: Bool) {
        flags.withLock { f in f.assistant = v }
    }

    private func assistantBusy() -> Bool {
        flags.withLock { f in f.assistant }
    }

    private func setReplay(_ v: Bool) {
        flags.withLock { f in f.replay = v }
    }

    private func replayAsked() -> Bool { flags.withLock { f in f.replay } }

    private func setYielding(_ v: Bool) {
        flags.withLock { f in f.yielding = v }
    }
    private func yielding() -> Bool { flags.withLock { f in f.yielding } }

    private let echo = EchoGuard()

    override init() {
        playback = Playback(engine: audio.outputEngine)
        let seed = Memory.ramTotal <= 4 * Memory.GB ? 1.0 : 0.3
        ttfsState = OSAllocatedUnfairLock(initialState: seed)
        super.init()
        ttfsAvg = seed
        listener.micGate = { [weak self] in
            if let self { !self.isInjecting() && !self.micMuted } else { false }
        }
        listener.isActive = { [weak self] in self?.is_running ?? false }
        listener.onRearm = { [weak self] in self?.controlActed = false }
        listener.onText = { [weak self] text, isFinal in
            await self?.handleHeard(text, isFinal: isFinal)
        }
        listener.onMono = { [weak self] mono in self?.audio.onMicBuffer(mono) }
        audio.duckBusy = { [weak self] in self?.assistantBusy() ?? false }
        audio.onYield = { [weak self] on in
            DispatchQueue.main.async { self?.applyYield(on) }
        }
        audio.onInterruptionEnded = { [weak self] in
            self?.resumeAfterBackground()
        }
        NotificationCenter.default.addObserver(
            forName: .AVAudioEngineConfigurationChange,
            object: audio.inputEngine, queue: .main) { [weak self] _ in
            if let self {
                trace(.warn, "audio config change: input running=" +
                             "\(self.audio.inputEngine.isRunning) " +
                             "is_running=\(self.is_running)")
                if self.is_running, !self.audio.inputEngine.isRunning {
                    do {
                        try self.audio.inputEngine.start()
                    } catch {
                        trace(.error, "engine restart failed: \(error)")
                    }
                }
            }
        }
        brainStore.$isDownloading.receive(on: DispatchQueue.main)
            .assign(to: &$brainDownloading)
        brainStore.$progress.receive(on: DispatchQueue.main)
            .assign(to: &$brainProgress)
        brainStore.$isPresent.receive(on: DispatchQueue.main)
            .assign(to: &$brainAvailable)
        brainStore.onReady = { [weak self] _ in self?.brainDidDownload() }
        hints = HintManager(onHint: { [weak self] prompt in
            self?.hint = prompt
        }, isIdle: { [weak self] in self?.isConversationIdle ?? false })
        // mirror info+ to stderr from launch:
        trace_set_min_level(trace_level_info)
        audio.wireVolumeMonitor { [weak self] low in
            self?.volumeLow = low
        }
    }

    func toggle() {
        if is_running {
            stop()
        } else {
            start()
        }
    }

    func togglePause() {
        if is_running {
            isPaused.toggle()
            trace(.info, "togglePause isPaused=\(isPaused)")
            if isPaused {
                playback.pause()
                status = "Paused — tap to continue"
            } else {
                if !barged() { playback.play() }
                status = is_speaking ? "🐸 speaking…" : "Listening…"
            }
        }
    }

    // The mic is independent of pause: muting stops listening while the frog
    // keeps talking; pausing freezes the voice while the mic stays open.
    func toggleMute() {
        if is_running {
            micMuted.toggle()
            trace(.info, "toggleMute micMuted=\(micMuted)")
            if micMuted {
                status = "Muted — tap the mic to listen"
            } else {
                status = is_speaking ? "🐸 speaking…" : "Listening…"
            }
        }
    }

    func start() {
        audio.configureSession()
        AVAudioApplication.requestRecordPermission { [weak self] mic in
            if let self {
                if mic {
                    SFSpeechRecognizer.requestAuthorization { status in
                        DispatchQueue.main.async {
                            if status == .authorized {
                                self.is_running = true
                                self.loadThenListen()
                            } else {
                                self.permissionDenied = true
                            }
                        }
                    }
                } else {
                    DispatchQueue.main.async { self.permissionDenied = true }
                }
            }
        }
    }

    func stop() {
        note(.event, "session stop")
        is_running = false
        is_listening = false
        is_speaking = false
        is_thinking = false
        ready = false
        status = "Tap the frog to start"
        needsBrain = false
        caption = nil
        setInjecting(false)
        setConsent(false)
        setStoryPaused(false)
        setYielding(false)
        controlActed = false
        clearBuffer()
        hints?.stopCycle()
        convoTimer?.invalidate(); convoTimer = nil
        conversationActive = false
        setBarge(true)
        playback.interrupt()
        listener.stop()
        playback.interrupt()
        audio.stopAll()
        audio.inputEngine.inputNode.removeTap(onBus: 0)
        playback.reset()
        brain?.reset()
        speakStartPrompt()   // invite the next tap, spoken at half volume
    }

    func restart() { wipeAndRebrain(reprimeAge: nil) }

    func setAge(_ age: Int) { wipeAndRebrain(reprimeAge: age) }

    private func wipeAndRebrain(reprimeAge: Int?) {
        note(.event, reprimeAge != nil
             ? "restart (age \(reprimeAge ?? 0))" : "restart")
        setBarge(true)
        setStoryPaused(false)
        setYielding(false)
        playback.interrupt()
        transcript_log.removeAll()
        lastUserLineIndex = nil
        caption = nil
        conversationActive = false
        isPaused = false
        turnQueue.async { [weak self] in
            if let self {
                if let reprimeAge {
                    // reprime prefills (backend compute) — serialize with
                    // any in-flight gate decode; reset is KV-only.
                    self.brainQueue.sync {
                        self.brain?.reprime(forAge: reprimeAge)
                    }
                } else {
                    self.brain?.reset()
                }
                self.setAssistant(false)
                self.setBarge(false)
                DispatchQueue.main.async {
                    self.is_thinking = false
                    self.is_speaking = false
                    if self.is_running { self.status = "Listening…" }
                }
                if self.is_running { self.speakOpening() }
            }
        }
    }

    // Locking the phone (or any session interruption) deactivates the audio
    // session and stops the engine; the analyzer survives, merely starved of
    // input. Reactivating the session and restarting the engine is enough —
    // the installed tap feeds the same continuation and recognition resumes.
    // Called from the interruption-ended notification and from the scene
    // returning to .active; idempotent when nothing is wrong.
    func resumeAfterBackground() {
        if is_running {
            audio.configureSession()
            if !audio.inputEngine.isRunning {
                do {
                    try audio.inputEngine.start()
                    trace(.info, "audio resumed after background")
                } catch {
                    trace(.error, "audio resume failed: \(error)")
                }
            }
        }
    }

    // The start prompt needs only the TTS, so it is voiced before the slow
    // brain load instead of 3-4s after launch behind it.
    func preload() {
        turnQueue.async { [weak self] in
            if let self, self.ensureTTS() {
                self.startWarming()   // joke (if no brain) -> prompts -> fillers
                if self.brainStore.presentOnDisk() {
                    self.speakStartPromptNow()
                    self.ensureBrain()
                } else {
                    self.autoWake()
                }
            }
        }
    }

    // First run after install: no brain on disk yet. Wake on our own,
    // without waiting for a frog tap, so we can greet, start the
    // download, and tell the story while it lands. One-shot per launch.

    // Delayed a beat: with no brain on disk the TTS load is fast enough that
    // an immediate start() races app foregrounding — the playAndRecord
    // session activation fails ('!pla') and the input node reports 0 Hz.
    private func autoWake() {
        DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [weak self] in
            if let self, !self.autoWoke, !self.is_running {
                self.autoWoke = true
                self.start()
            }
        }
    }

    private let loadLock = NSLock()
    private var ttsLoaded = false
    private var brainLoaded = false   // attempted; brain stays nil w/o a file

    @discardableResult
    private func ensureModels() -> Bool {
        let ok = ensureTTS()
        if ok { ensureBrain() }
        return ok
    }

    @discardableResult
    private func ensureTTS() -> Bool {
        loadLock.lock(); defer { loadLock.unlock() }
        if !ttsLoaded {
            DispatchQueue.main.async {
                self.is_loading = true
                if !self.is_running { self.status = "Waking the frog…" }
            }
            ttsLoaded = loadTTS()
            let ok = ttsLoaded
            DispatchQueue.main.async {
                self.is_loading = false
                if !ok { self.status = "Model files missing" }
            }
        }
        return ttsLoaded
    }

    private func ensureBrain() {
        loadLock.lock(); defer { loadLock.unlock() }
        if !brainLoaded {
            DispatchQueue.main.async { self.is_loading = true }
            loadBrain()
            brainLoaded = true
            startWarming()   // no-op if already running from preload
            DispatchQueue.main.async {
                self.is_loading = false
                if !self.is_running { self.status = "Tap the frog to start" }
            }
        }
    }

    private func loadThenListen() {
        turnQueue.async { [weak self] in
            if let self {
                let ok = self.ensureModels()
                DispatchQueue.main.async {
                    if ok && self.brain != nil {
                        self.speakIntroThenListen()
                    } else if ok {
                        self.startAudio()
                    } else {
                        self.is_running = false
                        self.status = "Model files missing"
                    }
                }
            }
        }
    }

    private func loadTTS() -> Bool {
        func res(_ name: String, _ ext: String) -> String? {
            Bundle.main.path(forResource: name, ofType: ext)
        }
        var ok = false
        if let gguf   = res("kittens", "gguf"),
           let voices = res("voices", "safetensors"),
           let rules  = res("en_rules", ""),
           let list   = res("en_list", "") {
            tts = TTS(gguf: gguf, voices: voices, rules: rules, list: list)
            ok = tts != nil   // the essential engine; the brain is optional
        }
        return ok
    }

    private func loadBrain() {
        if brainStore.presentOnDisk(),
           let metallib = Bundle.main.url(
               forResource: "default", withExtension: "metallib")?.path,
           let big = LLM(modelPath: ModelStore.modelURL.path,
                         metallibPath: metallib) {
            brain = big
            if analyzerEnabled { intentAnalyzer = Analyzer(brain: big) }
            gates = Gates(brain: big)
        }
        let label = brain != nil ? ModelStore.modelLabel : "No brain yet"
        DispatchQueue.main.async { self.brainLabel = label }
    }

    private func startAudio() {
        Task {
            do {
                try await self.startAudioAsync()
            } catch {
                trace(.error, "start failed: \(error)")
            }
        }
    }

    private func startAudioAsync() async throws {
        if let (transcriber, targetFormat) = try await listener.prepare() {
            try await startListening(targetFormat, transcriber)
        }
    }

    private func startListening(
        _ targetFormat: AVAudioFormat,
        _ transcriber: Transcriber
    ) async throws {
        let input = audio.inputEngine.inputNode
        // The talk-first intro already ran the engine for playback (shared
        // with the mic on iOS); voice processing cannot be enabled on a
        // running engine (-10849) and the input then reads 0 Hz. Stop it;
        // listen() restarts it with the tap installed.
        if audio.inputEngine.isRunning { audio.inputEngine.stop() }
        do {
            try input.setVoiceProcessingEnabled(true)
        } catch {
            trace(.error, "VP failed: \(error)")
        }
        audio.logVPFormats(input)
        let sourceFormat = input.outputFormat(forBus: 0)
        // A failed session activation (start() racing app foregrounding)
        // leaves the input node at 0 Hz / 0 ch; installTap on that format
        // throws an AVFAudio NSException and kills the process. Bail to the
        // tap-to-start state instead — the next tap reactivates the session.
        if sourceFormat.sampleRate > 0, sourceFormat.channelCount > 0 {
            try await listen(input, sourceFormat, targetFormat, transcriber)
        } else {
            trace(.error, "mic format \(Int(sourceFormat.sampleRate))/" +
                          "\(sourceFormat.channelCount)ch unusable — " +
                          "audio session inactive?")
            await MainActor.run {
                self.is_running = false
                self.status = "Tap the frog to start"
            }
        }
    }

    private func listen(
        _ input: AVAudioInputNode,
        _ sourceFormat: AVAudioFormat,
        _ targetFormat: AVAudioFormat,
        _ transcriber: Transcriber
    ) async throws {
        playback.attach()
        playback.volume = frogGain
        listener.installTap(input, sourceFormat, targetFormat)
        audio.inputEngine.prepare()
        try audio.inputEngine.start()
        try audio.startOutput()
        listener.attach(transcriber)
        let hasBrain = brain != nil
        trace(.info, "listening started (hasBrain=\(hasBrain))")
        await MainActor.run {
            self.is_listening = true
            self.startConvoTimer()
            if hasBrain {
                self.ready = true
                self.status = "Listening… say hi to the frog"
                if self.hintsEnabled { self.hints?.startCycle() }
            } else {
                self.status = "Tap the wand or say “yes”"
            }
        }
        if !hasBrain { offerBrainFetch() }   // greeting already spoken
    }

    private func speakBlock(_ text: String) {
        prerender(text)
        let pending = OSAllocatedUnfairLock(initialState: text)
        speakSentences(.answer) { [weak self] in
            var piece: (String, Int)? = nil
            if let self, !self.barged() {
                piece = pending.withLock { buffer -> (String, Int)? in
                    var cut: (String, Int)? = nil
                    if !buffer.isEmpty {
                        if let end = SpeechText.sentenceCut(buffer) {
                            cut = (String(buffer[..<end]), 0)
                            buffer = String(buffer[end...])
                        } else {
                            cut = (buffer, 0)
                            buffer = ""
                        }
                    }
                    return cut
                }
            }
            return piece
        }
    }

    // Speak one assistant line on the turn queue, bracketed by the
    // assistant/barge flags so every announcement keeps that pairing in one
    // place. onStart/onEnd run on the main actor before and after the speech.

    private func announce(_ line: String,
                          onStart: @escaping () -> Void,
                          onEnd: @escaping () -> Void) {
        turnQueue.async { [weak self] in
            if let self, self.is_running {
                self.setAssistant(true)
                self.setBarge(false)
                DispatchQueue.main.async { onStart() }
                self.speakBlock(line)
                self.setAssistant(false)
                DispatchQueue.main.async { onEnd() }
            }
        }
    }

    // Speaks a stream of sentences with the next one synthesized while the
    // current plays, so there is no gap between them. `pull` yields the
    // next raw sentence (nil ends the stream) and may block on a producer;
    // `onSpeak` runs just before each sentence is voiced (transcript, UI).
    // Synthesis runs one step ahead on synthQueue; playback blocks on the
    // caller's thread. Honors barge-in.

    private func speakSentences(
        _ kind: Caption.Kind,
        onSpeak: ((String) -> Void)? = nil,
        onPlayed: ((Int) -> Void)? = nil,
        pull: @escaping @Sendable () -> (String, Int)?
    ) {
        let ahead = OSAllocatedUnfairLock<Utterance?>(initialState: nil)
        var current = synthQueue.sync { self.prepareUtterance(pull) }
        while !barged(), let utterance = current {
            let ready = DispatchSemaphore(value: 0)
            synthQueue.async { [weak self] in
                let prepared = self?.prepareUtterance(pull)
                ahead.withLock { slot in slot = prepared }
                ready.signal()
            }
            pauseWhileBackgrounded()
            holdWhilePaused()
            if !barged() {
                onSpeak?(utterance.text)
                echo.noteBotSpeech(utterance.spoken)
                var pcm = utterance.pcm
                var synthesized = utterance.speed
                var playing = true
                while playing {
                    setReplay(false)
                    publishCaption(utterance.text, kind,
                                   seconds: captionSeconds(pcm))
                    speakSentence(pcm)
                    playing = replayAsked() && !barged()
                    if playing && synthesized != currentSpeed {
                        let redone = synthQueue.sync {
                            tts?.synth(utterance.spoken,
                                       voice: currentVoice,
                                       speed: currentSpeed)
                        }
                        if let redone { pcm = redone }
                        synthesized = currentSpeed
                    }
                }
                if !barged() { onPlayed?(utterance.mark) }
            }
            ready.wait()
            current = ahead.withLock { slot in slot }
        }
    }

    // A pause that lands between sentences must hold the loop HERE: letting
    // it advance would publish the next sentence's caption, transcript line,
    // and "speaking" status while nothing is voiced — the karaoke line
    // scrolls by unspoken and the "Paused" status gets overwritten.
    private func holdWhilePaused() {
        while (storyPaused() || isPaused || yielding()) && !barged() {
            Thread.sleep(forTimeInterval: 0.05)
        }
    }

    // Pulls the next speakable sentence (with its KV mark) and synthesizes
    // it, skipping empties and low-memory beats. Always called on
    // synthQueue so tts.synth stays single-threaded. nil ends the stream.
    private func prepareUtterance(_ pull: () -> (String, Int)?) -> Utterance? {
        var result: Utterance? = nil
        var searching = true
        while searching {
            if let raw = pull() {
                let text = SpeechText.cleanForDisplay(raw.0)
                let spoken = SpeechText.spokenForm(text)
                let speed = currentSpeed
                let voice = currentVoice
                if !text.isEmpty, !Memory.isLow(),
                   let pcm = cachedOrSynth(spoken, voice, speed) {
                    result = Utterance(text: text, spoken: spoken,
                                       pcm: pcm, mark: raw.1, speed: speed)
                    searching = false
                } else if !text.isEmpty, Memory.isLow() {
                    trace(.warn, "skipping TTS, low memory: " +
                          "\(Memory.mb(Memory.available())) budget left")
                }
            } else {
                searching = false
            }
        }
        return result
    }

    // Every spoken sentence consults the cache; only the fixed Script
    // phrases are stored, so dynamic answers never grow the cache.
    private func cachedOrSynth(_ spoken: String, _ voice: String,
                               _ speed: Float) -> [Float]? {
        var pcm = speechCache.cached(spoken, voice: voice, speed: speed)
        if pcm == nil {
            pcm = tts?.synth(spoken, voice: voice, speed: speed)
            if let pcm, Script.cacheableSpoken.contains(spoken) {
                speechCache.store(spoken, voice: voice, speed: speed,
                                  pcm: pcm)
            }
        }
        return pcm
    }

    private var isConversationIdle: Bool {
        is_listening && !is_speaking && !is_thinking && !assistantBusy()
    }

    private func startConvoTimer() {
        convoTimer?.invalidate()
        convoTimer = Timer.scheduledTimer(
            withTimeInterval: 60, repeats: true) { [weak self] _ in
            self?.idleTick()
        }
    }

    private func idleTick() {
        if conversationActive,
           Date().timeIntervalSince(lastTurnAt) > Self.idleResetAfter {
            conversationActive = false
            turnQueue.async { [weak self] in
                self?.brain?.reset()
                trace(.info, "idle reset: conversation rewound")
            }
        }
    }

    private func offerBrainFetch() {
        setConsent(true)
        if brainOffered {
            // Already greeted this launch (e.g. the orb was tapped and the
            // session restarted): restore the prompt without a second line.
            DispatchQueue.main.async {
                self.needsBrain = true
                self.hint = ""
                if self.is_running { self.status = "Tap the wand or say “yes”" }
            }
        } else {
            brainOffered = true
            let line = "Yikes! Whoops…, I've forgotten my brain. " +
                       "I left it out on the network. " +
                       "Tap the magic wand, or just say yes, " +
                       "and I'll go fetch it."
            announce(line, onStart: { [weak self] in
                if let self {
                    self.logFrog(line)
                    self.needsBrain = true
                    self.hint = ""
                    self.status = "Tap the wand or say “yes”"
                }
            }, onEnd: { [weak self] in
                if let self {
                    self.is_speaking = false
                    if self.is_running {
                        self.status = "Tap the wand or say “yes”"
                    }
                }
            })
        }
    }

    func fetchBrain() {
        if !brainStore.isDownloading, !brainStore.isPresent {
            setConsent(false)
            DispatchQueue.main.async {
                self.needsBrain = false
                self.logFrog(
                    "Fetching my brain, this can take a little while.")
                self.status = "Downloading the brain…"
            }
            brainStore.startDownload()
            downloadStartedAt = Date()
            let line = "Let me grab my brain from the internet. This might " +
                       "take a little while, so here is a story while we wait."
            turnQueue.async { [weak self] in
                if let self, self.is_running {
                    self.setAssistant(true)
                    self.setBarge(false)
                    self.speakBlock(line)
                    self.tellDownloadStory()
                    self.setAssistant(false)
                    DispatchQueue.main.async { self.is_speaking = false }
                }
            }
        }
    }

    // Told once while the brain downloads, with the mic muted so it plays
    // uninterrupted. A short tale that ends well before the download does.

    private func tellDownloadStory() {
        if !storyTold, brainStore.isDownloading {
            storyTold = true
            setInjecting(true)
            setBarge(false)
            speakBlock(Script.story)
            setInjecting(false)
        }
    }

    private func handleBrainConsent(_ text: String) {
        if Script.isAffirmative(text) {
            fetchBrain()
        } else {
            let line = "I still need my brain first. Tap the magic wand, " +
                       "or say yes, and I'll fetch it."
            announce(line, onStart: { [weak self] in
                self?.logFrog(line)
            }, onEnd: { [weak self] in
                if let self {
                    self.is_speaking = false
                    if self.is_running {
                        self.status = "Tap the wand or say “yes”"
                    }
                }
            })
        }
    }

    // The heavy load (LLM init + gate prime, ~12s) runs on brainQueue so it
    // overlaps the opening story playing on turnQueue instead of waiting behind
    // it. Only the assignment and the "all done" line hop to turnQueue, where
    // they fall in naturally after the story.
    private func brainDidDownload() {
        brainQueue.async { [weak self] in
            if let self {
                // The init is Metal/CPU heavy; running it while a sentence
                // plays starves the audio render and crackles. Hold until the
                // frog is idle (the short story is long over by typical
                // download times) so it loads in silence.
                while self.is_running && self.assistantBusy() {
                    Thread.sleep(forTimeInterval: 0.1)
                }
            }
            if let self, self.is_running {
                let metallib = Bundle.main.url(
                    forResource: "default", withExtension: "metallib")?.path
                let big = metallib.flatMap { path in
                    LLM(modelPath: ModelStore.modelURL.path,
                        metallibPath: path)
                }
                let preparedGates = big.flatMap { brain in Gates(brain: brain) }
                let preparedAnalyzer = self.analyzerEnabled
                    ? big.flatMap { brain in Analyzer(brain: brain) } : nil
                let line = big != nil
                    ? "I just got my brain back. Ask me anything."
                    : "My brain downloaded, but I couldn't load it this time."
                self.turnQueue.async {
                    if self.is_running {
                        if let big {
                            self.brain = big
                            self.gates = preparedGates
                            self.intentAnalyzer = preparedAnalyzer
                        }
                        DispatchQueue.main.async {
                            self.needsBrain = false
                            self.logFrog(line)
                            if self.brain != nil {
                                self.brainLabel = ModelStore.modelLabel
                                self.status = "Listening…"
                                if self.hintsEnabled {
                                    self.hints?.startCycle()
                                }
                            }
                        }
                        self.setAssistant(true)
                        self.setBarge(false)
                        self.speakBlock(line)
                        self.setAssistant(false)
                        DispatchQueue.main.async {
                            self.is_speaking = false
                            // Controls appear only now, after "...got my brain
                            // back" is spoken and the brain is loaded.
                            if self.brain != nil { self.ready = true }
                        }
                    }
                }
            }
        }
    }

    func enableHints() {
        hintsEnabled = true
        if is_running { hints?.startCycle() }
    }

    func hintPrevious() { hints?.previous() }

    func hintNext() { hints?.next() }

    func hintFreeze() { hints?.freeze() }

    // Tap -> the frog TALKS first: the once-per-launch instructions (voiced,
    // never logged), a beat, then the greeting — all with the mic OFF, so
    // nothing it says can echo back as a command. Listening starts only
    // after the greeting finishes.
    private func speakIntroThenListen() {
        DispatchQueue.main.async { self.status = "🐸 talking…" }
        turnQueue.async { [weak self] in
            if let self, self.is_running {
                self.playback.attach()
                self.playback.volume = self.frogGain
                self.setAssistant(true)
                self.setBarge(false)
                if !self.commandsIntroduced {
                    self.commandsIntroduced = true
                    self.speakBlock(Script.commandsIntro)
                    Thread.sleep(forTimeInterval: 1)
                }
                let line = ([Script.openingLine] + Script.additionalOpeningLines)
                    .randomElement() ?? Script.openingLine
                DispatchQueue.main.async { self.logFrog(line) }
                self.speakBlock(line)
                self.setAssistant(false)
                DispatchQueue.main.async {
                    self.is_speaking = false
                    self.startAudio()
                }
            }
        }
    }

    private func speakOpening() {
        let line = ([Script.openingLine] + Script.additionalOpeningLines)
            .randomElement() ?? Script.openingLine
        if tts != nil {
            announce(line, onStart: { [weak self] in
                if let self {
                    self.logFrog(line)
                    self.status = "🐸 …"
                    self.hint = ""
                }
            }, onEnd: { [weak self] in
                if let self {
                    self.is_speaking = false
                    if self.is_running { self.status = "Listening…" }
                }
            })
        }
    }

    private func speakStartPrompt() {
        turnQueue.async { [weak self] in self?.speakStartPromptNow() }
    }

    // Runs on turnQueue. Needs only the TTS, so it can speak while the
    // brain is still loading.
    private func speakStartPromptNow() {
        if !is_running, tts != nil,
           let pcm = synthQueue.sync(execute: {
               cachedOrSynth(Script.startPrompt, currentVoice,
                             currentSpeed)
           }), !pcm.isEmpty {
            DispatchQueue.main.async {
                if !self.is_running {
                    self.audio.configureSession()
                    self.playback.playPrompt(pcm, volume: self.promptVolume)
                }
            }
        }
    }

    // Experimental: read onboarding text (EULA, Access) aloud in Luna over a
    // playback-only session so it never prompts for the mic. A generation
    // token guards against the lifecycle race where the old screen's
    // disappearance lands after the new screen starts its own read; only the
    // current generation plays and flips spokenTextDone for the button.
    func speakText(_ text: String) {
        speakGen += 1
        let gen = speakGen
        spokenTextDone = false
        turnQueue.async { [weak self] in
            var pcm: [Float]? = nil
            if let self, self.ensureTTS() {
                let spoken = SpeechText.spokenForm(
                    SpeechText.cleanForDisplay(text))
                pcm = self.synthQueue.sync(execute: {
                    self.tts?.synth(spoken, voice: Voice.luna.rawValue,
                                    speed: Self.onboardingSpeed)
                })
            }
            DispatchQueue.main.async {
                if let self, self.speakGen == gen {
                    if let pcm, !pcm.isEmpty {
                        self.audio.configurePlaybackSession()
                        self.playback.playPrompt(pcm, volume: 1.0) {
                            [weak self] in
                            if let self, self.speakGen == gen {
                                self.spokenTextDone = true
                            }
                        }
                    } else {
                        self.spokenTextDone = true   // nothing to wait for
                    }
                }
            }
        }
    }

    func stopText() {
        speakGen += 1   // supersede any read in flight or playing
        playback.stopPrompt()
    }


    // Volatile (partial) results drive the fast control-phrase path; finals
    // route through the 3-tier router (phrase table, heuristics, optional LLM),
    // so backchannel no longer barges. Owns the SPEECH re-arm (its results end
    // only on error/stop, since start(inputSequence:) returns promptly);
    // dictation re-arm lives in runAnalyzer off analyzeSequence's return.
    // Two typed loops because `.text` is declared on each concrete Result, not
    // the shared SpeechModuleResult protocol; `.isFinal` is shared.

    private func handleHeard(_ text: String, isFinal: Bool) async {
        let routable = text.isEmpty ? nil : echo.filtered(text)
        if let routable, !routable.isEmpty {
            if routable != text {
                trace(isFinal ? .info : .debug,
                      "echo prefix stripped -> '\(routable)'")
                note(.event, "echo prefix stripped -> '\(routable)'")
            }
            if isFinal {
                let punct = SpeechText.isPunctuationOnly(routable)
                await MainActor.run { self.routeFinal(routable, punct: punct) }
            } else {
                await MainActor.run { self.routeControlPartial(routable) }
            }
        }
    }

    // Tier 0/1 on the main actor; the LLM tier (when speech is left over and
    // the brain is idle) runs on turnQueue so it never overlaps generation.
    // Acts on a partial result for control phrases only, so "stop"/"pause"/
    // "keep going" fire fast instead of waiting for the final (which lets the
    // frog talk over the child and garbles recognition). Everything else
    // waits for the final. controlActed dedupes against the matching final.

    private func routeControlPartial(_ text: String) {
        if !controlActed, !echo.selfEcho(text),
           case .act(let action) = router.classify(convState(), text) {
            switch action {
                case .pause, .resume, .stop,
                 .slower, .faster, .louder, .softer:
                controlActed = true
                trace(.info, "partial control \(action) '\(text)'")
                note(.decision, "control(partial) \(action): '\(text)'")
                applyAct(action, raw: text)
                default:
                break
            }
        }
    }

    private func routeFinal(_ text: String, punct: Bool) {
        let alreadyActed = controlActed
        controlActed = false
        trace(.info, "route state=\(convState()) punct=\(punct) " +
                     "acted=\(alreadyActed) consent=\(consentOpen()) " +
                     "dl=\(brainStore.isDownloading) '\(text)'")
        if alreadyActed {
            // a partial already handled this utterance as a control phrase
        } else if brainStore.isDownloading {
            note(.event, "discarded while downloading: '\(text)'")
        } else if punct {
            if let i = lastUserLineIndex, i < transcript_log.count {
                transcript_log[i] += text
            }
        } else {
            hint = ""
            if consentOpen() {
                logUser(text)
                handleBrainConsent(text)
            } else {
                routeUtterance(text)
            }
        }
    }

    private func routeUtterance(_ text: String) {
        appendToBuffer(text)
        let decision = router.classify(convState(), utterBuffer)
        switch decision {
            case .act(.buffer):
            note(.decision, "buffer + timeout: '\(utterBuffer)'")
            armBufferTimeout()
            case .act(let action):
            let raw = utterBuffer
            clearBuffer()
            if echo.selfEcho(raw) {
                note(.event, "self-echo dropped: '\(raw)'")
            } else {
                note(.decision, "act \(action): '\(raw)'")
                applyAct(action, raw: raw)
            }
            case .analyze(let pending):
            clearBuffer()
            routeAnalyze(pending)
        }
    }

    private func applyAct(_ action: RouterAction, raw: String) {
        trace(.info, "act \(action) busy=\(assistantBusy()) " +
                     "paused=\(storyPaused())")
        switch action {
            case .buffer:
            armBufferTimeout()
            case .ignore:
            break
            case .pause:
            if assistantBusy() || storyPaused() { pauseStory() }
            case .resume:
            if storyPaused() { resumeStory() }
            case .stop:
            stop()
            case .slower:
            nudgeSpeed(-0.1)
            case .faster:
            nudgeSpeed(0.1)
            case .louder:
            nudgeVolume(0.25)
            case .softer:
            nudgeVolume(-0.25)
            case .answer(let t):
            logUser(t)
            if assistantBusy() || storyPaused() { bargeNow() }
            handleUserUtterance(t)
        }
    }

    // Voice tuning persists like the Settings controls. Speed applies at
    // synthesis, volume is the player's live gain; either way the sentence
    // being voiced restarts from its beginning so the change is heard at
    // once instead of one sentence later.
    private func nudgeSpeed(_ delta: Double) {
        let stored = UserDefaults.standard.double(forKey: "frogSpeed")
        let control = stored > 0 ? stored : 1.0
        let next = ((control + delta) * 10).rounded() / 10
        let clamped = min(1.2, max(0.8, next))
        UserDefaults.standard.set(clamped, forKey: "frogSpeed")
        trace(.info, "speed \(control) -> \(clamped)")
        startWarming()
        if is_running { status = String(format: "Speed %.1fx", clamped) }
        replayCurrentSentence()
    }

    private func nudgeVolume(_ delta: Float) {
        let clamped = min(1.0, max(0.25, frogGain + delta))
        UserDefaults.standard.set(Double(clamped), forKey: "frogVolume")
        playback.volume = clamped
        trace(.info, "volume -> \(clamped)")
        if is_running {
            // our gain tops out at the device volume; past that only the
            // hardware can help
            status = clamped >= 1.0 && volumeLow
                ? "Turn the device volume up"
                : String(format: "Volume %.0f%%", clamped * 100)
        }
        replayCurrentSentence()
    }

    private var frogGain: Float {
        let stored = UserDefaults.standard.double(forKey: "frogVolume")
        return stored > 0 ? Float(stored) : 1.0
    }

    // Restart the sentence being voiced: stop the player and release
    // speakSentence; the loop replays the same utterance (re-synthesized
    // when the speed changed) without re-logging it. Unlike a barge the
    // KV and the queue are untouched.
    private func replayCurrentSentence() {
        if assistantBusy() && !storyPaused() && !isPaused {
            setReplay(true)
            playback.interrupt()
        }
    }

    // Only run the LLM tier when the brain is free; while it speaks, the
    // shared backend is busy, so a left-over utterance is treated as a turn.
    // Mid-speech utterances pass gate 1 before they may barge the story;
    // a No simply lets it keep going (the VAD.md attention router, gate 1
    // only for now — Yes still hard-barges as before). Idle and paused
    // utterances are turns as always. turnQueue serializes the gate's
    // ctx decode against generation, which shares the one backend.
    private func routeAnalyze(_ text: String) {
        let state = convState()
        trace(.info, "analyze '\(text)' state=\(state) " +
                     "gate=\(gates != nil)")
        if state == .speaking, isRepeatOfPendingTurn(text) {
            note(.decision, "repeat of pending turn dropped: '\(text)'")
            trace(.info, "repeat dropped: '\(text)'")
        } else if state == .speaking, let gates {
            brainQueue.async { [weak self] in
                let attention = gates.needsAttention(text)
                DispatchQueue.main.async {
                    if let self {
                        // The verdict can arrive seconds later (queued
                        // behind a decode burst). A No only drops the
                        // utterance while the frog is STILL talking; if
                        // it finished meanwhile, the child was talking to
                        // a quiet frog — that is a turn, answer it.
                        let speaking = self.assistantBusy()
                        trace(.info, "gate1 \(attention ? "Yes" : "No") " +
                                     "speaking=\(speaking) '\(text)'")
                        self.note(.decision,
                                  "gate1 \(attention ? "Yes" : "No") " +
                                  "speaking=\(speaking): '\(text)'")
                        if attention || !speaking {
                            self.applyAct(.answer(text), raw: text)
                        } else {
                            self.audio.endYield()
                        }
                    }
                }
            }
        } else {
            note(.decision, "answer (\(state)): '\(text)'")
            applyAct(.answer(text), raw: text)
        }
    }

    // The silence loop: slow prefill, nothing voiced yet, the child
    // repeats the question, gate-1 rightly says Yes, the barge aborts
    // the almost-ready answer and doubles the wait. A near-duplicate of
    // the in-flight question heard before its first sound is a repeat.
    private func isRepeatOfPendingTurn(_ text: String) -> Bool {
        var result = false
        let pendingUnvoiced = askedStamp.withLock { stamp in stamp != nil }
        if pendingUnvoiced,
           let turn = turnText.withLock({ value in value }) {
            let heard = Set(SpeechText.normalizedWords(text))
            let asked = Set(SpeechText.normalizedWords(turn))
            let smaller = min(heard.count, asked.count)
            if smaller >= 3 {
                let overlap = heard.intersection(asked).count
                result = Double(overlap) / Double(smaller) >= 0.75
            }
        }
        return result
    }

    private func convState() -> ConvState {
        var state = ConvState.idle
        if storyPaused() {
            state = .paused
        } else if assistantBusy() {
            state = .speaking
        }
        return state
    }

    private func logUser(_ text: String) {
        transcript_log.append("🧸  \(text)")
        lastUserLineIndex = transcript_log.count - 1
        note(.heard, text)
    }

    private func logFrog(_ line: String) {
        transcript_log.append("🐸  \(line)")
        note(.frog, line)
    }

    func note(_ kind: Interaction.Kind, _ text: String) {
        DispatchQueue.main.async {
            self.interactionSeq += 1
            self.interactions.append(Interaction(
                id: self.interactionSeq, at: Date(),
                kind: kind, text: text))
            if self.interactions.count > 400 {
                self.interactions.removeFirst(
                    self.interactions.count - 400)
            }
        }
    }

    private func appendToBuffer(_ text: String) {
        let stale = Date().timeIntervalSince(bufferStart) > 60
        if utterBuffer.isEmpty || stale {
            utterBuffer = text
            bufferStart = Date()
        } else {
            utterBuffer += " " + text
        }
    }

    private func clearBuffer() {
        utterBuffer = ""
        bufferTimer?.invalidate()
        bufferTimer = nil
    }

    private func armBufferTimeout() {
        bufferTimer?.invalidate()
        bufferTimer = Timer.scheduledTimer(
            withTimeInterval: 1.5, repeats: false) { [weak self] _ in
            self?.flushBuffer()
        }
    }

    private func flushBuffer() {
        let pending = utterBuffer
        clearBuffer()
        if !pending.isEmpty {
            note(.decision, "buffer flush: '\(pending)'")
            routeAnalyze(pending)
        }
    }

    // Non-destructive: pause the player mid-sentence (the proven manual-pause
    // path) and keep the KV. The mic stays live (isPaused is untouched) so a
    // spoken "keep going" is still heard. Resume restarts playback.

    // The iOS energy yield: the frog stops mid-word while the child
    // speaks and picks back up after a short silence. OFF (A/B) falls
    // back to the volume duck. Distinct from isPaused (manual) and
    // storyPaused (voice command): yielding self-resumes.
    private func applyYield(_ on: Bool) {
        if !voiceYield {
            playback.volume = on ? frogGain * 0.3 : frogGain
        } else if on {
            if assistantBusy() && !isPaused && !storyPaused() && !barged() {
                setYielding(true)
                playback.pause()
                note(.event, "yield")
            }
        } else if yielding() {
            setYielding(false)
            if !isPaused && !storyPaused() && !barged() {
                playback.play()
            }
            note(.event, "yield end")
        }
    }

    private func pauseStory() {
        trace(.info, "pauseStory")
        note(.event, "story paused (voice)")
        setStoryPaused(true)
        playback.pause()
        if is_running { status = "Paused. Say keep going to continue." }
    }

    // Resume replays the interrupted sentence from its start (VAD.md
    // "resume with context"): a cold mid-word continuation is harder to
    // follow than hearing the short sentence again.
    private func resumeStory() {
        trace(.info, "resumeStory")
        note(.event, "story resumed (voice)")
        setStoryPaused(false)
        if playback.isReady && !isPaused {
            setReplay(true)
            playback.interrupt()
        }
        if is_running { status = "🐸 speaking…" }
    }

    private func bargeNow() {
        trace(.info, "bargeNow")
        note(.event, "barge")
        setYielding(false)
        setStoryPaused(false)
        setBarge(true)
        playback.interrupt()
        is_speaking = false
    }

    private func handleUserUtterance(_ text: String) {
        if let brain, tts != nil {
            askedStamp.withLock { stamp in stamp = Date() }
            turnText.withLock { turn in turn = text }
            brain.addUser(text)
            turnQueue.async { [weak self] in
                if let self, let brain = self.brain {
                    self.runTurn(brain)
                }
            }
        }
    }

    // The book button: a random age-appropriate prompt is fed straight to the
    // brain (never shown as a heard line), the frog announces a story, then it
    // streams. Ignored unless idle and listening with a brain.
    func tellStory() {
        if ready, isConversationIdle, let brain, tts != nil {
            let age = UserDefaults.standard.integer(forKey: "childAge")
            let prompt = Stories.randomPrompt(forAge: age)
            let intro = Script.storyIntros.randomElement()
                ?? "Here's a story for you."
            askedStamp.withLock { stamp in stamp = Date() }
            turnText.withLock { turn in turn = prompt }
            brain.addUser(prompt)
            turnQueue.async { [weak self] in
                if let self, let brain = self.brain {
                    self.runTurn(brain, intro: intro)
                }
            }
        }
    }

    // Like the thinking filler but a real announcement: always spoken, at full
    // volume, and logged, while the story prefills.
    private func speakStoryIntro(_ line: String) {
        if !barged(), !storyPaused(), !isPaused, let pcm = fillerPCM(line) {
            DispatchQueue.main.async { self.logFrog(line) }
            echo.noteBotSpeech(line)
            speakSentence(pcm)
            DispatchQueue.main.async { self.is_speaking = false }
        }
    }

    private func speakThinkingFiller() {
        let line = Script.thinkingFillers.randomElement() ?? "Ribbit…"
        if ttfsState.withLock({ avg in avg }) > 0.5,
           !barged(), !storyPaused(), !isPaused,
           let pcm = fillerPCM(line) {
            echo.noteBotSpeech(line)
            playback.volume = promptVolume * frogGain
            speakSentence(pcm)
            playback.volume = frogGain
            // The wait between the filler and the answer is thinking, not
            // speaking: drop the flag the filler raised so the avatar idles.
            DispatchQueue.main.async { self.is_speaking = false }
        }
    }

    // The ask -> first-voiced-answer gap is what the child experiences;
    // its EMA drives the filler policy (> 0.5s). The filler itself is
    // excluded so the policy cannot oscillate on its own remedy.
    private func recordFirstSound() {
        let asked = askedStamp.withLock { stamp -> Date? in
            let value = stamp
            stamp = nil
            return value
        }
        if let asked {
            let t = Date().timeIntervalSince(asked)
            let avg = ttfsState.withLock { state -> Double in
                state = state == 0 ? t : 0.8 * state + 0.2 * t
                return state
            }
            trace(.info, String(format: "ttfs %.2fs (avg %.2f)", t, avg))
            DispatchQueue.main.async { self.ttfsAvg = avg }
        }
    }

    private func fillerPCM(_ line: String) -> [Float]? {
        let voice = currentVoice
        let speed = currentSpeed
        var pcm = speechCache.cached(line, voice: voice, speed: speed)
        if pcm == nil {
            pcm = synthQueue.sync {
                tts?.synth(line, voice: voice, speed: speed)
            }
            if let pcm {
                speechCache.store(line, voice: voice, speed: speed,
                                  pcm: pcm)
            }
        }
        return pcm
    }

    // The fixed phrases render once and live on disk (~250KB each):
    // synthesis at turn start competes with prefill for CPU on exactly
    // the devices the filler exists to cover. The chain is
    // self-pacing - each phrase enqueues the next only after it
    // finishes - so user speech queued on synthQueue waits behind AT
    // MOST one warm render. A cold first run speaks slowly through
    // live synth; it never waits out the whole warm set.
    // Prioritized order: the download joke first (only while it will be told -
    // no brain yet - so its sentences are queued before the child says yes),
    // then the frog's prompts, then the remaining stock phrases.
    private func warmList() -> [String] {
        var list: [String] = []
        if !brainStore.presentOnDisk() {
            list += sentences(of: Script.story)
        }
        list += [Script.openingLine] + Script.additionalOpeningLines
        list += [Script.commandsIntro, Script.startPrompt]
        list += Script.storyIntros
        list += Script.thinkingFillers
        return list
    }

    private func sentences(of text: String) -> [String] {
        var out: [String] = []
        var rest = text
        while !rest.isEmpty {
            if let cut = SpeechText.sentenceCut(rest) {
                out.append(String(rest[..<cut]))
                rest = String(rest[cut...])
            } else {
                out.append(rest)
                rest = ""
            }
        }
        return out
    }

    // Synthesize every sentence of a fixed line into the cache before it is
    // spoken, so playback is cache-clean and TTS never runs concurrently with
    // the audio render (which underruns and crackles or repeats samples).
    private func prerender(_ text: String) {
        let voice = currentVoice
        let speed = currentSpeed
        for sentence in sentences(of: text) {
            let spoken = SpeechText.spokenForm(
                SpeechText.cleanForDisplay(sentence))
            if !spoken.isEmpty,
               speechCache.cached(spoken, voice: voice, speed: speed) == nil,
               let pcm = synthQueue.sync(execute: {
                   tts?.synth(spoken, voice: voice, speed: speed)
               }) {
                speechCache.store(spoken, voice: voice, speed: speed, pcm: pcm)
            }
        }
    }

    private func startWarming() {
        let begin = warming.withLock { busy -> Bool in
            let was = busy
            busy = true
            return !was
        }
        if begin { warmStep(warmList(), 0, currentVoice, currentSpeed) }
    }

    // One phrase per step, self-pacing. Yields whenever a conversation is in
    // flight so live speech never waits behind warming; resumes when idle.
    private func warmStep(_ list: [String], _ index: Int,
                          _ voice: String, _ speed: Float) {
        synthQueue.async { [weak self] in
            if let self {
                let stale = voice != self.currentVoice
                    || speed != self.currentSpeed
                if stale || index >= list.count {
                    self.warming.withLock { busy in busy = false }
                    if stale { self.startWarming() }
                } else if self.assistantBusy() {
                    DispatchQueue.global(qos: .utility).asyncAfter(
                        deadline: .now() + 1.5) { [weak self] in
                        self?.warmStep(list, index, voice, speed)
                    }
                } else {
                    let spoken = SpeechText.spokenForm(
                        SpeechText.cleanForDisplay(list[index]))
                    if !spoken.isEmpty,
                       self.speechCache.cached(spoken, voice: voice,
                                               speed: speed) == nil,
                       let pcm = self.tts?.synth(spoken, voice: voice,
                                                 speed: speed) {
                        self.speechCache.store(spoken, voice: voice,
                                               speed: speed, pcm: pcm)
                    }
                    self.warmStep(list, index + 1, voice, speed)
                }
            }
        }
    }

    private func runTurn(_ brain: Brain, intro: String? = nil) {
        setAssistant(true)
        setBarge(false)
        trace(.info, "turn start: voice=\(currentVoice) " +
                     "speed=\(currentSpeed) \(Memory.report())")
        DispatchQueue.main.async {
            self.is_thinking = true
            self.status = "🐸 thinking…"
            self.hint = ""
            self.hints?.unfreeze()   // a turn clears a swipe-right hold
            self.hints?.stopCycle()  // no suggestions until idle again
        }
        let queue = SentenceQueue(capacity: 128)
        liveQueue.withLock { slot in slot = queue }
        let pending = OSAllocatedUnfairLock(initialState: "")
        let spoken = DispatchSemaphore(value: 0)
        let spokenMark = OSAllocatedUnfairLock(initialState: -1)
        let echoCut = OSAllocatedUnfairLock(initialState: false)
        if let intro {
            playbackQueue.async { [weak self] in self?.speakStoryIntro(intro) }
        } else {
            playbackQueue.async { [weak self] in self?.speakThinkingFiller() }
        }
        playbackQueue.async { [weak self] in
            self?.speakSentences(.answer, onSpeak: { sentence in
                self?.recordFirstSound()
                DispatchQueue.main.async {
                    self?.is_thinking = false
                    self?.is_speaking = true
                    self?.status = "🐸 speaking…"
                    self?.logFrog(sentence)
                }
            }, onPlayed: { mark in
                spokenMark.withLock { value in value = mark }
            }, pull: { [weak self] in
                var item: (String, Int)? = nil
                if let self, !self.barged() {
                    item = queue.next()
                }
                return item
            })
            spoken.signal()
        }
        brainQueue.sync {
            _ = brain.generate { piece in
                if !self.barged(), !echoCut.withLock({ cut in cut }) {
                    let lines = pending.withLock { buffer -> [String] in
                        var out: [String] = []
                        buffer += piece
                        while let cut = SpeechText.sentenceCut(buffer) {
                            out.append(String(buffer[..<cut]))
                            buffer = String(buffer[cut...])
                        }
                        return out
                    }
                    for line in lines
                    where !echoCut.withLock({ cut in cut }) {
                        if brain.isSystemEcho(line) {
                            echoCut.withLock { cut in cut = true }
                            trace(.warn, "system echo cut: '\(line)'")
                            self.note(.event,
                                      "system echo cut: '\(line)'")
                        } else {
                            queue.feed(line, brain.contextTokens)
                        }
                    }
                }
                return !self.barged() && !echoCut.withLock { cut in cut }
            }
        }
        pending.withLock { buffer in
            if !buffer.isEmpty, !echoCut.withLock({ cut in cut }),
               !brain.isSystemEcho(buffer) {
                queue.feed(buffer, brain.contextTokens)
            }
            buffer = ""
        }
        queue.close()
        spoken.wait()
        liveQueue.withLock { slot in slot = nil }
        if barged() || echoCut.withLock({ cut in cut }) {
            // A barge discards the unspoken run-ahead; an echo cut also
            // drops the recitation so it cannot pollute the next turn.
            let mark = spokenMark.withLock { value in value }
            brain.rewind(to: mark < 0 ? brain.turnContentStart : mark)
        }
        setAssistant(false)
        askedStamp.withLock { stamp in stamp = nil }
        turnText.withLock { turn in turn = nil }
        let m = brain.lastMetrics
        if let m {
            trace(.info, String(format:
                "turn: pp %.1f t/s, tg %.1f t/s (%d prefill, %d decode)",
                m.ppTokensPerSec, m.tgTokensPerSec,
                m.prefillTokens, m.decodeTokens))
            DispatchQueue.main.async {
                self.ttftAvg = self.ttftAvg == 0 ? m.prefillSeconds
                    : 0.8 * self.ttftAvg + 0.2 * m.prefillSeconds
            }
        }
        trace(.info, "turn end: \(Memory.report())")
        DispatchQueue.main.async {
            self.is_thinking = false
            self.is_speaking = false
            self.lastMetrics = m
            self.conversationActive = true
            self.lastTurnAt = Date()
            if self.is_running {
                self.status = "Listening…"
                if self.hintsEnabled { self.hints?.startCycle() }
            }
        }
        if is_running,
           brain.contextTokens > 16_384 || Memory.isLow() {
            trace(.info, "session auto-restart: " +
                         "ctx=\(brain.contextTokens) " +
                         "low=\(Memory.isLow())")
            DispatchQueue.main.async { self.restart() }
        }
    }

    func askHint() {
        let prompt = hint
        if !prompt.isEmpty {
            hint = ""
            micMuted = false   // engaging a hint reopens the mic for the reply
            hints?.markAsked(prompt)   // never offer this prompt again this run
            askQuestion(prompt)
        }
    }

    // Synthesis is serialized on synthQueue: tts_t is thread-unsafe, and
    // a hint tapped while another sentence synthesizes (restart's opening,
    // a turn) crashed inside the synth scratch memory when this ran on the
    // caller's thread.
    func askQuestion(_ text: String) {
        if let tts, let format = listener.analyzerFormat {
            hints?.stopCycle()   // no next hint until the turn settles
            setInjecting(true)
            turnQueue.async { [weak self] in
                if let self {
                    let pcm = self.synthQueue.sync {
                        tts.synth(SpeechText.spokenForm(text),
                                  voice: self.questionVoice,
                                  speed: self.questionSpeed)
                    }
                    if let pcm, !pcm.isEmpty {
                        self.publishCaption(text, .question,
                                            seconds: self.captionSeconds(pcm))
                        self.injectForRecognition(pcm, to: format)
                        self.speakSentence(pcm)
                    }
                    self.setInjecting(false)
                }
            }
        }
    }

    private func injectForRecognition(_ pcm: [Float], to f: AVAudioFormat) {
        if let buffer = playback.buffer(pcm, to: f) {
            listener.inject(buffer)
        }
    }

    private func captionSeconds(_ pcm: [Float]) -> Double {
        Double(pcm.count) / playback.ttsFormat.sampleRate
    }

    private func publishCaption(_ text: String, _ kind: Caption.Kind,
                                seconds: Double) {
        DispatchQueue.main.async {
            self.captionSeq += 1
            self.caption = Caption(text: text, kind: kind,
                                   seconds: seconds, id: self.captionSeq)
        }
    }

    private func speakSentence(_ pcm: [Float]) {
        if !barged(), is_running {
            let out = audioFP16 ? Self.fp16RoundTrip(pcm) : pcm
            playback.speak(out,
                           autoplay: !isPaused && !storyPaused()
                                     && !yielding(),
                           onStart: {
                DispatchQueue.main.async { self.is_speaking = true }
            })
        }
    }

    // Float16 conversions need arm64 hardware; on x86_64 the round-trip is a
    // no-op (this is only an audio A/B audition toggle anyway).
    private static func fp16RoundTrip(_ pcm: [Float]) -> [Float] {
        #if arch(arm64)
        return pcm.map { sample in Float(Float16(sample)) }
        #else
        return pcm
        #endif
    }

}
