import Foundation

enum SpeechText {

    static func isPunctuationOnly(_ s: String) -> Bool {
        !s.isEmpty && s.allSatisfy { ch in !ch.isLetter && !ch.isNumber }
    }

    static func normalizedWords(_ s: String) -> [String] {
        s.lowercased()
            .split { ch in !ch.isLetter && !ch.isNumber }
            .map(String.init)
    }

    static func cleanForDisplay(_ s: String) -> String {
        stripTrailingListLead(stripListMarker(stripMarkup(s)))
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    static func spokenForm(_ s: String) -> String {
        normalizeNumbers(expandAbbreviations(s))
    }

    private static func stripListMarker(_ s: String) -> String {
        s.split(separator: "\n", omittingEmptySubsequences: false)
            .map { line in Self.stripLineMarker(String(line)) }
            .joined(separator: "\n")
    }

    private static func stripLineMarker(_ s: String) -> String {
        var r = s[s.startIndex...].drop { c in c == " " || c == "\t" }
        let digits = r.prefix { c in c.isNumber }
        if !digits.isEmpty {
            let after = r.dropFirst(digits.count)
            if after.first == "." || after.first == ")" {
                let t = after.dropFirst()
                if t.first == nil || t.first == " " || t.first == "\t" {
                    r = t.drop { c in c == " " || c == "\t" }
                }
            }
        } else if r.first == "-" || r.first == "*" || r.first == "•" {
            let after = r.dropFirst()
            if after.first == " " || after.first == "\t" {
                r = after.drop { c in c == " " || c == "\t" }
            }
        }
        return String(r)
    }

    private static func stripMarkup(_ s: String) -> String {
        let chars = Array(s)
        var out = ""
        var i = 0
        while i < chars.count {
            let c = chars[i]
            let tag = c == "<" && i + 1 < chars.count
                && (chars[i + 1] == "/" || chars[i + 1].isLetter)
            if tag {
                var j = i + 1
                while j < chars.count && chars[j] != ">" { j += 1 }
                i = j < chars.count ? j + 1 : chars.count
            } else if c == "*" || c == "_" || c == "~" || c == "`" {
                i += 1
            } else if Self.isEmoji(c) {
                i += 1   // model emits emoji despite the prompt; drop them
            } else {
                out.append(c)
                i += 1
            }
        }
        return out
    }

    private static func isEmoji(_ c: Character) -> Bool {
        c.unicodeScalars.contains { s in
            s.properties.isEmojiPresentation ||
            s.value == 0xFE0F || s.value == 0x200D
        }
    }

    private static func stripTrailingListLead(_ s: String) -> String {
        var chars = Array(s)
        while chars.last == " " || chars.last == "\t" { chars.removeLast() }
        var result = s
        if chars.last == "." || chars.last == ")" {
            var j = chars.count - 2
            while j >= 0 && chars[j].isNumber { j -= 1 }
            if j < chars.count - 2 {   // need at least one digit
                while j >= 0 && (chars[j] == " " || chars[j] == "\t") {
                    j -= 1
                }
                if j >= 0 && chars[j] == ":" {
                    result = String(chars[0...j])
                }
            }
        }
        return result
    }

    // tts.c's splitter chops on every bare "."; "e.g." would voice as
    // two sentences.

    private static func expandAbbreviations(_ s: String) -> String {
        s.replacingOccurrences(of: "e.g.", with: "for example")
            .replacingOccurrences(of: "E.g.", with: "For example")
            .replacingOccurrences(of: "i.e.", with: "that is")
            .replacingOccurrences(of: "I.e.", with: "That is")
    }

    private static let numberScales = ["", " thousand", " million",
                                       " billion", " trillion"]

    // Numbers reach the TTS dot-free: its splitter breaks on ".", and its
    // digit expander caps at 9,999,999 so big numbers need magnitude words.

    private static func normalizeNumbers(_ s: String) -> String {
        let chars = Array(s)
        var out = ""
        var i = 0
        while i < chars.count {
            if chars[i].isNumber {
                var groups: [String] = []
                var sep: Character? = nil
                var run = ""
                var j = i
                while j < chars.count && chars[j].isNumber {
                    run.append(chars[j])
                    j += 1
                }
                groups.append(run)
                while j + 1 < chars.count,
                      chars[j] == "," || chars[j] == ".",
                      sep == nil || sep == chars[j],
                      chars[j + 1].isNumber {
                    sep = chars[j]
                    j += 1
                    run = ""
                    while j < chars.count && chars[j].isNumber {
                        run.append(chars[j])
                        j += 1
                    }
                    groups.append(run)
                }
                var fraction = ""
                if sep != ".", j + 1 < chars.count, chars[j] == ".",
                   chars[j + 1].isNumber {
                    j += 1
                    while j < chars.count && chars[j].isNumber {
                        fraction.append(chars[j])
                        j += 1
                    }
                }
                out += Self.spokenNumber(groups, sep)
                if !fraction.isEmpty {
                    out += " point " + fraction.map(String.init)
                        .joined(separator: " ")
                }
                i = j
            } else {
                out.append(chars[i])
                i += 1
            }
        }
        return out
    }

    private static func spokenNumber(_ groups: [String],
                                     _ sep: Character?) -> String {
        let tail3 = groups.dropFirst().allSatisfy { g in g.count == 3 }
        let grouped = groups.count > 1 && tail3 && groups[0].count <= 3 &&
            (sep == "," || groups.count > 2) &&
            groups.count <= Self.numberScales.count
        var result = ""
        if groups.count == 1 {
            result = groups[0]
        } else if grouped {
            var parts: [String] = []
            for (k, g) in groups.enumerated() {
                let scale = Self.numberScales[groups.count - 1 - k]
                let v = Int(g) ?? 0
                if v > 0 { parts.append("\(v)\(scale)") }
            }
            result = parts.isEmpty ? "0" : parts.joined(separator: " ")
        } else if sep == ".", groups.count == 2 {
            let digits = groups[1].map(String.init)
                .joined(separator: " ")
            result = "\(groups[0]) point \(digits)"
        } else {
            result = groups.joined(separator: " ")
        }
        return result
    }

    static func sentenceCut(_ s: String) -> String.Index? {
        let terminators: Set<Character> = [".", "!", "?"]
        var cut: String.Index? = nil
        var i = s.startIndex
        while cut == nil && i < s.endIndex {
            let next = s.index(after: i)
            if terminators.contains(s[i]) && !Self.midToken(s, i, next) {
                var end = next
                while end < s.endIndex,
                      s[end] == "\"" || s[end] == "”" || s[end] == "'" {
                    end = s.index(after: end)
                }
                cut = end
            } else {
                i = next
            }
        }
        return cut
    }

    // A "." inside a number or after a single-letter word ("e.g.",
    // "U.S.A.") is part of the token. Deferring a trailing "149." whose
    // digits are still streaming is safe: the turn's leftover buffer is
    // always flushed wholesale.

    private static func midToken(_ s: String, _ i: String.Index,
                                 _ next: String.Index) -> Bool {
        let nextIsDigit = next < s.endIndex && s[next].isNumber
        var result = nextIsDigit
        if !result && s[i] == "." && i > s.startIndex {
            let prev = s.index(before: i)
            if s[prev].isNumber && next == s.endIndex {
                result = true
            } else if s[prev].isLetter {
                result = prev == s.startIndex ||
                    !s[s.index(before: prev)].isLetter
            }
        }
        return result
    }

}
