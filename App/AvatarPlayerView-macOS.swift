import SwiftUI
import AppKit
import AVFoundation

final class AvatarPlayerHost: NSView {

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        wantsLayer = true
    }

    override func makeBackingLayer() -> CALayer { AVPlayerLayer() }

    var playerLayer: AVPlayerLayer? { layer as? AVPlayerLayer }

}

struct AvatarPlayer: NSViewRepresentable {

    let player: AVPlayer

    func makeNSView(context: Context) -> AvatarPlayerHost {
        let view = AvatarPlayerHost()
        view.wantsLayer = true
        if let pl = view.playerLayer {
            pl.player = player
            pl.videoGravity = .resizeAspect
            pl.backgroundColor = NSColor.clear.cgColor
        }
        return view
    }

    func updateNSView(_ view: AvatarPlayerHost, context: Context) { }

}
