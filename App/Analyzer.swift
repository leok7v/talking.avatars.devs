import Foundation

// Tier-2 of the intent router: a small second KV context over the SAME loaded
// brain weights (llm_ctx_*), primed once with a fixed tagged few-shot. It only
// ever decides answer | ignore | stop on utterances the cheap tiers passed
// through, and defaults to ignore on any doubt so the frog keeps going.
//
// Ablatable: Talk holds this as an Optional behind a switch. Drop it and the
// router falls back to "else answer"; nothing else changes. The rnd
// experiments measured its marginal value as small today, but it earns its
// place once the brain is upgraded to something smarter.
final class Analyzer {

    private let brain: LLM
    private let ctx: OpaquePointer
    private let mark: UInt32

    private static let system =
        "You route a child's speech while a cheerful frog tells stories and " +
        "answers questions out loud. You only see speech that is already a " +
        "complete thought and is not a plain stop or keep-going command " +
        "(those are handled before you). Given the STATE (idle or speaking) " +
        "and the child's words (INPUT), choose ONE ACTION and a cleaned " +
        "TEXT.\n\n" +
        "ACTIONS:\n" +
        "answer  the child asked something, gave feedback, or wants the " +
        "story to change. TEXT repeats the child's own words for it. " +
        "NEVER answer the question in TEXT yourself.\n" +
        "ignore  a tiny reaction (yay, cool, haha, um) or anything you are " +
        "unsure about. When in doubt choose ignore so the frog keeps going.\n" +
        "stop    the child clearly wants to end.\n\n" +
        "Apply spoken corrections (no, scratch that, i mean) so TEXT holds " +
        "only what the child finally meant. TEXT is empty for ignore and " +
        "stop. Reply with exactly two lines and nothing else:\n" +
        "ACTION: <action>\nTEXT: <the child's words or empty>"

    private static let shots: [(state: String, input: String,
                                action: String, text: String)] = [
        ("speaking", "yay", "ignore", ""),
        ("speaking", "how do birds fly", "answer", "how do birds fly"),
        ("idle", "what is the distance between earth and the moon",
         "answer", "what is the distance between earth and the moon"),
        ("speaking", "make it scarier", "answer", "make it scarier"),
        ("idle", "tell me about cats no scratch that dogs", "answer",
         "tell me about dogs"),
        ("speaking", "uh the the", "ignore", ""),
        ("idle", "i am all done", "stop", ""),
    ]

    private static let opts = llm_options(
        temperature: 0, top_k: 1, max_tokens: 32,
        repeat_penalty: 1.0, repeat_window: 0, seed: 1, profile: false)

    init?(brain: LLM) {
        self.brain = brain
        if let c = llm_ctx_create(brain.handle, 2048) {
            ctx = c
            mark = Self.primeOrLoad(brain.handle, c)
        } else {
            return nil
        }
    }

    // Load the primed KV from disk when the tag (this exact prompt + few-shot)
    // matches; otherwise prefill it once and save. Avoids the ~50s few-shot
    // re-prefill on every launch.
    private static func primeOrLoad(_ l: OpaquePointer,
                                    _ c: OpaquePointer) -> UInt32 {
        let path = statePath()
        let tg = tag()
        var result: UInt32 = 0
        if llm_ctx_state_load(l, c, path, tg) == 0 {
            result = llm_ctx_position(c)
        } else {
            result = prime(l, c)
            let rc = llm_ctx_state_save(l, c, path, tg)
            trace(.info, "analyzer ctx primed + saved rc=\(rc) (pos=\(result))")
        }
        return result
    }

    private static func statePath() -> String {
        ModelStore.modelsDir.appendingPathComponent(
            "\(ModelStore.fileName).analyzerctx").path
    }

    // The cache key: any change to the system prompt or the few-shot set
    // bumps it, forcing a regenerate. v1 also guards against format changes.
    private static func tag() -> String {
        var t = "v1\n" + system
        for shot in shots {
            t += "\n\(shot.state)|\(shot.input)|\(shot.action)|\(shot.text)"
        }
        return t
    }

    deinit { llm_ctx_destroy(brain.handle, ctx) }

