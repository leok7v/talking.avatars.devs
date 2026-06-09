import SwiftUI
import AppKit

// Opens the debug overlay on a 3-second Option hold.

@MainActor
final class DebugGate {

    private let isOpen: () -> Bool
    private let open: () -> Void
    private var flagsMonitor: Any?
    private var optionTimer: Timer?

    init(isOpen: @escaping () -> Bool, open: @escaping () -> Void) {
        self.isOpen = isOpen
        self.open = open
    }

    func arm() {
        flagsMonitor = NSEvent.addLocalMonitorForEvents(
            matching: .flagsChanged) { [weak self] event in
            MainActor.assumeIsolated { self?.handleFlags(event) }
            return event
        }
    }

    private func handleFlags(_ event: NSEvent) {
        if event.modifierFlags.contains(.option) {
            if optionTimer == nil { startOptionHold() }
        } else {
            optionTimer?.invalidate()
            optionTimer = nil
        }
    }

    private func startOptionHold() {
        optionTimer = Timer.scheduledTimer(
            withTimeInterval: 3, repeats: false) { [weak self] _ in
            MainActor.assumeIsolated { self?.open() }
        }
    }

}
