import Foundation

final class TTS {

    private var handle: OpaquePointer?
    let sampleRate: Double

    init?(gguf: String, voices: String, rules: String, list: String) {
        handle = tts_create(gguf, voices, rules, list)
        if handle != nil {
            sampleRate = Double(tts_sample_rate())
        } else {
            return nil
        }
    }

    deinit { if let h = handle { tts_destroy(h) } }

    func synth(_ text: String,
               voice: String = "Kiki",
               speed: Float = 1.0) -> [Float]? {
        var result: [Float]? = nil
        var n: UInt64 = 0
        if let h = handle,
           let buf = tts_speak(h, text, voice, speed, &n), n > 0 {
            result = Array(UnsafeBufferPointer(start: buf, count: Int(n)))
            tts_free(buf)
        }
        return result
    }

}
