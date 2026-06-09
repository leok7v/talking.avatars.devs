import SwiftUI
import Foundation

@MainActor
final class DebugState: ObservableObject {

    @Published var showDebug = false {
        didSet { showDebug ? startRefresh() : stopRefresh() }
    }
    @Published var showTimestamps = true { didSet { refresh() } }
    @Published var minLevel: TraceLevel = .info {
        didSet { trace_set_min_level(minLevel.c); refresh() }
    }
    @Published var logText = ""
    @Published var rssMB: Double = 0
    @Published var footprintMB: Double = 0 // what jetsam counts
    @Published var budgetMB: Double = 0    // jetsam budget remaining (iOS)

    private var refreshTimer: Timer?
    private var gate: DebugGate?

    func refresh() {
        let head = trace_head()
        let cap  = UInt64(TRACE_RING_CAPACITY)
        var i    = head > cap ? head - cap : 0
        let minRaw = minLevel.c.rawValue
        var out = ""
        while i < head {
            if let e = trace_at(i)?.pointee, e.level.rawValue >= minRaw {
                let file = e.file != nil ? String(cString: e.file) : "?"
                let fn   = e.function != nil ?
                    String(cString: e.function) : "?"
                let msg  = e.message != nil ?
                    String(cString: e.message) : ""
                let ts   = showTimestamps ?
                    String(format: "%8.3f ", e.timestamp) : ""
                out += "\(ts)[\(Self.levelName(e.level))] " +
                       "\(file):\(e.line) @\(fn) \(msg)\n"
            }
            i += 1
        }
        logText = out
        let vm = Memory.vmInfo()
        rssMB = Double(Memory.ramUsed()) / (1024 * 1024)
        footprintMB = Double(vm.footprint) / (1024 * 1024)
        budgetMB = Double(vm.remaining) / (1024 * 1024)
    }

    private static func levelName(_ l: trace_level) -> String {
        switch l.rawValue {
            case trace_level_debug.rawValue: return "DEBUG"
            case trace_level_info.rawValue:  return "INFO "
            case trace_level_warn.rawValue:  return "WARN "
            default:                         return "ERROR"
        }
    }

    private func startRefresh() {
        refresh()
        refreshTimer?.invalidate()
        refreshTimer = Timer.scheduledTimer(withTimeInterval: 0.5,
                                            repeats: true) { [weak self] _ in
            Task { @MainActor in self?.refresh() }
        }
    }

    private func stopRefresh() {
        refreshTimer?.invalidate()
        refreshTimer = nil
    }

    func startGate() {
        gate = DebugGate(isOpen: { [weak self] in self?.showDebug ?? true },
                         open: { [weak self] in self?.showDebug = true })
        gate?.arm()
    }

    // Debug-only: wipe all app storage and downloaded data, then quit, so the
    // next launch starts fresh from the EULA (re-onboard, re-download brain).
    func reset() {
        if let id = Bundle.main.bundleIdentifier {
            UserDefaults.standard.removePersistentDomain(forName: id)
        }
        try? FileManager.default.removeItem(at: ModelStore.modelsDir)
        if let caches = FileManager.default.urls(
               for: .cachesDirectory, in: .userDomainMask).first {
            try? FileManager.default.removeItem(
                at: caches.appendingPathComponent("tts", isDirectory: true))
        }
        platformQuit()
    }
}
