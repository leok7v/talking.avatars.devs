import Foundation
import Speech

// One STT path over two engines: SpeechTranscriber (continuous, volatile
// partials; needs Apple-Intelligence hardware) preferred, DictationTranscriber
// (universal, self-completes a session) as the fallback.

enum Transcriber {
    case speech(SpeechTranscriber)
    case dictation(DictationTranscriber)
}

final class TranscriberKit {

    private(set) var locale = Locale(identifier: "en-US")
    private(set) var dictation = false   // fell back to DictationTranscriber

    static func module(_ t: Transcriber) -> any SpeechModule {
        let m: any SpeechModule
        switch t {
            case .speech(let s):    m = s
            case .dictation(let d): m = d
        }
        return m
    }

    private func makeSpeech() -> SpeechTranscriber {
        SpeechTranscriber(locale: locale,
                          transcriptionOptions: [],
                          reportingOptions: [.volatileResults],
                          attributeOptions: [])
    }

    // The preset is load-bearing: hand-rolled empty options leave
    // DictationTranscriber deaf on a live stream.

    private func makeDictation() -> DictationTranscriber {
        DictationTranscriber(locale: locale,
                             preset: .progressiveShortDictation)
    }

    func currentTranscriber() -> Transcriber {
        let t: Transcriber
        if dictation {
            t = .dictation(makeDictation())
        } else {
            t = .speech(makeSpeech())
        }
        return t
    }

    // An install request for an already-installed locale throws
    // SFSpeechErrorDomain "is not subscribed to transcription.en" on iOS;
    // request only when missing.

    private func installAsset(_ module: any SpeechModule) async throws {
        let req = try await AssetInventory
            .assetInstallationRequest(supporting: [module])
        if let req { try await req.downloadAndInstall() }
    }

    private func ensureSpeechAsset(_ t: SpeechTranscriber) async throws {
        let want = locale.identifier(.bcp47)
        let installed = await SpeechTranscriber.installedLocales
            .contains { loc in loc.identifier(.bcp47) == want }
        trace(.info, "stt speech \(want) installed=\(installed)")
        if !installed {
            // A managed system asset: without reserve(locale:) first, the
            // install throws "not subscribed" and we fall back to dictation.
            let reserved = try await AssetInventory.reserve(locale: locale)
            trace(.info, "stt speech reserve \(want)=\(reserved)")
            try await installAsset(t)
        }
    }

    private func ensureDictationAsset(_ t: DictationTranscriber) async throws {
        let want = locale.identifier(.bcp47)
        let installed = await DictationTranscriber.installedLocales
            .contains { loc in loc.identifier(.bcp47) == want }
        trace(.info, "stt dictation \(want) installed=\(installed)")
        if !installed { try await installAsset(t) }
    }

    // Each engine's install throw is trapped so it cannot abort the
    // fallback; on some non-AI devices the locale IS "supported" yet the
    // install is refused at runtime. nil = neither engine usable.

    func prepareTranscriber() async throws -> Transcriber? {
        let want = Locale(identifier: "en-US")
        var chosen: Transcriber? = nil
        let speechLoc = await SpeechTranscriber
            .supportedLocale(equivalentTo: want)
        if let loc = speechLoc {
            locale = loc
            dictation = false
            let t = makeSpeech()
            do {
                try await ensureSpeechAsset(t)
                chosen = .speech(t)
            } catch {
                trace(.warn, "speech asset install failed: \(error)")
            }
        }
        if chosen == nil {
            let dictLoc = await DictationTranscriber
                .supportedLocale(equivalentTo: want)
            if let loc = dictLoc {
                locale = loc
                dictation = true
                let t = makeDictation()
                do {
                    try await ensureDictationAsset(t)
                    chosen = .dictation(t)
                } catch {
                    trace(.warn, "dictation asset install failed: \(error)")
                }
            }
        }
        if chosen == nil {
            trace(.error, "stt en-US unsupported by Speech and Dictation")
        }
        return chosen
    }

}
