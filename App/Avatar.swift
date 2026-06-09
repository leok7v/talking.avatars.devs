import SwiftUI
import QuartzCore
import MetalKit
import RealityKit

// The avatar renderer is character-agnostic; the character is the asset
// set: <Name>.glb + <Name>Skin.png (Metal path) and <Name>_<Clip>.usdz
// (RealityKit path; it plays one animation per USDZ, so each clip ships
// as its own file swapped under a stable root).

enum AvatarStyle: String, CaseIterable, Identifiable {
    case still, glb, usdz, video
    var id: String { rawValue }
}

let avatarStyleKey = "avatarStyle"

final class AvatarEngine: ObservableObject {

    private(set) var handle: OpaquePointer?
    private var skin: MTLTexture?
    let clipNames: [String]

    @Published var clip: Int {
        didSet {
            if let handle {
                avatar_set_clip(handle, Int32(clip))
                avatar_set_paused(handle, 0)
            }
        }
    }

    init(character: String = "Frog") {
        var h: OpaquePointer? = nil
        if let glb = Bundle.main.path(forResource: character, ofType: "glb"),
           let lib = Bundle.main.url(forResource: "default",
                                     withExtension: "metallib")?.path {
            h = avatar_create(glb, lib)
        }
        var names: [String] = []
        if let h {
            for i in 0 ..< avatar_clip_count(h) {
                names.append(String(cString: avatar_clip_name(h, i)))
            }
        }
        handle = h
        clipNames = names
        clip = names.firstIndex(of: "Idle") ?? 0
        loadSkin(character)
    }

    deinit { if let handle { avatar_destroy(handle) } }

    func attachLayer(_ layer: CAMetalLayer) {
        if let handle {
            avatar_attach_layer(handle,
                                Unmanaged.passUnretained(layer).toOpaque())
        }
    }

    func orbit(_ dyaw: Float, _ dpitch: Float) {
        if let handle {
            avatar_set_paused(handle, 1)
            avatar_orbit(handle, dyaw, dpitch)
        }
    }

    func zoom(_ factor: Float) {
        if let handle { avatar_zoom(handle, factor) }
    }

    func logView() { if let handle { avatar_log_view(handle) } }

    func speaking(_ on: Bool) {
        if let i = clipNames.firstIndex(of: on ? "Talk" : "Idle"),
           i != clip {
            clip = i
        }
    }

    private func loadSkin(_ character: String) {
        if let handle, let device = MTLCreateSystemDefaultDevice(),
           let url = Bundle.main.url(forResource: "\(character)Skin",
                                     withExtension: "png") {
            let loader = MTKTextureLoader(device: device)
            let options: [MTKTextureLoader.Option: Any] =
                [.SRGB: false, .generateMipmaps: false]
            if let tex = try? loader.newTexture(URL: url, options: options) {
                skin = tex
                avatar_set_texture(
                    handle, Unmanaged.passUnretained(tex).toOpaque())
            }
        }
    }

}

final class AvatarCoordinator: NSObject {

    let engine: AvatarEngine
    private var link: CADisplayLink?
    private var lastTime: CFTimeInterval = 0

    init(engine: AvatarEngine) { self.engine = engine }

    func start(_ view: AvatarMetalView) {
        if link == nil, let layer = view.metalLayer, engine.handle != nil {
            layer.isOpaque = false
            engine.attachLayer(layer)
            view.pushSize()
            let made = view.makeLink(target: self,
                                     selector: #selector(tick(_:)))
            made.add(to: .main, forMode: .common)
            link = made
        }
    }

    func stop() {
        link?.invalidate()
        link = nil
        lastTime = 0
    }

    @objc private func tick(_ sender: CADisplayLink) {
        let dt = lastTime > 0 ? sender.timestamp - lastTime : 0
        lastTime = sender.timestamp
        if let handle = engine.handle { avatar_frame(handle, dt) }
    }

}

extension AvatarMetalView {

    static func make(_ engine: AvatarEngine) -> AvatarMetalView {
        let view = AvatarMetalView()
        view.onResize = { [weak engine] width, height in
            if let handle = engine?.handle {
                avatar_resize(handle, width, height)
            }
        }
        return view
    }

}

// Idle is the croak loop with a slow ambient left-right rock; Talk only
// while the frog speaks; a tap hops once, tilted a bit nose-down at 3/4
// size, then settles back. root -> jumpNode (tap bounce) -> rockNode
// (ambient rock) -> the active clip entity.

@MainActor
final class AvatarUSDZ: ObservableObject {

    static let clips = ["Blink", "Croak", "Hop", "Idle", "Talk"]
    static let idleClip  = clips.firstIndex(of: "Croak") ?? 0
    static let talkClip  = clips.firstIndex(of: "Talk") ?? 0
    static let hopClip   = clips.firstIndex(of: "Hop") ?? 0
    static let blinkClip = clips.firstIndex(of: "Blink") ?? 0

