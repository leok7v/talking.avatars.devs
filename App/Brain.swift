import Foundation

struct TurnMetrics {

    let prefillTokens: Int
    let prefillSeconds: Double
    let decodeTokens: Int
    let decodeSeconds: Double

    var ppTokensPerSec: Double {
        prefillSeconds > 0 ? Double(prefillTokens) / prefillSeconds : 0
    }

    var tgTokensPerSec: Double {
        decodeSeconds  > 0 ? Double(decodeTokens)  / decodeSeconds  : 0
    }

}

protocol Brain: AnyObject {

    func reset()
    func reprime(forAge age: Int)
    func addUser(_ text: String)
    @discardableResult
    func generate(onPiece: @escaping (String) -> Bool) -> Bool
    // Discard KV beyond `position` (the spoken-so-far mark) on a barge-in.
    func rewind(to position: Int)
    // True when `text` is the model reciting its own system prompt.
    func isSystemEcho(_ text: String) -> Bool

    var lastMetrics: TurnMetrics? { get }
    var contextTokens: Int { get }
    // KV position right after this turn's prompt, before any answer token.
    var turnContentStart: Int { get }

}
