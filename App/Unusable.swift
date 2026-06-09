import SwiftUI

// A dead end: the app cannot run because the child declined the terms or the
// microphone / speech-recognition access it needs. There is no in-app way back
// from a denied permission, so the advice is to delete it, or close and open
// again after reconsidering (the terms) or granting access in Settings.

struct Unusable: View {

    enum Reason { case eulaDeclined, permissionDenied }

    let reason: Reason
    let onClose: () -> Void

    private var message: String {
        var result = ""
        switch reason {
            case .eulaDeclined:
                result = "Talking Frog can't run without agreeing to the " +
                         "terms."
            case .permissionDenied:
                result = "Talking Frog needs the microphone and speech " +
                         "recognition to hear you and talk back. Without " +
                         "them there is nothing it can do."
        }
        return result
    }

    var body: some View {
        VStack(spacing: 22) {
            Image("Froggy")
                .resizable()
                .scaledToFit()
                .frame(height: 64)
                .opacity(0.5)
            Text("Talking Frog").font(.largeTitle.bold())
            Text(message)
                .font(platformTermsFont)
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            Text("Close and delete the app, or close and open it again if " +
                 "you change your mind.")
                .font(.callout)
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
            if reason == .permissionDenied {
                Button(action: platformOpenSettings) {
                    Text("Open Settings").font(.headline)
                        .frame(maxWidth: .infinity).padding(.vertical, 6)
                }
                .buttonStyle(.borderedProminent)
            }
            Button(role: .destructive, action: onClose) {
                Text("Close").font(.headline)
                    .frame(maxWidth: .infinity).padding(.vertical, 6)
            }
            .buttonStyle(.bordered)
        }
        .padding(28)
        .frame(maxWidth: 560)
        .fillContainer()
        .background(backdrop)
    }

    private var backdrop: some View {
        LinearGradient(colors: [Color.purple.opacity(0.12),
                                Color.blue.opacity(0.10)],
                       startPoint: .top, endPoint: .bottom)
            .ignoresSafeArea()
    }

}
