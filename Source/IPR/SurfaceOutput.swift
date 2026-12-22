//
//  Created by ktiays on 2026/1/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import CoreVideo
import IPRPlatform

open class SurfaceOutput: NSObject, IPR.RenderOutput {

    open var redrawAction: ((IOSurfaceRef) -> Void)?

    private var currentSurface: IOSurfaceRef?

    private let texturePixelFormat: MTLPixelFormat = .bgra8Unorm

    private var surfaces: [IOSurfaceRef?] = [nil, nil, nil]
    private var surfaceTextures: [(any MTLTexture)?] = [nil, nil, nil]
    private var currentBufferIndex: Int = 0
    private var cachedSurfaceSize: (width: Int, height: Int)?

    public func render(in renderContext: IPR.RenderContext, actions drawingActions: (any MTLTexture) -> Void) {
        // The renderer decides the integral pixel size; surface, cache key and texture all use it.
        let drawableSize = renderContext.drawableSize
        let pixelWidth = Int(drawableSize.width)
        let pixelHeight = Int(drawableSize.height)

        guard pixelWidth > 0 && pixelHeight > 0 else {
            return
        }

        if cachedSurfaceSize?.width != pixelWidth || cachedSurfaceSize?.height != pixelHeight {
            surfaces = [nil, nil, nil]
            surfaceTextures = [nil, nil, nil]
            cachedSurfaceSize = (pixelWidth, pixelHeight)
        }

        let index = currentBufferIndex

        if surfaces[index] == nil {
            surfaces[index] = makeSurface(width: pixelWidth, height: pixelHeight)
        }
        guard let surface = surfaces[index] else {
            return
        }

        if surfaceTextures[index] == nil {
            surfaceTextures[index] = makeTexture(from: surface, width: pixelWidth, height: pixelHeight, in: renderContext)
        }
        guard let texture = surfaceTextures[index] else {
            return
        }

        drawingActions(texture)
        currentSurface = surface
        redrawAction?(surface)

        currentBufferIndex = (currentBufferIndex + 1) % 3
    }

    private func makeSurface(width: Int, height: Int) -> IOSurfaceRef? {
        let bytesPerPixel = 4
        let bytesPerRow = ((width * bytesPerPixel + 15) / 16) * 16

        let surfaceProperties: [String: Any] = [
            kIOSurfaceWidth as String: width,
            kIOSurfaceHeight as String: height,
            kIOSurfaceBytesPerElement as String: bytesPerPixel,
            kIOSurfaceBytesPerRow as String: bytesPerRow,
            kIOSurfacePixelFormat as String: kCVPixelFormatType_32BGRA,
        ]

        return IOSurfaceCreate(surfaceProperties as CFDictionary)
    }

    private func makeTexture(from surface: IOSurfaceRef, width: Int, height: Int, in context: IPR.RenderContext) -> (any MTLTexture)? {
        let textureDescriptor = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: texturePixelFormat,
            width: width,
            height: height,
            mipmapped: false
        )
        textureDescriptor.usage = [.renderTarget, .shaderRead]
        return context.device.makeTexture(descriptor: textureDescriptor, iosurface: surface, plane: 0)
    }
}
