import Foundation

// What the conversation is doing when the child speaks. Drives which control
// phrases are valid (resume only matters while paused).
enum ConvState { case idle, speaking, paused }

// The act the conductor performs for a heard utterance.
enum RouterAction {
    case buffer            // unfinished thought; accumulate and wait
    case ignore            // backchannel / noise; keep the frog going
    case pause             // stop talking at the next sentence boundary
    case resume            // continue the paused story
    case stop              // end the session
    case slower            // speak slower (replays the current sentence)
    case faster            // speak faster
    case louder            // raise the frog's own playback gain
    case softer            // lower it
    case answer(String)    // a real turn; the (cleaned) text to answer
}

// Tier-0 (phrase table) and Tier-1 (heuristic) decide cheaply; anything left
// is handed to the optional Tier-2 analyzer, or treated as answer when the
// analyzer is ablated. The rnd experiments showed the model is answer-biased
// and cannot be trusted with backchannel or control phrases, so those live
// here, not in the model.
enum RouterDecision {
    case act(RouterAction)
    case analyze(String)
}

struct IntentRouter {

    // Open tables, tuned against rnd/cli/intent-cli; extend freely. Matched
    // against the WHOLE short utterance so "wait" pauses but "wait until the
    // dragon comes" does not.
    static let pausePhrases: Set<String> = [
        "stop", "stop stop", "stop stop stop", "shut up", "shush",
        "quiet", "be quiet", "wait", "hold on", "hang on", "pause",
        "wait a second", "wait a minute",
    ]
    static let pauseWords: Set<String> = [
        "stop", "wait", "pause", "quiet", "shush", "hush", "halt",
    ]
    static let resumePhrases: Set<String> = [
        "keep going", "continue", "go on", "keep talking",
        "keep telling it", "carry on", "more please", "okay keep going",
        "keep telling the story", "keep telling",
        "uh huh", "ah ha",
    ]
    static let resumeWords: Set<String> = [
        "continue", "resume", "unpause", "keep", "carry",
    ]
    static let affirmWords: Set<String> = [
        "yes", "yeah", "yep", "yup", "ok", "okay", "sure", "please", "mhm",
        "aha", "mhmm",
    ]
    static let stopPhrases: Set<String> = [
        "bye", "goodbye", "bye frog", "im done", "i am done",
        "im finished", "i am finished", "all done", "thats all",
        "that is all",
    ]

    // Voice tuning. Comparatives adjust, imperatives halt: "quiet"/"shush"
    // stay PAUSE words; only the unambiguous -er forms match by keyword.
    // The antonym traps live in the exact-phrase tables ("too fast" slows,
    // "too quiet" raises the volume).
    static let slowerPhrases: Set<String> = [
        "slow down", "slower", "speak slower", "talk slower",
        "say it slower", "not so fast", "too fast", "slow it down",
    ]
    static let fasterPhrases: Set<String> = [
        "speed up", "faster", "talk faster", "speak faster", "go faster",
        "quicker", "too slow",
    ]
    static let louderPhrases: Set<String> = [
        "volume up", "louder", "speak up", "speak louder", "talk louder",
        "too quiet", "i can t hear you", "i cannot hear you",
        "can t hear you",
    ]
    static let softerPhrases: Set<String> = [
        "volume down", "quieter", "softer", "talk softer", "speak softer",
        "not so loud", "too loud",
    ]
    static let slowerWords: Set<String> = ["slower"]
    static let fasterWords: Set<String> = ["faster", "quicker"]
    static let louderWords: Set<String> = ["louder"]
    static let softerWords: Set<String> = ["softer", "quieter"]

    // A question or command word marks an utterance as real content (not a
    // backchannel) even when it is short.
    static let contentWords: Set<String> = [
        "who", "what", "why", "how", "when", "where", "which", "whose",
        "can", "could", "do", "does", "did", "is", "are", "am", "will",
        "would", "should", "may", "might",
        "tell", "explain", "make", "show", "give", "change", "sing",
        "read", "draw", "describe", "say",
        // "Timmy, not Jimmy" — a short spoken correction must reach the
        // router instead of dying as backchannel.
        "not",
    ]

