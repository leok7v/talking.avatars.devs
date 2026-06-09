import SwiftUI
import AppKit

extension Notification.Name {
    static let openSettings = Notification.Name("frog.openSettings")
    static let showDino = Notification.Name("frog.showDino")
}

final class AppDelegate: NSObject, NSApplicationDelegate {

    func applicationShouldTerminateAfterLastWindowClosed(
        _ sender: NSApplication) -> Bool { true }

}

@main struct App: SwiftUI.App {

    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate

    var body: some Scene {
        Window("Talking Frog", id: "frog") {
            ContentView().frame(minWidth: 480, minHeight: 640)
        }
        .windowResizability(.contentMinSize)
        .commands {
            CommandGroup(replacing: .newItem) { }
            CommandGroup(replacing: .appSettings) {
                Button("Settings…") {
                    NotificationCenter.default.post(
                        name: .openSettings, object: nil)
                }
                .keyboardShortcut(",", modifiers: .command)
            }
            CommandGroup(after: .appSettings) {
                Button("Show Dino…") {
                    NotificationCenter.default.post(
                        name: .showDino, object: nil)
                }
                .keyboardShortcut("d", modifiers: [.command, .shift])
            }
        }
    }

}
