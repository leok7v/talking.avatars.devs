import SwiftUI
import QuartzCore
import MetalKit
#if os(macOS)
import AppKit
#else
import UIKit
#endif

#if os(macOS)
private typealias PlatformView = NSView
private typealias PlatformViewRep = NSViewRepresentable
#else
private typealias PlatformView = UIView
private typealias PlatformViewRep = UIViewRepresentable
#endif

// The characters share one renderer; each is a <Name>.glb + <Name>Skin
// .png pair in Resources (rig + clips + baked albedo). The dino's Idle
// clip is its tail wag, hence the per-character label for that clip.

enum DinoCharacter: String, CaseIterable, Identifiable {
    case dino = "Dino"
    case frog = "Frog"
    case kitten = "Kitten"
    case puppy = "Puppy"
    case hamster = "Hamster"
    case teddybear = "Teddybear"

    var id: String { rawValue }
    var glb: String { rawValue }
    var skin: String { rawValue + "Skin" }
    var idleLabel: String { "Idle" }

    var emoji: String {
        switch self {
        case .dino: return "🦕"
        case .frog: return "🐸"
        case .kitten: return "🐱"
        case .puppy: return "🐶"
        case .hamster: return "🐹"
        case .teddybear: return "🧸"
        }
    }
}

// Owns the C-side renderer for the panel's lifetime. Clip selection
// lives here so the buttons and the C clip state share one owner; the
// C side starts on Idle and didSet keeps the two in step after that.

final class DinoEngine: ObservableObject {

    private(set) var handle: OpaquePointer?
    private var skin: MTLTexture?   // kept alive for the C renderer
    let clipNames: [String]
    // Selecting a clip resumes playback (a drag pauses it).
    @Published var clip: Int {
        didSet {
            if let handle {
                dino_set_clip(handle, Int32(clip))
                dino_set_paused(handle, 0)
            }
        }
    }

    func orbit(_ dyaw: Float, _ dpitch: Float) {
        if let handle {
            dino_set_paused(handle, 1)
            dino_orbit(handle, dyaw, dpitch)
        }
    }

    func zoom(_ factor: Float) {
        if let handle { dino_zoom(handle, factor) }
    }

    func logView() { if let handle { dino_log_view(handle) } }

    init(_ character: DinoCharacter) {
        var h: OpaquePointer? = nil
        if let glb = Bundle.main.path(forResource: character.glb,
                                      ofType: "glb"),
           let lib = Bundle.main.url(forResource: "default",
                                     withExtension: "metallib")?.path {
            h = dino_create(glb, lib)
        }
        var names: [String] = []
        if let h {
            for i in 0 ..< dino_clip_count(h) {
                names.append(String(cString: dino_clip_name(h, i)))
            }
        }
        handle = h
        clipNames = names
        clip = names.firstIndex(of: "Idle") ?? 0
        loadSkin(character.skin)
    }

    // The single skin texture (UV layout matches the mesh's TEXCOORD_0).
    // glTF places (0,0) at the top-left, which is MTKTextureLoader's
    // default origin, so no flip is needed.
    private func loadSkin(_ name: String) {
        if let handle, let device = MTLCreateSystemDefaultDevice(),
           let url = Bundle.main.url(forResource: name,
                                     withExtension: "png") {
            let loader = MTKTextureLoader(device: device)
            let options: [MTKTextureLoader.Option: Any] = [
                .SRGB: false, .generateMipmaps: false]
            if let tex = try? loader.newTexture(URL: url,
                                                options: options) {
                skin = tex
                dino_set_texture(
                    handle, Unmanaged.passUnretained(tex).toOpaque())
            }
        }
    }

    deinit { if let handle { dino_destroy(handle) } }

}

private final class MetalLayerView: PlatformView {

    var onResize: ((Double, Double) -> Void)?

    #if os(macOS)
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
    #else
    override class var layerClass: AnyClass { CAMetalLayer.self }

    override func layoutSubviews() {
        super.layoutSubviews()
        pushSize()
    }
    #endif

    var metalLayer: CAMetalLayer? { layer as? CAMetalLayer }

    func pushSize() {
        let scale = pixelScale()
        onResize?(Double(bounds.width * scale),
                  Double(bounds.height * scale))
    }

    private func pixelScale() -> CGFloat {
        #if os(macOS)
        return window?.backingScaleFactor ?? 2
        #else
        return window?.screen.scale ?? 2
        #endif
    }

}

// The display link retains its target; stop() breaks the cycle when
// the representable is dismantled.

private final class DinoCoordinator: NSObject {

    let engine: DinoEngine
    private var link: CADisplayLink?
    private var lastTime: CFTimeInterval = 0

    init(engine: DinoEngine) { self.engine = engine }

    func start(_ view: MetalLayerView) {
        if link == nil, let layer = view.metalLayer,
           let handle = engine.handle {
            layer.isOpaque = false
            dino_attach_layer(
                handle, Unmanaged.passUnretained(layer).toOpaque())
            view.pushSize()
            let made = makeLink(view)
            made.add(to: .main, forMode: .common)
            link = made
        }
    }

    func stop() {
        link?.invalidate()
        link = nil
        lastTime = 0
    }