    // Pure function words an utterance dangles on when the thought is cut off
    // mid-sentence ("why is the", "i want to"). Question words are excluded -
    // a lone "what" is treated as a reaction, not an incomplete buffer.
    static let danglingWords: Set<String> = [
        "the", "a", "an", "and", "but", "or", "to", "of", "for", "with",
        "about", "that", "is", "was", "my", "your", "this", "these",
        "some",
    ]

    func classify(_ state: ConvState, _ text: String) -> RouterDecision {
        let words = Self.collapseRepeats(Self.words(text))
        var decision = RouterDecision.analyze(text)
        if words.isEmpty {
            decision = .act(.ignore)
        } else if state == .paused && Self.isResume(words) {
            decision = .act(.resume)
        } else if let tune = Self.tuning(words) {
            // before the pause keywords so "too quiet" raises the volume
            // instead of pausing on its "quiet"
            decision = .act(tune)
        } else if state != .paused && Self.isPause(words) {
            decision = .act(.pause)
        } else if Self.matches(words, Self.stopPhrases) {
            decision = .act(.stop)
        } else if Self.isIncomplete(words) {
            decision = .act(.buffer)
        } else if Self.isBackchannel(words) {
            decision = .act(.ignore)
        }
        return decision
    }

    // Short control utterances also match by keyword so "stop it" pauses and
    // "continue please" resumes, not only the exact phrases. Longer ones need
    // an exact phrase, so a real question that merely contains "stop" is not
    // swallowed.
    private static func isPause(_ words: [String]) -> Bool {
        var result = false
        if pausePhrases.contains(words.joined(separator: " ")) {
            result = true
        } else if words.count <= 3 {
            result = words.contains { word in pauseWords.contains(word) }
        }
        return result
    }

    private static func tuning(_ words: [String]) -> RouterAction? {
        let joined = words.joined(separator: " ")
        var result: RouterAction? = nil
        if slowerPhrases.contains(joined) {
            result = .slower
        } else if fasterPhrases.contains(joined) {
            result = .faster
        } else if louderPhrases.contains(joined) {
            result = .louder
        } else if softerPhrases.contains(joined) {
            result = .softer
        } else if words.count <= 3 {
            if words.contains(where: { w in slowerWords.contains(w) }) {
                result = .slower
            } else if words.contains(where: { w in fasterWords.contains(w) }) {
                result = .faster
            } else if words.contains(where: { w in louderWords.contains(w) }) {
                result = .louder
            } else if words.contains(where: { w in softerWords.contains(w) }) {
                result = .softer
            }
        }
        return result
    }

    private static func isResume(_ words: [String]) -> Bool {
        var result = false
        let joined = words.joined(separator: " ")
        if resumePhrases.contains(joined) {
            result = true
        } else if words.count <= 4
                    && words.contains(where: { w in resumeWords.contains(w) }) {
            result = true
        } else if words.count <= 2
                    && words.contains("go") && words.contains("on") {
            result = true
        } else if words.allSatisfy({ word in affirmWords.contains(word) }) {
            result = true
        }
        return result
    }

    private static func words(_ s: String) -> [String] {
        s.lowercased()
            .split { ch in !ch.isLetter && !ch.isNumber }
            .map(String.init)
    }

    // "stop stop stop stop stop" must read as "stop": kids repeat the
    // command harder when the frog keeps talking. Adjacent duplicates
    // collapse before any phrase/keyword matching; the analyze payload
    // keeps the child's original words.
    private static func collapseRepeats(_ words: [String]) -> [String] {
        var out: [String] = []
        for word in words where word != out.last {
            out.append(word)
        }
        return out
    }

    private static func matches(_ words: [String], _ phrases: Set<String>) -> Bool {
        phrases.contains(words.joined(separator: " "))
    }

    private static func isIncomplete(_ words: [String]) -> Bool {
        var result = false
        if let last = words.last { result = danglingWords.contains(last) }
        return result
    }

    private static func isBackchannel(_ words: [String]) -> Bool {
        var result = false
        if words.count <= 3 {
            let hasContent = words.contains { word in
                contentWords.contains(word)
            }
            result = !hasContent
        }
        return result
    }

}