    func analyze(_ state: ConvState, _ text: String) -> RouterAction {
        llm_ctx_rewind(ctx, mark)
        let delta = "<|im_start|>user\nSTATE: \(Self.name(state))\n" +
                    "INPUT: \(text)<|im_end|>\n<|im_start|>assistant\n"
        let raw = Self.run(brain.handle, ctx, delta)
        return Self.parse(raw, fallback: text)
    }

    private static func name(_ state: ConvState) -> String {
        var result = "idle"
        switch state {
            case .idle:     result = "idle"
            case .speaking: result = "speaking"
            case .paused:   result = "paused"
        }
        return result
    }

    private static func prime(_ l: OpaquePointer, _ c: OpaquePointer) -> UInt32 {
        feed(l, c, "<|im_start|>system\n\(system)<|im_end|>\n", bos: true)
        for shot in shots {
            feed(l, c, "<|im_start|>user\nSTATE: \(shot.state)\n" +
                       "INPUT: \(shot.input)<|im_end|>\n" +
                       "<|im_start|>assistant\n", bos: false)
            feed(l, c, "ACTION: \(shot.action)\nTEXT: \(shot.text)" +
                       "<|im_end|>\n", bos: false)
        }
        return llm_ctx_position(c)
    }

    private static func feed(_ l: OpaquePointer, _ c: OpaquePointer,
                             _ text: String, bos: Bool) {
        var ptr: UnsafeMutablePointer<UInt32>? = nil
        var n = 0
        llm_tokenize(l, text, bos, &ptr, &n)
        if let ptr, n > 0 {
            _ = llm_ctx_feed(l, c, ptr, n)
            free(ptr)
        }
    }

    private final class Collector { var bytes: [UInt8] = [] }

    private static func run(_ l: OpaquePointer, _ c: OpaquePointer,
                            _ delta: String) -> String {
        var ptr: UnsafeMutablePointer<UInt32>? = nil
        var n = 0
        llm_tokenize(l, delta, false, &ptr, &n)
        var result = ""
        if let ptr, n > 0 {
            let collector = Collector()
            let box = Unmanaged.passUnretained(collector).toOpaque()
            var opts = Self.opts
            var metrics = llm_metrics()
            withUnsafePointer(to: &opts) { optsPtr in
                _ = llm_ctx_generate(l, c, ptr, n, optsPtr,
                    { userData, text, len in
                        if let userData, let text, len > 0 {
                            let col = Unmanaged<Collector>
                                .fromOpaque(userData).takeUnretainedValue()
                            col.bytes.append(contentsOf:
                                UnsafeRawBufferPointer(start: text, count: len))
                        }
                        return 0
                    }, box, &metrics)
            }
            withExtendedLifetime(collector) { }
            result = String(decoding: collector.bytes, as: UTF8.self)
            free(ptr)
        }
        return result
    }

    // Default to ignore: an unparseable or unknown reply means "do not
    // interrupt", matching how people drop barge attempts they did not catch.
    private static func parse(_ raw: String, fallback: String) -> RouterAction {
        var action = "ignore"
        var cleaned = fallback
        for line in raw.split(separator: "\n") {
            let l = line.trimmingCharacters(in: .whitespaces).lowercased()
            if l.hasPrefix("action:") {
                action = String(line).dropFirst(7)
                    .trimmingCharacters(in: .whitespaces).lowercased()
            } else if l.hasPrefix("text:") {
                let t = String(line).dropFirst(5)
                    .trimmingCharacters(in: .whitespaces)
                if !t.isEmpty { cleaned = t }
            }
        }
        var result = RouterAction.ignore
        if action.contains("answer") {
            result = .answer(Self.echoed(cleaned, fallback))
        } else if action.contains("stop") {
            result = .stop
        }
        return result
    }

    // The model sometimes answers the question in TEXT instead of echoing
    // it ("what is the distance..." -> "...about 93 million miles."), and
    // that answer would become the next user turn. A genuine correction
    // only keeps or drops the child's words; any new content word means
    // the model answered - route the raw utterance instead.
    private static func echoed(_ cleaned: String, _ raw: String) -> String {
        let have = Set(words(raw))
        let novel = words(cleaned).contains { w in !have.contains(w) }
        if novel { trace(.info, "analyzer answered, routing raw input") }
        return novel ? raw : cleaned
    }

    private static func words(_ s: String) -> [String] {
        s.lowercased()
            .split { ch in !ch.isLetter && !ch.isNumber }
            .map(String.init)
    }

}
