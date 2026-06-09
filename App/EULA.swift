import SwiftUI

struct EULA: View {

    @ObservedObject var talk: Talk
    let onAgree: () -> Void
    let onDecline: () -> Void

    private let terms = """
        This app is provided "as is", for fun and learning, with no warranty \
        of any kind. It talks using on-device AI that can be wrong or \
        surprising — do not rely on it, and please supervise children \
        while they use it.

        To the fullest extent permitted by law, the author accepts no \
        liability for any harm, loss, or damages arising from use of this app.

        Tap Agree to accept and continue, or Decline to quit.
        """

    var body: some View {
        ViewThatFits(in: .vertical) {
            card
            ScrollView { card }
        }
        .frame(maxWidth: 560) // tidy on wide macOS windows
        .fillContainer()
        .background(backdrop)
        .animation(.easeInOut(duration: 0.25), value: talk.volumeLow)
        .onAppear { talk.speakText(terms) }
    }

    private var card: some View {
        VStack(spacing: 22) {
            Image("Froggy")
                .resizable()
                .scaledToFit()
                .frame(height: 64)
            Text("Talking Frog").font(.largeTitle.bold())
            Text(terms)
                .font(platformTermsFont)
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            if talk.volumeLow { VolumeHint() }
            buttons
        }
        .padding(28)
        .frame(maxWidth: .infinity)
    }

    private var buttons: some View {
        HStack(spacing: 14) {
            Button(role: .destructive) {
                talk.stopText()
                onDecline()
            } label: {
                Text("Decline").font(.headline)
                    .frame(maxWidth: .infinity).padding(.vertical, 6)
            }
            .buttonStyle(.bordered)
            Button {
                talk.stopText()
                onAgree()
            } label: {
                Text("Agree").font(.headline)
                    .frame(maxWidth: .infinity).padding(.vertical, 6)
            }
            .buttonStyle(.borderedProminent)
            // Agree unlocks once the terms have been read, or right away if
            // the device is muted (nothing to wait to hear).
            .disabled(!(talk.spokenTextDone || talk.volumeLow))
        }
    }

    private var backdrop: some View {
        LinearGradient(colors: [Color.purple.opacity(0.12),
                                Color.blue.opacity(0.10)],
                       startPoint: .top, endPoint: .bottom)
            .ignoresSafeArea()
    }
}