    @Published var clip: Int = AvatarUSDZ.idleClip
    @Published var loadFailed = false
    let root = Entity()
    private let jumpNode = Entity()
    private let rockNode = Entity()
    private let character: String
    private var cache: [Int: Entity] = [:]
    private var referenceExtent: Float?
    private var rocking: Task<Void, Never>?
    private var jumping = false
    private var speakingNow = false
    private var fidget = false
    private var fidgeting: Task<Void, Never>?

    init(character: String = "Frog") {
        self.character = character
        root.addChild(jumpNode)
        jumpNode.addChild(rockNode)
    }

    deinit {
        rocking?.cancel()
        fidgeting?.cancel()
    }

    func start() async {
        await show(Self.idleClip)
        if rocking == nil {
            rocking = Task { [weak self] in
                while !Task.isCancelled, let self {
                    await self.rock(1)
                    await self.rock(-1)
                }
            }
        }
    }

    private func rock(_ direction: Float) async {
        var tilted = Transform()
        tilted.rotation = simd_quatf(angle: 0.05 * direction,
                                     axis: [0, 0, 1])
        rockNode.move(to: tilted, relativeTo: jumpNode, duration: 2.8,
                      timingFunction: .easeInOut)
        try? await Task.sleep(for: .seconds(2.8))
    }

    private func entity(for index: Int) async -> Entity? {
        if cache[index] == nil {
            let name = "\(character)_\(Self.clips[index])"
            if let url = Bundle.main.url(forResource: name,
                                         withExtension: "usdz"),
               let entity = try? await Entity(contentsOf: url) {
                normalize(entity)
                cache[index] = entity
            } else {
                loadFailed = true
            }
        }
        return cache[index]
    }

    // Per-clip USDZ bounds can differ; every clip is scaled to the first
    // loaded clip's extent so swapping clips never changes the frog's
    // apparent size.
    private func normalize(_ entity: Entity) {
        let e = entity.visualBounds(relativeTo: nil).extents
        let extent = max(e.x, max(e.y, e.z))
        if extent > 0 {
            if let reference = referenceExtent {
                entity.scale *= SIMD3(repeating: reference / extent)
            } else {
                referenceExtent = extent
            }
        }
    }

    func show(_ index: Int) async {
        clip = index
        if let entity = await entity(for: index) {
            rockNode.children.removeAll()
            rockNode.addChild(entity)
            if let anim = entity.availableAnimations.first {
                entity.playAnimation(anim.repeat(),
                                     transitionDuration: 0.2)
            }
        }
    }

    func speaking(_ on: Bool) async {
        speakingNow = on
        if on {
            if clip != Self.talkClip { await show(Self.talkClip) }
        } else if !fidget, clip != Self.idleClip {
            await show(Self.idleClip)
        }
    }

    // While the brain downloads the frog fidgets - hop, blink, croak in
    // a loop; narration (Talk) and the tap hop take priority.
    func setFidget(_ on: Bool) {
        fidget = on
        if !on {
            fidgeting?.cancel()
            fidgeting = nil
            if !speakingNow {
                Task { await self.show(Self.idleClip) }
            }
        } else if fidgeting == nil {
            fidgeting = Task { [weak self] in
                await self?.fidgetLoop()
            }
        }
    }

    private func fidgetLoop() async {
        let cycle = [Self.hopClip, Self.blinkClip, Self.idleClip]
        var i = 0
        while !Task.isCancelled && fidget {
            if speakingNow || jumping {
                try? await Task.sleep(for: .milliseconds(300))
            } else {
                await playOnce(cycle[i])
                i = (i + 1) % cycle.count
            }
        }
    }

    func jump() async {
        if !jumping {
            jumping = true
            var crouch = Transform()
            crouch.scale = [0.75, 0.75, 0.75]
            crouch.rotation = simd_quatf(angle: 0.30, axis: [1, 0, 0])
            jumpNode.move(to: crouch, relativeTo: root, duration: 0.22,
                          timingFunction: .easeOut)
            await playOnce(Self.hopClip)
            jumpNode.move(to: Transform(), relativeTo: root,
                          duration: 0.45, timingFunction: .easeInOut)
            if clip == Self.hopClip { await show(Self.idleClip) }
            jumping = false
        }
    }

    private func playOnce(_ index: Int) async {
        clip = index
        if let entity = await entity(for: index) {
            rockNode.children.removeAll()
            rockNode.addChild(entity)
            if let anim = entity.availableAnimations.first {
                let controller = entity.playAnimation(
                    anim, transitionDuration: 0.15)
                var waited = 0.0
                while !controller.isComplete && waited < 4.0 {
                    try? await Task.sleep(for: .milliseconds(100))
                    waited += 0.1
                }
            }
        }
    }

}

struct AvatarUSDZView: View {

    @ObservedObject var model: AvatarUSDZ
    var interactive = false

