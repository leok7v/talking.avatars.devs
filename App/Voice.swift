import Foundation

// The frog's selectable voices. Raw values match the friendly names in
// the C voice catalog (tts.c). The per-voice speed prior lives here in
// Swift (not the engine); the speed control multiplies it.
enum Voice: String, CaseIterable, Identifiable {
    case hugo   = "Hugo"
    case luna   = "Luna"
    case kiki   = "Kiki"
    case leo    = "Leo"
    case bella  = "Bella"
    case jasper = "Jasper"
    case bruno  = "Bruno"
    case rosie  = "Rosie"

    var id: String { rawValue }

    // Per-voice speed prior, the rate at control 1.0. The raw engine runs
    // hot (120-210 wpm depending on voice; measured with
    // rnd/cli/tts-speed), so these slow each voice to a calm ~140 wpm.
    // Capped at 1.0 so the one naturally slow voice (Bella) is left alone.
    // The speed control multiplies this prior.
    var prior: Double {
        switch self {
            case .kiki:   return 0.69
            case .hugo:   return 0.74
            case .luna:   return 0.77
            case .leo:    return 0.88
            case .bella:  return 1.0
            case .jasper: return 0.73
            case .bruno:  return 0.67
            case .rosie:  return 0.82
        }
    }
}