    private func makeLink(_ view: MetalLayerView) -> CADisplayLink {
        #if os(macOS)
        return view.displayLink(target: self,
                                selector: #selector(tick(_:)))
        #else
        return CADisplayLink(target: self,
                             selector: #selector(tick(_:)))
        #endif
    }

    @objc private func tick(_ sender: CADisplayLink) {
        let dt = lastTime > 0 ? sender.timestamp - lastTime : 0
        lastTime = sender.timestamp
        if !backgrounded, let handle = engine.handle {
            dino_frame(handle, dt)
        }
    }

}

private struct DinoMetalView: PlatformViewRep {

    let engine: DinoEngine

    func makeCoordinator() -> DinoCoordinator {
        DinoCoordinator(engine: engine)
    }

    #if os(macOS)
    func makeNSView(context: Context) -> MetalLayerView { makeView() }

    func updateNSView(_ view: MetalLayerView, context: Context) {
        context.coordinator.start(view)
    }

    static func dismantleNSView(_ view: MetalLayerView,
                                coordinator: DinoCoordinator) {
        coordinator.stop()
    }
    #else
    func makeUIView(context: Context) -> MetalLayerView { makeView() }

    func updateUIView(_ view: MetalLayerView, context: Context) {
        context.coordinator.start(view)
    }

    static func dismantleUIView(_ view: MetalLayerView,
                                coordinator: DinoCoordinator) {
        coordinator.stop()
    }
    #endif

    private func makeView() -> MetalLayerView {
        let view = MetalLayerView()
        view.onResize = { [weak engine] width, height in
            if let handle = engine?.handle {
                dino_resize(handle, width, height)
            }
        }
        return view
    }

}

struct DinoPanel: View {

    @Binding var isPresented: Bool
    @State private var character: DinoCharacter = .dino

    var body: some View {
        VStack(spacing: 12) {
            header
            // .id tears the pane (and its engine) down when the
            // character changes, so each GLB gets a fresh renderer.
            CharacterPane(character: character)
                .id(character)
        }
        .padding(16)
        .background(.regularMaterial,
                    in: RoundedRectangle(cornerRadius: 24))
        .padding(24)
        #if os(macOS)
        .frame(minWidth: 460, minHeight: 420)
        #endif
    }

    // Title + close on one row; the six-character picker gets its own
    // full-width row below so the segments do not overlap the title.
    private var header: some View {
        VStack(spacing: 10) {
            HStack {
                Text("\(character.emoji) \(character.rawValue)")
                    .font(.headline)
                Spacer()
                Button { isPresented = false } label: {
                    Image(systemName: "xmark.circle.fill").font(.title2)
                }
                .buttonStyle(.plain)
                .keyboardShortcut(.cancelAction)
                .help("Close")
            }
            Picker("", selection: $character) {
                ForEach(DinoCharacter.allCases) { c in
                    Text(c.emoji).tag(c)
                }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
        }
    }

}

private struct CharacterPane: View {

    let character: DinoCharacter
    @StateObject private var engine: DinoEngine
    @State private var lastDrag: CGSize = .zero
    @State private var lastMag: CGFloat = 1.0

    init(character: DinoCharacter) {
        self.character = character
        _engine = StateObject(
            wrappedValue: DinoEngine(character))
    }

    // Drag turns the character (about a tenth of a degree per point);
    // pinch zooms, damped so it is not twitchy and bounded in the C side.
    private var orbitGesture: some Gesture {
        DragGesture(minimumDistance: 2)
            .onChanged { value in
                let dx = Float(value.translation.width - lastDrag.width)
                let dy = Float(value.translation.height - lastDrag.height)
                lastDrag = value.translation
                engine.orbit(dx * 0.008, dy * 0.008)
            }
            .onEnded { _ in
                lastDrag = .zero
                engine.logView()
            }
    }

    private var zoomGesture: some Gesture {
        MagnificationGesture()
            .onChanged { scale in
                let raw = scale / lastMag
                lastMag = scale
                engine.zoom(Float(pow(raw, 0.55)))
            }
            .onEnded { _ in
                lastMag = 1.0
                engine.logView()
            }
    }

    var body: some View {
        VStack(spacing: 12) {
            if engine.handle != nil {
                DinoMetalView(engine: engine)
                    .frame(minHeight: 260)
                    .contentShape(Rectangle())
                    .gesture(orbitGesture)
                    .simultaneousGesture(zoomGesture)
                buttons
            } else {
                Text("The \(character.rawValue) could not be loaded.")
                    .foregroundStyle(.secondary)
                    .frame(minHeight: 260)
            }
        }
    }

    private var buttons: some View {
        HStack(spacing: 8) {
            ForEach(Array(engine.clipNames.enumerated()),
                    id: \.offset) { index, name in
                Button(label(name)) {
                    haptic()
                    engine.clip = index
                }
                .buttonStyle(.bordered)
                .tint(engine.clip == index ? .green : .secondary)
            }
        }
        .font(.callout.weight(.medium))
    }

    private func label(_ name: String) -> String {
        name == "Idle" ? character.idleLabel : name
    }

}
