import Foundation

// Gate 1 of the VAD.md attention router: while the frog speaks, decide
// whether a heard utterance needs the model's attention at all. One word
// out of a closed set — Yes or No — so the model cannot answer instead of
// routing (the failure that sank the old Analyzer). The safe default is
// No: a wrong No costs the child a repeat, a wrong Yes interrupts the
// story. Prompt and few-shot are the v2 set validated by rnd/cli/gate-cli
// (round 1 in VAD.md): 3B 16/20, 1B 15/20, ~0.2-0.3s per call, 100% parse.
//
// Runs on a small KV context over the SAME loaded brain weights; calls
// must be serialized with generation (the app routes them through
// turnQueue). The primed KV is cached to disk so launches skip the
// few-shot prefill.
final class Gates {

    private let brain: LLM
    private let ctx: OpaquePointer
    private let mark: UInt32

    private static let system =
        "A cheerful frog is telling a child a story out loud. You hear " +
        "what the child says while the frog speaks. Decide if the frog " +
        "must react to it.\n" +
        "No   for tiny reactions, talking along, or idle words (yay, wow, " +
        "haha, aha, yes, mhm). When unsure say No so the story keeps " +
        "going.\n" +
        "Yes  only when the child clearly asks something or tells the " +
        "frog something it should use in the story.\n" +
        "Reply with exactly one word: Yes or No."

    private static let shots: [(input: String, reply: String)] = [
        ("wow",                      "No"),
        ("why is the sky blue",      "Yes"),
        ("haha yes",                 "No"),
        ("i like dinosaurs",         "Yes"),
        ("uh the the",               "No"),
        ("what does the dragon eat", "Yes"),
        ("yes",                      "No"),
        ("okay",                     "No"),
        ("can frogs jump high",      "Yes"),
        ("that is too scary",        "Yes"),
        ("his name is timmy not jimmy", "Yes"),
    ]

    private static let opts = llm_options(
        temperature: 0, top_k: 1, max_tokens: 8,
        repeat_penalty: 1.0, repeat_window: 0, seed: 1, profile: false)

    init?(brain: LLM) {
        self.brain = brain
        if let c = llm_ctx_create(brain.handle, 1024) {
            ctx = c
            mark = Self.primeOrLoad(brain.handle, c)
        } else {
            return nil
        }
    }

    deinit { llm_ctx_destroy(brain.handle, ctx) }

    // True when the utterance deserves the model's attention; the caller
    // must invoke this on turnQueue so it never overlaps generation.
    func needsAttention(_ text: String) -> Bool {
        llm_ctx_rewind(ctx, mark)
        let delta = "<|im_start|>user\n\(text)<|im_end|>\n" +
                    "<|im_start|>assistant\n"
        let raw = Self.run(brain.handle, ctx, delta)
            .trimmingCharacters(in: .whitespacesAndNewlines)
        return raw.lowercased().hasPrefix("yes")
    }

    private static func primeOrLoad(_ l: OpaquePointer,
                                    _ c: OpaquePointer) -> UInt32 {
        let path = statePath()
        let tg = tag()
        var result: UInt32 = 0
        if llm_ctx_state_load(l, c, path, tg) == 0 {
            result = llm_ctx_position(c)
            trace(.info, "gate1 ctx loaded (pos=\(result))")
        } else {
            result = prime(l, c)
            let rc = llm_ctx_state_save(l, c, path, tg)
            trace(.info, "gate1 ctx primed + saved rc=\(rc) (pos=\(result))")
        }
        return result
    }

    private static func statePath() -> String {
        ModelStore.modelsDir.appendingPathComponent(
            "\(ModelStore.fileName).gate1ctx").path
    }

    private static func tag() -> String {
        var t = "v1\n" + system
        for shot in shots { t += "\n\(shot.input)|\(shot.reply)" }
        return t
    }

    private static func prime(_ l: OpaquePointer,
                              _ c: OpaquePointer) -> UInt32 {
        feed(l, c, "<|im_start|>system\n\(system)<|im_end|>\n", bos: true)
        for shot in shots {
            feed(l, c, "<|im_start|>user\n\(shot.input)<|im_end|>\n" +
                       "<|im_start|>assistant\n\(shot.reply)<|im_end|>\n",
                 bos: false)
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
                                UnsafeRawBufferPointer(start: text,
                                                       count: len))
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

}
