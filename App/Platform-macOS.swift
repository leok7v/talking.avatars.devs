import SwiftUI
import AppKit

// Very subtle tap confirmation, called from a control's action closure:
// the alignment tick on a Force Touch trackpad (silently nothing on
// other hardware).

func haptic() {
    NSHapticFeedbackManager.defaultPerformer
        .perform(.alignment, performanceTime: .now)
}

var platformFrogImage: Image? {
    var image: Image? = nil
    if let ns = NSImage(named: "Frog") { image = Image(nsImage: ns) }
    return image
}

func platformQuit() {
    NSApplication.shared.terminate(nil)
}

func platformCopyText(_ text: String) {
    NSPasteboard.general.clearContents()
    NSPasteboard.general.setString(text, forType: .string)
}

// Opens System Settings to the Privacy -> Microphone pane (the app list);
// there is no app-specific deep link on macOS as there is on iOS.
func platformOpenSettings() {
    if let url = URL(string: "x-apple.systempreferences:" +
                     "com.apple.preference.security?Privacy_Microphone") {
        NSWorkspace.shared.open(url)
    }
}

func platformAvailableMemory() -> Int64 {
    Memory.ramTotal - Memory.ramUsed()
}

let platformTermsFont = Font.title3

let platformWantsSmallBrain = false

extension View {

    func debugPanelFrame() -> some View {
        self.frame(minWidth: 460, minHeight: 380)
    }

    func lockTipTap(_ action: @escaping () -> Void) -> some View {
        self
    }

    func hintStepper(previous: @escaping () -> Void,
                     next: @escaping () -> Void) -> some View {
        HStack(spacing: 12) {
            hintStepButton("chevron.left.2", "Previous", previous)
            self
            hintStepButton("chevron.right.2", "Next", next)
        }
    }

}

private func hintStepButton(_ symbol: String, _ help: String,
                            _ action: @escaping () -> Void) -> some View {
    Button(action: action) {
        Image(systemName: symbol)
            .font(.title3)
            .foregroundStyle(.secondary)
            .padding(8)
            .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .help(help)
}

struct LifecycleChrome: ViewModifier {

    let talk: Talk
    let locked: Bool
    let openSettings: () -> Void
    let showDino: () -> Void

    func body(content: Content) -> some View {
        content
            .onReceive(NotificationCenter.default.publisher(
                for: .openSettings)) { _ in
                if !locked { openSettings() }
            }
            .onReceive(NotificationCenter.default.publisher(
                for: .showDino)) { _ in
                if !locked { showDino() }
            }
    }

}
