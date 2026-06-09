import SwiftUI
import CoreMotion

// Opens the debug overlay on a sustained ~1.2s shake.

@MainActor
final class DebugGate {

    private let isOpen: () -> Bool
    private let open: () -> Void
    private let motion = CMMotionManager()
    private var shakeStart: Date?         // when the current shake burst began
    private var lastShakeActivity: Date?  // last above-threshold jolt

    init(isOpen: @escaping () -> Bool, open: @escaping () -> Void) {
        self.isOpen = isOpen
        self.open = open
    }

    func arm() {
        if motion.isAccelerometerAvailable {
            motion.accelerometerUpdateInterval = 0.05
            motion.startAccelerometerUpdates(to: .main) { [weak self] d, _ in
                MainActor.assumeIsolated {
                    if let a = d?.acceleration { self?.handleJolt(a) }
                }
            }
            trace(.info, "shake-to-debug armed (shake ~1.2s to open)")
        } else {
            trace(.warn, "shake-to-debug: accelerometer unavailable")
        }
    }

    private func handleJolt(_ a: CMAcceleration) {
        let jolt = abs((a.x * a.x + a.y * a.y
                        + a.z * a.z).squareRoot() - 1.0)
        let now = Date()
        if jolt > 0.45 {
            if shakeStart == nil { shakeStart = now }
            lastShakeActivity = now
        } else if let last = lastShakeActivity,
                  now.timeIntervalSince(last) > 0.4 {
            shakeStart = nil
            lastShakeActivity = nil
        }
        if let start = shakeStart,
           now.timeIntervalSince(start) >= 1.2, !isOpen() {
            shakeStart = nil
            lastShakeActivity = nil
            trace(.info, "shake-to-debug: opening overlay")
            open()
        }
    }

}
