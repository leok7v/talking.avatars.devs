import SwiftUI
import UIKit
import QuartzCore

final class AvatarMetalView: UIView {

    var onResize: ((Double, Double) -> Void)?

    override class var layerClass: AnyClass { CAMetalLayer.self }

    override func layoutSubviews() {
        super.layoutSubviews()
        pushSize()
    }

    var metalLayer: CAMetalLayer? { layer as? CAMetalLayer }

    func pushSize() {
        let scale = window?.screen.scale ?? 2
        onResize?(Double(bounds.width * scale),
                  Double(bounds.height * scale))
    }

    func makeLink(target: Any, selector: Selector) -> CADisplayLink {
        CADisplayLink(target: target, selector: selector)
    }

}

struct AvatarGLB: UIViewRepresentable {

    let engine: AvatarEngine

    func makeCoordinator() -> AvatarCoordinator {
        AvatarCoordinator(engine: engine)
    }

    func makeUIView(context: Context) -> AvatarMetalView {
        AvatarMetalView.make(engine)
    }

    func updateUIView(_ view: AvatarMetalView, context: Context) {
        context.coordinator.start(view)
    }

    static func dismantleUIView(_ view: AvatarMetalView,
                                coordinator: AvatarCoordinator) {
        coordinator.stop()
    }

}
