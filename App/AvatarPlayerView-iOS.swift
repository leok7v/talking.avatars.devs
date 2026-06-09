import SwiftUI
import UIKit
import AVFoundation

final class AvatarPlayerHost: UIView {

    override class var layerClass: AnyClass { AVPlayerLayer.self }

    var playerLayer: AVPlayerLayer? { layer as? AVPlayerLayer }

}

struct AvatarPlayer: UIViewRepresentable {

    let player: AVPlayer

    func makeUIView(context: Context) -> AvatarPlayerHost {
        let view = AvatarPlayerHost()
        view.backgroundColor = .clear
        view.isOpaque = false
        if let pl = view.playerLayer {
            pl.player = player
            pl.videoGravity = .resizeAspect
        }
        return view
    }

    func updateUIView(_ view: AvatarPlayerHost, context: Context) { }

}
