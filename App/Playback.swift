import AVFoundation
import os

final class Playback: NSObject, AVAudioPlayerDelegate {

    let ttsFormat = AVAudioFormat(
        commonFormat: .pcmFormatFloat32,
        sampleRate: 24000, channels: 1, interleaved: false)!

    private let engine: AVAudioEngine
    private let player = AVAudioPlayerNode()
    private var format: AVAudioFormat?   // the mixer's format
    private var attached = false
    private let sem = OSAllocatedUnfairLock<DispatchSemaphore?>(
        initialState: nil)
    private var promptPlayer: AVAudioPlayer?
    private var onPromptDone: (() -> Void)?

    init(engine: AVAudioEngine) {
        self.engine = engine
        super.init()
    }

    // AVAudioPlayerNode play/pause/stop throw "_engine != nil" unless the
    // node is attached to a running engine. Listening setup can lag (or
    // fail) on a memory-pressured device, so every control checks this.
    var isReady: Bool { attached && engine.isRunning }

    var volume: Float {
        get { player.volume }
        set { player.volume = newValue }
    }

    // Re-connects every call: enabling voice processing can reconfigure the
    // shared engine's mixer format, and a player connected with the stale
    // format plays into nothing — buffers never complete and playback hangs.
    func attach() {
        if !attached {
            engine.attach(player)
            attached = true
        }
        let mixFmt = engine.mainMixerNode.outputFormat(forBus: 0)
        format = mixFmt
        engine.connect(player, to: engine.mainMixerNode, format: mixFmt)
    }

    func reset() { attached = false }

    func pause() { if isReady { player.pause() } }

    func play() { if isReady { player.play() } }

    // Stops the sentence being voiced and releases a blocked speak().

    func interrupt() {
        if isReady { player.stop() }
        sem.withLock { slot in slot }?.signal()
    }

    // Blocks until the buffer played back or interrupt() released it.
    // onStart runs once the buffer is about to be scheduled.

    func speak(_ rawPCM: [Float], autoplay: Bool,
               onStart: (() -> Void)? = nil) {
        if let outFmt = format, outFmt.sampleRate > 0,
           let pcm = buffer(Self.trimSilence(rawPCM), to: outFmt) {
            if !engine.isRunning {
                do {
                    try engine.start()
                } catch {
                    trace(.error, "engine start before play failed: \(error)")
                }
            }
            if engine.isRunning, attached {
                let s = DispatchSemaphore(value: 0)
                sem.withLock { slot in slot = s }
                onStart?()
                player.scheduleBuffer(pcm,
                                      completionCallbackType: .dataPlayedBack) {
                    _ in s.signal()
                }
                if !player.isPlaying && autoplay { player.play() }
                s.wait()
                sem.withLock { slot in slot = nil }
            }
        }
    }

    func playPrompt(_ pcm: [Float], volume: Float,
                    onDone: (() -> Void)? = nil) {
        let data = Self.wavData(pcm, sampleRate: Int(ttsFormat.sampleRate))
        do {
            let player = try AVAudioPlayer(data: data)
            player.delegate = self
            player.volume = volume
            promptPlayer = player
            onPromptDone = onDone
            let ok = player.play()
            trace(.info, "start prompt play=\(ok)")
        } catch {
            trace(.error, "start prompt failed: \(error)")
            onDone?()
        }
    }

    func stopPrompt() {
        onPromptDone = nil   // an interrupt is not a completion
        promptPlayer?.stop()
        promptPlayer = nil
    }

    func audioPlayerDidFinishPlaying(_ player: AVAudioPlayer,
                                     successfully flag: Bool) {
        let done = onPromptDone
        onPromptDone = nil
        promptPlayer = nil
        done?()
    }

    func buffer(_ pcm: [Float],
                to outFmt: AVAudioFormat) -> AVAudioPCMBuffer? {
        var result: AVAudioPCMBuffer? = nil
        if let src = AVAudioPCMBuffer(
               pcmFormat: ttsFormat,
               frameCapacity: AVAudioFrameCount(pcm.count)) {
            src.frameLength = AVAudioFrameCount(pcm.count)
            pcm.withUnsafeBufferPointer { p in
                src.floatChannelData![0].update(
                    from: p.baseAddress!, count: pcm.count)
            }
            if outFmt.sampleRate == ttsFormat.sampleRate
                && outFmt.channelCount == ttsFormat.channelCount {
                result = src
            } else if let conv = AVAudioConverter(from: ttsFormat, to: outFmt),
                      let dst = AVAudioPCMBuffer(
                          pcmFormat: outFmt,
                          frameCapacity: AVAudioFrameCount(
                              Double(pcm.count) * outFmt.sampleRate
                              / ttsFormat.sampleRate) + 4096) {
                var fed = false
                var err: NSError?
                conv.convert(to: dst, error: &err) { _, status in
                    let out: AVAudioBuffer?
                    if fed {
                        status.pointee = .endOfStream
                        out = nil
                    } else {
                        fed = true
                        status.pointee = .haveData
                        out = src
                    }
                    return out
                }
                result = (err == nil && dst.frameLength > 0) ? dst : nil
            }
            // else: unsupported format pair — result stays nil
        }
        return result
    }

    private static func trimSilence(_ pcm: [Float],
                                    threshold: Float = 0.01,
                                    marginMs: Int = 50) -> [Float] {
        var result = pcm
        if !pcm.isEmpty {
            let margin = 24 * marginMs // 24 samples/ms @ 24 kHz
            var start = 0
            while start < pcm.count && abs(pcm[start]) < threshold {
                start += 1
            }
            var end = pcm.count - 1
            while end > start && abs(pcm[end]) < threshold { end -= 1 }
            // start >= end means all silence — leave as-is.
            if start < end {
                let lo = max(0, start - margin)
                let hi = min(pcm.count - 1, end + margin)
                if !(lo == 0 && hi == pcm.count - 1) {
                    result = Array(pcm[lo...hi])
                }
            }
        }
        return result
    }

    private static func wavData(_ pcm: [Float], sampleRate: Int) -> Data {
        let bits = 32, channels = 1
        let blockAlign = channels * bits / 8
        let byteRate = sampleRate * blockAlign
        let dataBytes = pcm.count * 4
        var d = Data()
        func u32(_ v: Int) {
            var x = UInt32(v).littleEndian
            withUnsafeBytes(of: &x) { bytes in d.append(contentsOf: bytes) }
        }
        func u16(_ v: Int) {
            var x = UInt16(v).littleEndian
            withUnsafeBytes(of: &x) { bytes in d.append(contentsOf: bytes) }
        }
        d.append(contentsOf: Array("RIFF".utf8))
        u32(36 + dataBytes)
        d.append(contentsOf: Array("WAVE".utf8))
        d.append(contentsOf: Array("fmt ".utf8))
        u32(16)               // fmt chunk size
        u16(3)                // IEEE float
        u16(channels)
        u32(sampleRate)
        u32(byteRate)
        u16(blockAlign)
        u16(bits)
        d.append(contentsOf: Array("data".utf8))
        u32(dataBytes)
        pcm.withUnsafeBufferPointer { buffer in
            d.append(contentsOf: UnsafeRawBufferPointer(buffer))
        }
        return d
    }

}
