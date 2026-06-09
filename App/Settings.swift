import SwiftUI

private let ageRanges: [(label: String, lower: Int)] = [
    ("5", 5), ("6", 6), ("7", 7), ("8", 8), ("9", 9),
    ("10", 10), ("11", 11), ("12", 12),
    ("13-14", 13), ("15-17", 15), ("18-20", 18),
    ("21+", 21), ("25+", 25), ("30+", 30), ("40+", 40),
    ("50+", 50), ("60+", 60),
]

struct Settings: View {

    @Environment(\.dismiss) private var dismiss

    @Binding var age: Int
    var confirmTitle = "Done"
    var showAudio = false
    var onConfirm: (() -> Void)? = nil

    private let rowHeight: CGFloat = 60
    private var wheelHeight: CGFloat { rowHeight * 5 }

    @State private var centred: Int?
    @State private var defaultPulse = 0
    @AppStorage("frogSpeed") private var speed = 1.0
    @AppStorage("frogVoice") private var voice = Voice.luna.rawValue

    private let speeds: [Double] = [0.8, 0.9, 1.0, 1.1, 1.2]

    var body: some View {
        VStack(spacing: 20) {
            Text("What is your age:")
                .font(.title2.weight(.semibold))
                .padding(.top, 24)
            wheel
            if showAudio {
                Divider()
                speedControl
                Divider()
                voiceControl
            }
            buttonRow
        }
        .padding(.horizontal, 28)
        .padding(.bottom, 24)
        .fillContainer()
        .background(backdrop)
    }

    // The wheel absorbs whatever vertical space the window offers (at least
    // five rows), so resizing grows the picker instead of pooling empty space;
    // the centering margins recompute from the live height so the first and
    // last rows can still reach the selection band.
    private var wheel: some View {
        GeometryReader { geo in
            ScrollView(.vertical, showsIndicators: false) {
                LazyVStack(spacing: 0) {
                    ForEach(ageRanges, id: \.lower) { range in
                        AgeRow(label: range.label, rowHeight: rowHeight,
                               selected: range.lower == centred)
                            .id(range.lower)
                    }
                }
                .scrollTargetLayout()
            }
            .contentMargins(.vertical,
                            max(0, (geo.size.height - rowHeight) / 2),
                            for: .scrollContent)
            .scrollTargetBehavior(.viewAligned)
            .scrollPosition(id: $centred, anchor: .center)
            .overlay(alignment: .center) { selectionBand }
        }
        .frame(minHeight: wheelHeight)
        .onAppear {
            centred = ageRanges.last { range in range.lower <= age }?.lower
                ?? ageRanges.first?.lower
        }
        .onChange(of: centred) { _, now in
            if let now, now != age { age = now }
        }
    }

    private var speedControl: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("Speaking speed")
                .font(.callout.weight(.medium))
            Picker("Speed", selection: $speed) {
                ForEach(speeds, id: \.self) { value in
                    Text(String(format: "%.1f", value)).tag(value)
                }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private var voiceControl: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("Voice")
                .font(.callout.weight(.medium))
            Picker("Voice", selection: $voice) {
                ForEach(Voice.allCases) { choice in
                    Text(choice.rawValue).tag(choice.rawValue)
                }
            }
            .pickerStyle(.menu)
            .labelsHidden()
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private var buttonRow: some View {
        HStack(spacing: 14) {
            if showAudio {
                Button("Default") {
                    haptic()
                    defaultPulse += 1
                    resetDefaults()
                }
                .buttonStyle(.bordered)
                .tint(.blue)
                .phaseAnimator([1.0, 0.9],
                               trigger: defaultPulse) { content, scale in
                    content.scaleEffect(scale)
                } animation: { _ in .spring(duration: 0.2) }
            }
            Button(confirmTitle) {
                haptic()
                if let onConfirm {
                    onConfirm()
                } else {
                    dismiss()
                }
            }
            .buttonStyle(.borderedProminent)
        }
        .font(.headline)
    }

    // Voice, speed, and the voice-tuned gain; the child's age stays as
    // chosen.
    private func resetDefaults() {
        voice = Voice.luna.rawValue
        speed = 1.0
        UserDefaults.standard.removeObject(forKey: "frogVolume")
    }

    private var selectionBand: some View {
        RoundedRectangle(cornerRadius: 14)
            .strokeBorder(Color.accentColor.opacity(0.8), lineWidth: 2)
            .frame(height: rowHeight)
            .shadow(color: .accentColor.opacity(0.35), radius: 12)
            .allowsHitTesting(false)
    }

    private var backdrop: some View {
        LinearGradient(
            colors: [Color.purple.opacity(0.12), Color.blue.opacity(0.10)],
            startPoint: .top, endPoint: .bottom)
        .ignoresSafeArea()
    }
    
}

private struct AgeRow: View {

    let label: String
    let rowHeight: CGFloat
    var selected = false

    var body: some View {
        Text(label)
            .font(.system(size: 34, weight: .heavy, design: .rounded))
            .foregroundStyle(fill)
            .frame(maxWidth: .infinity)
            .frame(height: rowHeight)
            .scrollTransition(axis: .vertical) { content, phase in
                Self.depth(content, phase)
            }
    }

    private var fill: AnyShapeStyle {
        selected
            ? AnyShapeStyle(LinearGradient(colors: [.accentColor, .purple],
                                           startPoint: .leading,
                                           endPoint: .trailing))
            : AnyShapeStyle(Color.primary)
    }

    nonisolated private static func depth(_ content: EmptyVisualEffect,
                                          _ phase: ScrollTransitionPhase)
                                          -> some VisualEffect {
        let near = 1 - abs(phase.value)
        return content
            .opacity(max(0.2, near))
            .scaleEffect(max(0.55, near))
            .rotation3DEffect(.degrees(Double(phase.value) * 55),
                              axis: (x: 1, y: 0, z: 0), perspective: 0.6)
    }

}

#Preview {

    struct Host: View {
        @State private var age = 7
        var body: some View { Settings(age: $age, showAudio: true) }
    }
    return Host()

}
