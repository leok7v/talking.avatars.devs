import SwiftUI
import UIKit

// Very subtle tap confirmation, called from a control's action closure.

func haptic() {
    UIImpactFeedbackGenerator(style: .soft).impactOccurred(intensity: 0.6)
}

var platformFrogImage: Image? {
    var image: Image? = nil
    if let ui = UIImage(named: "Frog") { image = Image(uiImage: ui) }
    return image
}

func platformQuit() {
    exit(0)
}

func platformCopyText(_ text: String) {
    UIPasteboard.general.string = text
}

// Opens this app's own settings page, where the mic / speech toggles live.
func platformOpenSettings() {
    if let url = URL(string: UIApplication.openSettingsURLString) {
        UIApplication.shared.open(url)
    }
}

func platformAvailableMemory() -> Int64 {
    Memory.vmInfo().remaining
}

let platformTermsFont = Font.body

// The 3B does FIT on a 4GB phone since the TTS peak-RSS work (no jetsam
// observed) — it is decode speed, not memory, that rules it out: turns
// feel too slow to be conversational.

let platformWantsSmallBrain = Memory.ramTotal <= 4 * Memory.GB

extension View {

    func debugPanelFrame() -> some View {
        self
    }

    func lockTipTap(_ action: @escaping () -> Void) -> some View {
        self.onTapGesture(perform: action)
    }

    func hintStepper(previous: @escaping () -> Void,
                     next: @escaping () -> Void) -> some View {
        self
    }

}

struct LifecycleChrome: ViewModifier {

    @Environment(\.scenePhase) private var scenePhase

    let talk: Talk
    let locked: Bool
    let openSettings: () -> Void
    // iOS has no menu bar; the on-screen dino button opens the panel, so
    // this closure is accepted for call-site parity with macOS and unused.
    let showDino: () -> Void

    func body(content: Content) -> some View {
        content
            .ignoresSafeArea(edges: locked ? .all : [])
            .onReceive(NotificationCenter.default.publisher(
                for: UIApplication.didReceiveMemoryWarningNotification)) { _ in
                lowMemoryWarning += 1
                trace(.warn, "#\(lowMemoryWarning): \(Memory.report())")
            }
            .onChange(of: scenePhase) { _, newPhase in // pause GPU/speech
                backgrounded = (newPhase != .active)   // when not active
                if newPhase == .active { talk.resumeAfterBackground() }
            }
    }

}
