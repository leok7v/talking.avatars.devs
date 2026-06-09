import AVFoundation
import Speech
import os

// Audio-to-text: owns the mic tap, the analyzer input stream, and the
// per-engine arming/re-arming. Emits trimmed (text, isFinal) through
// onText; conversation state stays with the owner, reached only through
// the injected hooks.

final class Listener {

    private let stt = TranscriberKit()
    private var analyzer: SpeechAnalyzer?
    private var continuation: AsyncStream<AnalyzerInput>.Continuation?
    private var stream: AsyncStream<AnalyzerInput>?
    private(set) var analyzerFormat: AVAudioFormat?

    var micGate: () -> Bool = { true }            // false drops tap input
    var onMono: ((AVAudioPCMBuffer) -> Void)?     // pre-conversion, per buffer
    var onText: ((String, Bool) async -> Void)?   // trimmed text, isFinal
    var isActive: () -> Bool = { false }          // gates the re-arm
    var onRearm: (() -> Void)?

    // nil when neither STT engine yields a transcriber or no usable
    // analyzer format exists.

    func prepare() async throws -> (Transcriber, AVAudioFormat)? {
        var result: (Transcriber, AVAudioFormat)? = nil
        let chosen = try await stt.prepareTranscriber()
        if let chosen {
            let targetFormat = await SpeechAnalyzer
                .bestAvailableAudioFormat(
                    compatibleWith: [TranscriberKit.module(chosen)])
            if let targetFormat, targetFormat.channelCount > 0,
               targetFormat.sampleRate > 0 {
                analyzerFormat = targetFormat
                result = (chosen, targetFormat)
            }
        }
        return result
    }

    func installTap(_ input: AVAudioInputNode,
                    _ sourceFormat: AVAudioFormat,
                    _ targetFormat: AVAudioFormat) {
        let monoFormat = AVAudioFormat(
            standardFormatWithSampleRate: sourceFormat.sampleRate,
            channels: 1)!
        let converter = AVAudioConverter(from: monoFormat,
                                         to: targetFormat)
        let (stream, cont) = AsyncStream
            .makeStream(of: AnalyzerInput.self)
        continuation = cont
        self.stream = stream
        input.removeTap(onBus: 0)
        input.installTap(onBus: 0, bufferSize: 1024,
                         format: sourceFormat) { [weak self] buffer, _ in
            if let self, self.micGate(),
               buffer.frameLength > 0,
               let converter,
               let mono = Self.extractMono(from: buffer),
               let converted = Self.convert(mono, with: converter,
                                            to: targetFormat) {
                self.onMono?(mono)
                self.continuation?.yield(AnalyzerInput(buffer: converted))
            }
        }
    }

    func attach(_ transcriber: Transcriber) {
        if let stream {
            self.stream = nil
            attachAnalyzer(transcriber, stream)
        }
    }

    func stop() {
        continuation?.finish()
        continuation = nil
        if let a = analyzer {
            Task { await a.cancelAndFinishNow() }
            analyzer = nil
        }
    }

    func inject(_ buffer: AVAudioPCMBuffer) {
        continuation?.yield(AnalyzerInput(buffer: buffer))
    }

    // One task consumes results; one drives the analyzer over the input
    // stream. Re-arm is per-engine, off each engine's true session-ended
    // signal. SpeechTranscriber's start(inputSequence:) RETURNS PROMPTLY
    // (the run continues in the background), so its re-arm hangs off the
    // results loop ending (handleResults) — re-arming off start's return
    // spins a ~200ms re-arm loop and listening never stabilizes.
    // DictationTranscriber's analyzeSequence BLOCKS until the
    // short-dictation session self-completes, so its re-arm hangs off that
    // return; its results loop stays a pure consumer. DictationTranscriber
    // driven by start(inputSequence:) stays deaf — analyzeSequence is the
    // proven driver (../duplex.dialog.swift).

