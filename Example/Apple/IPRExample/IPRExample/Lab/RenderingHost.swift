//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import CoreVideo
import IPR

final class ReadbackOutput: NSObject, RenderOutput {
    var sampleable = true
    private(set) var texture: (any MTLTexture)?
    private(set) var frameCount = 0
    private(set) var durationMS: Double = 0
    private(set) var pixels = Data()
    var present: ((IOSurfaceRef) -> Void)?
    var completed: (() -> Void)?
    private var surfaces: [IOSurfaceRef] = []
    private var surfaceIndex = 0

    func render(in context: RenderContext, actions: (any MTLTexture) -> Void) {
        let start = CACurrentMediaTime()
        let width = Int(context.drawableSize.width)
        let height = Int(context.drawableSize.height)
        guard width > 0, height > 0 else { return }
        let usage: MTLTextureUsage = sampleable ? [.renderTarget, .shaderRead] : [.renderTarget]
        if texture?.width != width || texture?.height != height || texture?.usage != usage {
            let descriptor = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: width, height: height, mipmapped: false)
            descriptor.usage = usage
            descriptor.storageMode = context.device.hasUnifiedMemory ? .shared : .managed
            texture = context.device.makeTexture(descriptor: descriptor)
            surfaces = []
            surfaceIndex = 0
        }
        guard let texture else { return }
        actions(texture)  // IPR completes the command buffer before this returns.
        if texture.storageMode == .managed {
            guard let command = context.commandQueue?.makeCommandBuffer(), let blit = command.makeBlitCommandEncoder() else { return }
            blit.synchronize(resource: texture)
            blit.endEncoding()
            command.commit()
            command.waitUntilCompleted()
        }
        pixels = Data(count: width * height * 4)
        pixels.withUnsafeMutableBytes { buffer in
            texture.getBytes(buffer.baseAddress!, bytesPerRow: width * 4, from: MTLRegionMake2D(0, 0, width, height), mipmapLevel: 0)
        }
        frameCount += 1
        // Present the read-back bytes with the same untagged IOSurface convention as SurfaceOutput.
        // A CGImage would introduce a separate color-management path and spoil visual comparisons.
        if let present {
            if surfaces.isEmpty {
                let properties: [String: Any] = [
                    kIOSurfaceWidth as String: width, kIOSurfaceHeight as String: height,
                    kIOSurfaceBytesPerElement as String: 4, kIOSurfaceBytesPerRow as String: ((width * 4 + 15) / 16) * 16,
                    kIOSurfacePixelFormat as String: kCVPixelFormatType_32BGRA,
                ]
                surfaces = (0..<3).compactMap { _ in IOSurfaceCreate(properties as CFDictionary) }
            }
            if !surfaces.isEmpty {
                let surface = surfaces[surfaceIndex % surfaces.count]
                if IOSurfaceLock(surface, [], nil) == 0 {
                    do {
                        let destination = IOSurfaceGetBaseAddress(surface)
                        let rowBytes = IOSurfaceGetBytesPerRow(surface)
                        pixels.withUnsafeBytes { source in
                            for y in 0..<height { memcpy(destination.advanced(by: y * rowBytes), source.baseAddress!.advanced(by: y * width * 4), width * 4) }
                        }
                    }
                    IOSurfaceUnlock(surface, [], nil)
                    present(surface)
                    surfaceIndex += 1
                }
            }
        }
        durationMS = (CACurrentMediaTime() - start) * 1000
        completed?()
    }

    func pixel(x: Int, y: Int) -> SIMD4<Float>? {
        guard let texture, x >= 0, y >= 0, x < texture.width, y < texture.height,
            pixels.count >= texture.width * texture.height * 4
        else { return nil }
        let offset = (y * texture.width + x) * 4
        return SIMD4(Float(pixels[offset + 2]), Float(pixels[offset + 1]), Float(pixels[offset]), Float(pixels[offset + 3])) / 255
    }
}

