import SwiftUI

// Shown right after the EULA: why the app needs the microphone and speech
// recognition, and the privacy promise that nothing is collected or leaves the
// device. Read aloud in Luna; Understood unlocks once the read finishes (or
// right away when the device is muted).

struct Access: View {

    @ObservedObject var talk: Talk
    let onAcknowledge: () -> Void

    private let explanation = """
        The frog needs to hear you. It listens with the microphone.

        Your words become text right on this device. Nothing is sent anywhere.

        Nothing you say is saved. Nothing the frog says is saved. It all \
        stays here and goes away as you talk.

        Next, the device will ask to use the microphone and speech \
        recognition. Please allow both.
        """

    var body: some View {
        ViewThatFits(in: .vertical) {
            card
            ScrollView { card }
        }
        .frame(maxWidth: 560)
        .fillContainer()
        .background(backdrop)
        .animation(.easeInOut(duration: 0.25), value: talk.volumeLow)
        .onAppear { talk.speakText(explanation) }
    }

    private var card: some View {
        VStack(spacing: 22) {
            Image(systemName: "mic.circle.fill")
                .font(.system(size: 56))
                .foregroundStyle(.green)
            Text("Hearing You, Privately").font(.title.bold())
            Text(explanation)
                .font(platformTermsFont)
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            if talk.volumeLow { VolumeHint() }
            Button {
                talk.stopText()
                onAcknowledge()
            } label: {
                Text("Understood").font(.headline)
                    .frame(maxWidth: .infinity).padding(.vertical, 6)
            }
            .buttonStyle(.borderedProminent)
            .disabled(!(talk.spokenTextDone || talk.volumeLow))
        }
        .padding(28)
        .frame(maxWidth: .infinity)
    }

    private var backdrop: some View {
        LinearGradient(colors: [Color.purple.opacity(0.12),
                                Color.blue.opacity(0.10)],
                       startPoint: .top, endPoint: .bottom)
            .ignoresSafeArea()
    }

}
