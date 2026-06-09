import Foundation
import os

// macOS plays the frog on a separate engine that Voice Processing cannot
// reference, so the mic hears the frog; this word-overlap guard is the
// only echo defense there. A recognition final can CONCATENATE the frog's
// uncancelled tail with the child's words, so a leading run (>= 3) of
// recently-spoken words is stripped and the remainder routed instead of
// rejecting the whole utterance.

final class EchoGuard {

    private let state = OSAllocatedUnfairLock(
        initialState: (text: "", at: Date.distantPast))
    private static let window: TimeInterval = 12

    func noteBotSpeech(_ s: String) {
        let ws = SpeechText.normalizedWords(s)
        state.withLock { st in
            if Date().timeIntervalSince(st.at) > Self.window {
                st.text = ""
            }
            st.at = Date()
            var parts = st.text.isEmpty ? [] : st.text.split(separator: " ")
                .map(String.init)
            parts.append(contentsOf: ws)
            if parts.count > 80 { parts = Array(parts.suffix(80)) }
            st.text = parts.joined(separator: " ")
        }
    }

    // Short controls bypass the length-gated filter, so the frog SAYING
    // "stop" would pause itself; a control match made entirely of the
    // frog's own recent words is its echo.

    func selfEcho(_ text: String) -> Bool {
        var result = false
        let words = SpeechText.normalizedWords(text)
        result = !words.isEmpty && state.withLock { st in
            let recent = Set(st.text.split(separator: " ")
                .map(String.init))
            return Date().timeIntervalSince(st.at) < Self.window &&
                words.allSatisfy { w in recent.contains(w) }
        }
        return result
    }

    func filtered(_ text: String) -> String? {
        var result: String? = text
        let words = SpeechText.normalizedWords(text)
        if words.count >= 4 {
            let heard = words.joined(separator: " ")
            result = state.withLock { st -> String? in
                var out: String? = text
                if Date().timeIntervalSince(st.at) < Self.window {
                    let recent = Set(st.text.split(separator: " ")
                        .map(String.init))
                    var run = 0
                    while run < words.count && recent.contains(words[run]) {
                        run += 1
                    }
                    let rest = run >= 3 ? Array(words[run...]) : words
                    let hit = rest.filter { word in
                        recent.contains(word)
                    }.count
                    if st.text.contains(heard) || rest.isEmpty ||
                       Double(hit) / Double(rest.count) >= 0.5 {
                        out = nil
                    } else if run >= 3 {
                        out = rest.joined(separator: " ")
                    }
                }
                return out
            }
        }
        return result
    }

}
