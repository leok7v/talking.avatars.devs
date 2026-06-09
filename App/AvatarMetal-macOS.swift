import SwiftUI
import AppKit
import QuartzCore

final class AvatarMetalView: NSView {

    var onResize: ((Double, Double) -> Void)?

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        wantsLayer = true
    }

    override func makeBackingLayer() -> CALayer { CAMetalLayer() }

    override func layout() {
        super.layout()
        pushSize()
    }

    var metalLayer: CAMetalLayer? { layer as? CAMetalLayer }

    func pushSize() {
        let scale = window?.backingScaleFactor ?? 2
        onResize?(Double(bounds.width * scale),
                  Double(bounds.height * scale))
    }

    func makeLink(target: Any, selector: Selector) -> CADisplayLink {
        displayLink(target: target, selector: selector)
    }

}

struct AvatarGLB: NSViewRepresentable {

    let engine: AvatarEngine

    func makeCoordinator() -> AvatarCoordinator {
        AvatarCoordinator(engine: engine)
    }

    func makeNSView(context: Context) -> AvatarMetalView {
        AvatarMetalView.make(engine)
    }

    func updateNSView(_ view: AvatarMetalView, context: Context) {
        context.coordinator.start(view)
    }

    static func dismantleNSView(_ view: AvatarMetalView,
                                coordinator: AvatarCoordinator) {
        coordinator.stop()
    }

}