    private func attachAnalyzer(_ t: Transcriber,
                                _ stream: AsyncStream<AnalyzerInput>) {
        let a = SpeechAnalyzer(modules: [TranscriberKit.module(t)])
        analyzer = a
        Task { await self.handleResults(t) }
        Task { await self.runAnalyzer(a, t, stream) }
    }

    private func runAnalyzer(_ a: SpeechAnalyzer, _ t: Transcriber,
                             _ stream: AsyncStream<AnalyzerInput>) async {
        do {
            switch t {
                case .speech:
                try await a.start(inputSequence: stream)
                case .dictation:
                _ = try await a.analyzeSequence(stream)
            }
        } catch {
            trace(.error, "analyzer run failed: \(error)")
        }
        if case .dictation = t { await rearmListening() }
    }

    private func rearmListening() async {
        if isActive() {
            try? await Task.sleep(for: .milliseconds(200))
            if isActive() {
                trace(.info, "re-arming listening")
                onRearm?()
                let t = stt.currentTranscriber()
                let (stream, cont) = AsyncStream
                    .makeStream(of: AnalyzerInput.self)
                continuation = cont
                attachAnalyzer(t, stream)
            }
        }
    }

    // Two typed loops because `.text` is declared on each concrete Result,
    // not the shared SpeechModuleResult protocol; `.isFinal` is shared.

    private func handleResults(_ t: Transcriber) async {
        do {
            switch t {
                case .speech(let s):
                for try await r in s.results {
                    await dispatchResult(r.text, isFinal: r.isFinal)
                }
                case .dictation(let d):
                for try await r in d.results {
                    await dispatchResult(r.text, isFinal: r.isFinal)
                }
            }
            trace(.warn, "transcriber results stream ended")
        } catch {
            trace(.error, "transcriber failed: \(error)")
        }
        if case .speech = t { await rearmListening() }
    }

    private func dispatchResult(_ raw: AttributedString,
                                isFinal: Bool) async {
        let text: String = {
            var s = String(raw.characters)
                .trimmingCharacters(in: .whitespacesAndNewlines)
            while let c = s.first, !c.isLetter && !c.isNumber {
                s.removeFirst()
            }
            return s.trimmingCharacters(in: .whitespacesAndNewlines)
        }()
        trace(isFinal ? .info : .debug, "asr final=\(isFinal) '\(text)'")
        await onText?(text, isFinal)
    }

    private static func extractMono(
        from buffer: AVAudioPCMBuffer) -> AVAudioPCMBuffer? {
        var result: AVAudioPCMBuffer? = nil
        if let src = buffer.floatChannelData?[0] {
            let fmt = AVAudioFormat(
                standardFormatWithSampleRate: buffer.format.sampleRate,
                channels: 1)!
            if let mono = AVAudioPCMBuffer(
                   pcmFormat: fmt, frameCapacity: buffer.frameLength) {
                mono.frameLength = buffer.frameLength
                mono.floatChannelData![0].update(
                    from: src, count: Int(buffer.frameLength))
                result = mono
            }
        }
        return result
    }

    private static func convert(
        _ buffer: AVAudioPCMBuffer,
        with converter: AVAudioConverter,
        to format: AVAudioFormat) -> AVAudioPCMBuffer? {
        let ratio = format.sampleRate / buffer.format.sampleRate
        let cap = AVAudioFrameCount(
            Double(buffer.frameLength) * ratio) + 1024
        var result: AVAudioPCMBuffer? = nil
        if let out = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: cap) {
            let consumed = OSAllocatedUnfairLock(initialState: false)
            var err: NSError?
            converter.convert(to: out, error: &err) { _, status in
                let give = consumed.withLock { flag -> Bool in
                    var first = false
                    if !flag {
                        flag = true
                        first = true
                    }
                    return first
                }
                status.pointee = give ? .haveData : .noDataNow
                return give ? buffer : nil
            }
            result = out.frameLength > 0 ? out : nil
        }
        return result
    }

}
