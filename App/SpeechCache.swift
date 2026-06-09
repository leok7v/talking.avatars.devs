import Foundation
import os

// Disk + RAM cache for synthesized fixed phrases: a ~250KB read beats
// ~0.4s of synth, on exactly the devices where the TTS competes with
// prefill for CPU. Regenerable derived data, so it lives in
// Library/Caches - an OS purge costs one background re-render. Layout:
//
//   Caches/tts/<fingerprint>/<voice>-<speed>/<fnv64(text)>.f32
//
// The fingerprint covers the TTS resource set (model, voices, rules,
// lexicon), so a resource change invalidates every phrase; sibling
// generations are pruned at startup. RAM keeps only the current
// (voice, speed) key, mirroring how the app speaks.

final class SpeechCache {

    private let io = DispatchQueue(label: "frog.speechcache",
                                   qos: .utility)
    private let ram = OSAllocatedUnfairLock<
        (key: String, pcm: [String: [Float]])>(initialState: ("", [:]))
    private let root: URL?

    init() {
        var dir: URL? = nil
        if let caches = FileManager.default.urls(
               for: .cachesDirectory, in: .userDomainMask).first {
            let tts = caches.appendingPathComponent("tts",
                                                    isDirectory: true)
            dir = tts.appendingPathComponent(Self.fingerprint(),
                                             isDirectory: true)
            io.async { Self.prune(tts, keep: dir!) }
        }
        root = dir
    }

    func cached(_ text: String, voice: String,
                speed: Float) -> [Float]? {
        let key = Self.key(voice, speed)
        var pcm = ram.withLock { state in
            state.key == key ? state.pcm[text] : nil
        }
        if pcm == nil, let url = url(text, key),
           let data = try? Data(contentsOf: url) {
            let loaded = data.withUnsafeBytes { raw in
                Array(raw.bindMemory(to: Float.self))
            }
            if !loaded.isEmpty {
                remember(text, key, loaded)
                pcm = loaded
            }
        }
        return pcm
    }

    func store(_ text: String, voice: String, speed: Float,
               pcm: [Float]) {
        let key = Self.key(voice, speed)
        remember(text, key, pcm)
        if let url = url(text, key) {
            io.async {
                let dir = url.deletingLastPathComponent()
                try? FileManager.default.createDirectory(
                    at: dir, withIntermediateDirectories: true)
                let data = pcm.withUnsafeBufferPointer { buffer in
                    Data(buffer: buffer)
                }
                try? data.write(to: url, options: .atomic)
            }
        }
    }

    private func remember(_ text: String, _ key: String,
                          _ pcm: [Float]) {
        ram.withLock { state in
            if state.key != key { state = (key, [:]) }
            state.pcm[text] = pcm
        }
    }

    private func url(_ text: String, _ key: String) -> URL? {
        root?.appendingPathComponent(key, isDirectory: true)
            .appendingPathComponent(Self.fnv64(text) + ".f32")
    }

    private static func key(_ voice: String, _ speed: Float) -> String {
        voice + "-" + String(format: "%.2f", speed)
    }

    private static func fnv64(_ text: String) -> String {
        var hash: UInt64 = 0xcbf29ce484222325
        for byte in text.utf8 {
            hash = (hash ^ UInt64(byte)) &* 0x100000001b3
        }
        return String(format: "%016llx", hash)
    }

    // Bundle file sizes + install mtimes of the TTS resource set; any
    // model / lexicon / rules change lands in a fresh generation.
    private static func fingerprint() -> String {
        let resources = [("kittens", "gguf"), ("voices", "safetensors"),
                         ("en_rules", ""), ("en_list", "")]
        var parts = ["v1"]
        for (name, ext) in resources {
            if let path = Bundle.main.path(forResource: name,
                                           ofType: ext),
               let attrs = try? FileManager.default
                   .attributesOfItem(atPath: path) {
                let size = (attrs[.size] as? Int64) ?? 0
                let mtime = (attrs[.modificationDate] as? Date)?
                    .timeIntervalSince1970 ?? 0
                parts.append("\(size).\(Int(mtime))")
            }
        }
        return parts.joined(separator: "-")
    }

    private static func prune(_ tts: URL, keep: URL) {
        let fm = FileManager.default
        let entries = (try? fm.contentsOfDirectory(
            at: tts, includingPropertiesForKeys: nil)) ?? []
        for entry in entries where entry.lastPathComponent
            != keep.lastPathComponent {
            try? fm.removeItem(at: entry)
        }
    }

}