    var body: some View {
        RealityView { content in
            content.camera = .virtual
            let sun = Entity()
            sun.components.set(DirectionalLightComponent(
                color: .white, intensity: 2200))
            sun.look(at: [0, -0.5, -1], from: [0.5, 1.0, 1.6],
                     relativeTo: nil)
            content.add(sun)
            let fill = Entity()
            fill.components.set(DirectionalLightComponent(
                color: .white, intensity: 900))
            fill.look(at: [0, 0, 1], from: [-0.6, 0.2, -1.2],
                      relativeTo: nil)
            content.add(fill)
            // The idle pose Leo hand-found in the debug orbit
            // (az=-27.5 el=34.8 dist=2.2): turned ~27 deg, seen from
            // ~35 deg above, sized to sit calmly in the face circle.
            model.root.position = [0, -0.10, 0]
            model.root.scale = [0.68, 0.68, 0.68]
            model.root.orientation =
                simd_quatf(angle: 0.607, axis: [1, 0, 0]) *
                simd_quatf(angle: 0.480, axis: [0, 1, 0])
            content.add(model.root)
        }
        .realityViewCameraControls(interactive ? .orbit : .none)
        .task { await model.start() }
    }

}

// The main-view faces: render-only (hit-testing off so taps still
// toggle the frog), clip driven by the speaking flag.

struct AvatarGLBFace: View {

    let speaking: Bool
    @StateObject private var engine = AvatarEngine()

    var body: some View {
        ZStack {
            if engine.handle != nil {
                AvatarGLB(engine: engine)
            } else {
                Image("Froggy").resizable().scaledToFit()
                    .frame(width: 120, height: 120)
            }
        }
        .allowsHitTesting(false)
        .onChange(of: speaking) { _, on in engine.speaking(on) }
    }

}

struct AvatarUSDZFace: View {

    let speaking: Bool
    var jump = 0
    var busy = false
    @StateObject private var model = AvatarUSDZ()

    var body: some View {
        AvatarUSDZView(model: model)
            .allowsHitTesting(false)
            .onChange(of: speaking) { _, on in
                Task { await model.speaking(on) }
            }
            .onChange(of: jump) { _, _ in
                Task { await model.jump() }
            }
            .onChange(of: busy) { _, on in model.setFidget(on) }
            .task { if busy { model.setFidget(true) } }
    }

}

// Debug-overlay panel: style switch + per-style interactive preview
// (orbit/zoom + clip buttons) for tuning a pose or auditioning clips.

struct AvatarDebugPanel: View {

    @AppStorage(avatarStyleKey) private var styleRaw =
        AvatarStyle.video.rawValue

    private var style: AvatarStyle {
        AvatarStyle(rawValue: styleRaw) ?? .still
    }

    var body: some View {
        VStack(spacing: 10) {
            Picker("Avatar", selection: $styleRaw) {
                Text("Still").tag(AvatarStyle.still.rawValue)
                Text("GLB").tag(AvatarStyle.glb.rawValue)
                Text("USDZ").tag(AvatarStyle.usdz.rawValue)
                Text("Video").tag(AvatarStyle.video.rawValue)
            }
            .pickerStyle(.segmented)
            switch style {
                case .still:
                ZStack {
                    if let img = platformFrogImage {
                        img.resizable().scaledToFit()
                    } else {
                        Image("Froggy").resizable().scaledToFit()
                    .frame(width: 120, height: 120)
                    }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                case .glb:
                AvatarDebugGLB()
                case .usdz:
                AvatarDebugUSDZ()
                case .video:
                AvatarDebugVideo()
            }
        }
    }

}

private struct AvatarDebugGLB: View {

    @StateObject private var engine = AvatarEngine()
    @State private var lastDrag: CGSize = .zero
    @State private var lastMag: CGFloat = 1.0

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
        VStack(spacing: 10) {
            if engine.handle != nil {
                AvatarGLB(engine: engine)
                    .contentShape(Rectangle())
                    .gesture(orbitGesture)
                    .simultaneousGesture(zoomGesture)
                clipButtons
            } else {
                Text("GLB avatar failed to load — see [ERROR] traces.")
                    .font(.caption)
                    .foregroundStyle(.red)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
    }

    private var clipButtons: some View {
        HStack(spacing: 8) {
            ForEach(Array(engine.clipNames.enumerated()),
                    id: \.offset) { index, name in
                Button(name) { engine.clip = index }
                    .buttonStyle(.bordered)
                    .tint(engine.clip == index ? .green : .secondary)
            }
        }
    }

}

private struct AvatarDebugUSDZ: View {

    @StateObject private var model = AvatarUSDZ()

    var body: some View {
        VStack(spacing: 10) {
            AvatarUSDZView(model: model, interactive: true)
            if model.loadFailed {
                Text("USDZ failed to load — check bundle resources.")
                    .font(.caption)
                    .foregroundStyle(.red)
            }
            HStack(spacing: 8) {
                ForEach(Array(AvatarUSDZ.clips.enumerated()),
                        id: \.offset) { index, name in
                    Button(name) {
                        Task { await model.show(index) }
                    }
                    .buttonStyle(.bordered)
                    .tint(model.clip == index ? .green : .secondary)
                }
            }
        }
    }

}
