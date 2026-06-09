import Foundation

// Capacity must stay above any single turn's sentence count (max_tokens
// caps one): a blocked feed holds the shared LLM backend in-flight behind
// playback and starves mid-speech gate-1 decisions.

final class SentenceQueue: @unchecked Sendable {

    private let gate = NSCondition()
    private var items: [(String, Int)] = []
    private var closed = false
    private let capacity: Int

    init(capacity: Int) { self.capacity = capacity }

    @discardableResult
    func feed(_ text: String, _ mark: Int) -> Bool {
        gate.lock()
        while items.count >= capacity && !closed {
            gate.wait()
        }
        let accepted = !closed
        if accepted {
            items.append((text, mark))
        }
        gate.broadcast()
        gate.unlock()
        return accepted
    }

    func close() {
        gate.lock()
        closed = true
        gate.broadcast()
        gate.unlock()
    }

    func next() -> (String, Int)? {
        gate.lock()
        while items.isEmpty && !closed {
            gate.wait()
        }
        let item = items.isEmpty ? nil : items.removeFirst()
        gate.broadcast()
        gate.unlock()
        return item
    }

}