@MainActor final class DiagnosticHost: NSView {
    let mouseInput = CanvasMouseInput()
    let renderer: LayerRenderer
    let output = ReadbackOutput()
    var tracksViewSize = true
    var resized: ((CGSize) -> Void)?
    var scaleChanged: ((CGFloat) -> Void)?
    var scaleOverride: CGFloat? { didSet { updateScale() } }
    override var isFlipped: Bool { true }

    init(root: IPR.Layer, device: any MTLDevice) {
        renderer = LayerRenderer(device: device)
        // The readback output copies pixels right after each frame.
        renderer.waitsForCompletion = true
        super.init(frame: .zero)
        wantsLayer = true
        layer?.contentsGravity = .resize
        renderer.layer = root
        renderer.output = output
        output.present = { [weak self] surface in
            MainActor.assumeIsolated {
                CATransaction.begin()
                CATransaction.setDisableActions(true)
                self?.layer?.contents = surface
                CATransaction.commit()
            }
        }
    }
    required init?(coder: NSCoder) { fatalError("Use init(root:device:)") }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override func mouseDown(with event: NSEvent) { mouseInput.down(event, in: self) }
    override func mouseDragged(with event: NSEvent) { mouseInput.moved(event, in: self) }
    override func mouseUp(with event: NSEvent) { mouseInput.up() }
    override func viewWillMove(toWindow newWindow: NSWindow?) {
        if newWindow == nil { mouseInput.up() }
        super.viewWillMove(toWindow: newWindow)
    }
    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        updateScale()
    }
    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        updateScale()
    }
    private func updateScale() {
        renderer.renderScale = scaleOverride ?? window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 1
        scaleChanged?(renderer.renderScale)
    }
    override func layout() {
        super.layout()
        if tracksViewSize, bounds.width > 0, bounds.height > 0, renderer.layer?.bounds.size != bounds.size {
            renderer.layer?.bounds.size = bounds.size
            resized?(bounds.size)
        }
        renderer.renderIfNeeded()
    }
    func stop() {
        mouseInput.up()
        mouseInput.interaction = nil
        mouseInput.root = nil
        output.present = nil
        output.completed = nil
        resized = nil
        scaleChanged = nil
        renderer.layer = nil
        renderer.output = nil
        layer?.contents = nil
    }
}

@MainActor final class LabHostView: HostView {
    let mouseInput = CanvasMouseInput()
    var resized: ((CGSize) -> Void)?
    var scaleChanged: ((CGFloat) -> Void)?
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override func mouseDown(with event: NSEvent) { mouseInput.down(event, in: self) }
    override func mouseDragged(with event: NSEvent) { mouseInput.moved(event, in: self) }
    override func mouseUp(with event: NSEvent) { mouseInput.up() }
    override func viewWillMove(toWindow newWindow: NSWindow?) {
        if newWindow == nil { mouseInput.up() }
        super.viewWillMove(toWindow: newWindow)
    }
    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        scaleChanged?(overrideRenderScale ?? window?.backingScaleFactor ?? 1)
    }
    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        scaleChanged?(overrideRenderScale ?? window?.backingScaleFactor ?? 1)
    }
    override func layout() {
        super.layout()
        resized?(bounds.size)
    }
}

/// NSView display links track the current screen and are invalidated on navigation.
@MainActor final class AnimationDriver: NSObject {
    private var displayLink: CADisplayLink?
    private var lastTime: CFTimeInterval = 0
    var tick: ((Double) -> Void)?
    var isRunning: Bool { displayLink != nil }
    func start(in view: NSView) {
        stop()
        lastTime = 0
        let link = view.displayLink(target: self, selector: #selector(frame(_:)))
        link.add(to: .main, forMode: .common)
        displayLink = link
    }
    func stop() {
        displayLink?.invalidate()
        displayLink = nil
        lastTime = 0
    }
    @objc private func frame(_ link: CADisplayLink) {
        let delta = lastTime == 0 ? 1.0 / 60.0 : min(0.1, max(0, link.timestamp - lastTime))
        lastTime = link.timestamp
        tick?(delta)
    }
}
