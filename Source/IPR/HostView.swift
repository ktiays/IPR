//
//  Created by ktiays on 2026/1/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import Metal

#if os(iOS)
import UIKit

public typealias PlatformView = UIView
#elseif os(macOS)
import AppKit

public typealias PlatformView = NSView
#endif

open class HostView: PlatformView {

    private let renderer: LayerRenderer

    public let iprLayer: IPR.Layer

    open var overrideRenderScale: CGFloat? {
        didSet {
            updateLayerScale()
        }
    }

    public required init(layer: IPR.Layer) {
        guard let device = MTLCreateSystemDefaultDevice() else {
            preconditionFailure("HostView requires a Metal-capable GPU device.")
        }
        self.renderer = LayerRenderer(device: device)
        self.iprLayer = layer
        super.init(frame: .zero)

        #if os(macOS)
        wantsLayer = true
        #endif

        let renderOutput = SurfaceOutput()
        renderer.layer = layer
        renderer.output = renderOutput
        renderOutput.redrawAction = { [weak self] surface in
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            #if os(iOS)
            self?.layer.contents = surface
            #elseif os(macOS)
            self?.layer?.contents = surface
            #endif
            CATransaction.commit()
        }
    }

    public required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    #if os(iOS)
    open override func didMoveToWindow() {
        super.didMoveToWindow()

        updateLayerScale()
    }

    open override func layoutSubviews() {
        super.layoutSubviews()

        iprLayer.frame = bounds
        renderer.renderIfNeeded()   // keep the rendered output aligned with the new layout bounds
    }
    #elseif os(macOS)
    open override var isFlipped: Bool { true }

    open override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()

        updateLayerScale()
    }

    open override func layout() {
        super.layout()

        iprLayer.frame = bounds
        renderer.renderIfNeeded()   // keep the rendered output aligned with the new layout bounds
    }

    open override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()

        updateLayerScale()
    }
    #endif

    private func updateLayerScale() {
        #if os(iOS)
        let scale = overrideRenderScale ?? (window?.contentScaleFactor ?? 1.0)
        #elseif os(macOS)
        let scale = overrideRenderScale ?? (window?.screen?.backingScaleFactor ?? 1.0)
        #endif
        renderer.renderScale = scale
    }
}
