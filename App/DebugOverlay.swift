import SwiftUI

struct DebugOverlay: View {

    @ObservedObject var debug: DebugState
    @ObservedObject var talk: Talk
    @State private var tab: Tab = .console
    @State private var confirmReset = false
    @AppStorage("storiesEnabled") private var storiesEnabled = true

    private enum Tab: Hashable { case console, transcript, avatar }

    var body: some View {
        VStack(spacing: 10) {
            header
            Picker("Tab", selection: $tab) {
                Text("Console").tag(Tab.console)
                Text("Transcript").tag(Tab.transcript)
                Text("Avatar").tag(Tab.avatar)
            }
            .pickerStyle(.segmented)
            Divider()
            switch tab {
                case .console:    console
                case .transcript: transcript
                case .avatar:     AvatarDebugPanel()
            }
        }
        .padding()
        .background(.regularMaterial)
        .debugPanelFrame()
    }

    private var header: some View {
        HStack {
            FrogLabel(text: "🐸 Debug", imageHeight: 18).font(.headline)
            Label(talk.brainLabel, systemImage: "brain")
                .font(.caption2)
                .foregroundStyle(.secondary)
            Spacer()
            Button("Reset", role: .destructive) { confirmReset = true }
                .buttonStyle(.bordered)
                .help("Wipe all app data and quit; relaunch starts at the EULA")
                .confirmationDialog("Reset Talking Frog?",
                                    isPresented: $confirmReset) {
                    Button("Wipe everything and quit",
                           role: .destructive) { debug.reset() }
                    Button("Cancel", role: .cancel) { }
                } message: {
                    Text("Erases settings, the downloaded brain, and caches. " +
                         "The next launch starts fresh from the EULA.")
                }
            Button { debug.showDebug = false } label: {
                Image(systemName: "xmark.circle.fill").font(.title2)
            }
            .buttonStyle(.plain)
            .keyboardShortcut(.cancelAction)
            .help("Close (return to the frog)")
        }
    }

    private var console: some View {
        VStack(spacing: 10) {
            Picker("Level", selection: $debug.minLevel) {
                Text("debug").tag(TraceLevel.debug)
                Text("info").tag(TraceLevel.info)
                Text("warn").tag(TraceLevel.warn)
                Text("error").tag(TraceLevel.error)
            }
            .pickerStyle(.segmented)
            HStack {
                Toggle("Timestamps", isOn: $debug.showTimestamps)
                    .toggleStyle(.switch)
                Toggle("Yield", isOn: $talk.voiceYield)
                    .toggleStyle(.switch)
                    .help("Pause on the child's voice (off = volume duck)")
                Toggle("fp16", isOn: $talk.audioFP16)
                    .toggleStyle(.switch)
                    .help("Round-trip spoken audio through Float16")
                Toggle("Stories", isOn: $storiesEnabled)
                    .toggleStyle(.switch)
                    .help("Show the book button that tells a random story")
                Spacer()
                statsStrip
            }
            ScrollView {
                Text(debug.logText.isEmpty ? "(no log yet)" : debug.logText)
                    .font(.system(.caption2, design: .monospaced))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
    }

    // The conversation as the router saw it: heard speech (blue), frog
    // lines (green), routing/gate decisions (yellow), events (gray).

    private var transcript: some View {
        VStack(spacing: 10) {
            HStack {
                Text("\(talk.interactions.count) entries")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                Spacer()
                Button("Copy") {
                    platformCopyText(Self.plain(talk.interactions))
                }
            }
            ScrollViewReader { proxy in
                ScrollView {
                    Text(Self.attributed(talk.interactions))
                        .font(.system(.caption2, design: .monospaced))
                        .textSelection(.enabled)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .id("tail")
                }
                .onChange(of: talk.interactions.count) { _, _ in
                    proxy.scrollTo("tail", anchor: .bottom)
                }
                .onAppear { proxy.scrollTo("tail", anchor: .bottom) }
            }
        }
    }

    private static let clock: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f
    }()

    private static func attributed(
        _ items: [Interaction]) -> AttributedString {
        var out = AttributedString()
        for item in items {
            var stamp = AttributedString(clock.string(from: item.at) + " ")
            stamp.foregroundColor = .secondary
            var line = AttributedString(item.text + "\n")
            line.foregroundColor = color(item.kind)
            out += stamp
            out += line
        }
        return out
    }

    private static func plain(_ items: [Interaction]) -> String {
        items.map { item in
            "\(clock.string(from: item.at)) [\(name(item.kind))] \(item.text)"
        }.joined(separator: "\n")
    }

    private static func color(_ kind: Interaction.Kind) -> Color {
        var result = Color.secondary
        switch kind {
            case .heard:    result = .blue
            case .frog:     result = .green
            case .decision: result = .yellow
            case .event:    result = Color.secondary
        }
        return result
    }

    private static func name(_ kind: Interaction.Kind) -> String {
        var result = "event"
        switch kind {
            case .heard:    result = "heard"
            case .frog:     result = "frog"
            case .decision: result = "decision"
            case .event:    result = "event"
        }
        return result
    }

    private var statsStrip: some View {
        HStack(spacing: 14) {
            if let m = talk.lastMetrics {
                Text(String(format: "pp %.1f t/s", m.ppTokensPerSec))
                Text(String(format: "tg %.1f t/s", m.tgTokensPerSec))
            } else {
                Text("no turn yet").foregroundStyle(.secondary)
            }
            Text(String(format: "ttfs %.2fs", talk.ttfsAvg))
            Text(String(format: "ttft %.2fs", talk.ttftAvg))
            Text(String(format: "foot %.0f MB", debug.footprintMB))
            Text(String(format: "budget %.0f MB", debug.budgetMB))
        }
        .font(.caption.monospacedDigit())
        .foregroundStyle(.secondary)
    }

}
