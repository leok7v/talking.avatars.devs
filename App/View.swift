import SwiftUI

extension View {

    func fillContainer() -> some View {
        self.frame(maxWidth: .infinity, maxHeight: .infinity)
    }

}

// Shown wherever the frog is meant to be heard but the device is muted or
// near-silent. One look across the app (main view and onboarding).
struct VolumeHint: View {
    var body: some View {
        Label("Turn up the volume to hear the frog",
              systemImage: "speaker.slash.fill")
            .font(.callout.weight(.medium))
            .padding(.horizontal, 14)
            .padding(.vertical, 9)
            .background(Color.orange.opacity(0.18), in: Capsule())
            .foregroundStyle(.primary)
            .transition(.opacity)
    }
}

// Text whose leading "🐸" marker renders as the friendly froggy image scaled
// to imageHeight (the system emoji is not used); the rest stays text in the
// ambient font. SwiftUI cannot scale a raster image inside a Text run, so the
// marker must lead - which every use of it does.
struct FrogLabel: View {

    let text: String
    var imageHeight: CGFloat = 22
    var alignment: VerticalAlignment = .center

    @ViewBuilder var body: some View {
        if let rest = Self.afterMarker(text) {
            HStack(alignment: alignment, spacing: 6) {
                Image("Froggy")
                    .resizable()
                    .scaledToFit()
                    .frame(height: imageHeight)
                Text(rest)
            }
        } else {
            Text(text)
        }
    }

    private static func afterMarker(_ s: String) -> String? {
        var result: String? = nil
        if s.hasPrefix("🐸") {
            result = String(s.dropFirst().drop(while: { ch in ch == " " }))
        }
        return result
    }

}
