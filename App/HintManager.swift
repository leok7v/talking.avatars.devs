import Foundation

// The idle-suggestion deck: a shuffled ring of age-banded questions surfaced
// one at a time while the conversation is idle. Owns its own timer and cursor;
// pushes the current prompt out through `onHint` (the only state Talk shows)
// and asks Talk whether it is idle through `isIdle`. Lifted out of Talk so the
// turn/audio machinery never has to reason about hint bookkeeping.
final class HintManager {

    private var index = 0
    private var timer: Timer?
    private var order: [String] = []
    private var builtForAge = -1   // childAge the deck was shuffled for
    private var primed = false     // the random-start prompt has shown
    private var frozen = false

    private let onHint: (String) -> Void
    private let isIdle: () -> Bool

    init(onHint: @escaping (String) -> Void, isIdle: @escaping () -> Bool) {
        self.onHint = onHint
        self.isIdle = isIdle
        ensureOrder()
    }

    func startCycle() {
        timer?.invalidate()
        ensureOrder()
        if order.isEmpty {
            onHint("")   // every hint asked this session; nothing left to show
        } else {
            scheduleNext(after: 1.5)   // first suggestion after a brief beat
        }
    }

    // A hint that was asked never returns this session; remove it from the
    // deck. When the deck empties the cycle stops and the (?) stays disabled
    // (no rebuild until the age changes).
    func markAsked(_ prompt: String) {
        if let i = order.firstIndex(of: prompt) {
            order.remove(at: i)
            if index > i { index -= 1 }
            index = order.isEmpty ? 0 : index % order.count
        }
        if order.isEmpty { stopCycle() }
    }

    func stopCycle() {
        timer?.invalidate()
        timer = nil
        onHint("")
    }

    func freeze() {
        frozen = true
        timer?.invalidate()
        timer = nil
    }

    func unfreeze() { frozen = false }

    func previous() {
        if !order.isEmpty {
            index = index <= 0 ? order.count - 1 : index - 1
            showCurrent(reschedule: !frozen)
        }
    }

    func next() {
        if !order.isEmpty {
            index = (index + 1) % order.count
            showCurrent(reschedule: !frozen)
        }
    }

    // Rebuild only when the age changes, never on an empty deck - emptiness
    // means every prompt was asked this session, which must stay sticky.
    private func ensureOrder() {
        let age = UserDefaults.standard.integer(forKey: "childAge")
        if age != builtForAge {
            let band = Questions.bank.first {
                section in section.age == age
            }?.items
            let pool = band ?? Questions.bank.flatMap { s in s.items }
            order = pool.shuffled()
            index = order.isEmpty ? 0 : Int.random(in: 0 ..< order.count)
            builtForAge = age
            primed = false
        }
    }

    private func scheduleNext(after secs: Double) {
        timer?.invalidate()
        timer = Timer.scheduledTimer(
            withTimeInterval: secs, repeats: false) { [weak self] _ in
            self?.showNext()
        }
    }

    private func showNext() {
        ensureOrder()
        if order.isEmpty {
            stopCycle()
        } else if isIdle() && !frozen {
            if primed { index = (index + 1) % order.count }   // ring, no reshuffle
            primed = true
            showCurrent(reschedule: true)
        } else {
            if !frozen { onHint("") }
            scheduleNext(after: 1.0)
        }
    }

    private func showCurrent(reschedule: Bool) {
        let prompt = order.indices.contains(index) ? order[index] : ""
        onHint(prompt)
        if reschedule { scheduleNext(after: Self.duration(prompt)) }
    }

    private static func duration(_ s: String) -> Double {
        max(4.0, 1.5 + Double(s.count) / 7.5)
    }

}
