import Foundation

// iOS VPIO cancels the frog's own output from the mic, so no echo guard
// is needed — and running one false-rejects child phrases that share
// words with a recent line. Same surface as the macOS guard.

final class EchoGuard {

    func noteBotSpeech(_ s: String) { }

    func selfEcho(_ text: String) -> Bool { false }

    func filtered(_ text: String) -> String? { text }

}
