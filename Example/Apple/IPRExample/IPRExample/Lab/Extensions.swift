//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import Foundation
import IPR
import Metal

/// A public-protocol example. All atlas texels, including fractional padding, are initialized.
final class ProceduralContent: NSObject, LayerContent {
    var logicalSize = CGSize(width: 240, height: 160)
    var rasterSize = CGSize(width: 128, height: 96)
    var color = SIMD4<Float>(0.15, 0.65, 0.95, 1)
    var gradient = false
    var highPrecision = false
    var useStandalone = false
    var fails = false
    private(set) var generationCount = 0
    private(set) var standaloneCount = 0
    private var standalone: (any MTLTexture)?
    var requiresHighPrecisionTexture: Bool { highPrecision }

    func changed() {
        standalone = nil
        NotificationCenter.default.post(name: .IPRLayerContentDidChange, object: self)
    }

    func contentSize(forRenderScale scale: CGFloat) -> CGSize {
        CGSize(width: logicalSize.width * scale, height: logicalSize.height * scale)
    }

    func rasterSize(forRenderScale scale: CGFloat) -> CGSize { rasterSize }

    func renderContent(to texture: any MTLTexture, atlasRect: CGRect, in context: RenderContext) -> Bool {
        generationCount += 1
        guard !fails else { return false }
        return write(texture, rect: atlasRect, context: context)
    }

    private func write(_ texture: any MTLTexture, rect: CGRect, context: RenderContext) -> Bool {
        guard let command = context.currentCommandBuffer else { return false }
        let width = Int(rect.width)
        let height = Int(rect.height)
        let high = texture.pixelFormat == .rgba16Unorm
        let bpp = high ? 8 : 4
        let stride = ((width * bpp + 255) / 256) * 256
        var bytes = [UInt8](repeating: 0, count: stride * height)
        for y in 0..<height {
            for x in 0..<width {
                let shade: Float = gradient ? Float(x) / Float(max(width - 1, 1)) : 1
                let c = SIMD4<Float>(color.x * shade * color.w, color.y * shade * color.w, color.z * shade * color.w, color.w)
                let components = texture.pixelFormat == .bgra8Unorm ? [c.z, c.y, c.x, c.w] : [c.x, c.y, c.z, c.w]
                for k in 0..<4 {
                    let value = max(0, min(1, components[k]))
                    let offset = y * stride + x * bpp + k * (high ? 2 : 1)
                    if high {
                        let v = UInt16((value * 65535).rounded())
                        bytes[offset] = UInt8(v & 255)
                        bytes[offset + 1] = UInt8(v >> 8)
                    } else {
                        bytes[offset] = UInt8((value * 255).rounded())
                    }
                }
            }
        }
        guard let buffer = context.device.makeBuffer(bytes: bytes, length: bytes.count),
            let blit = command.makeBlitCommandEncoder()
        else { return false }
        blit.copy(
            from: buffer,
            sourceOffset: 0,
            sourceBytesPerRow: stride,
            sourceBytesPerImage: stride * height,
            sourceSize: MTLSize(width: width, height: height, depth: 1),
            to: texture,
            destinationSlice: 0,
            destinationLevel: 0,
            destinationOrigin: MTLOrigin(x: Int(rect.minX), y: Int(rect.minY), z: 0)
        )
        blit.endEncoding()
        return true
    }

    func standaloneTexture(forTargetPixelSize size: CGSize, in context: RenderContext) -> (any MTLTexture)? {
        guard useStandalone, !fails, size.width < rasterSize.width * 0.5 else { return nil }
        if let standalone, standalone.device === context.device { return standalone }
        let descriptor = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: highPrecision ? .rgba16Unorm : .bgra8Unorm,
            width: Int(rasterSize.width),
            height: Int(rasterSize.height),
            mipmapped: true
        )
        descriptor.usage = [.shaderRead, .renderTarget]
        guard let texture = context.device.makeTexture(descriptor: descriptor),
            write(texture, rect: CGRect(origin: .zero, size: rasterSize), context: context)
        else { return nil }
        guard let blit = context.currentCommandBuffer?.makeBlitCommandEncoder() else { return nil }
        blit.generateMipmaps(for: texture)
        blit.endEncoding()
        standalone = texture
        standaloneCount += 1
        return texture
    }
}

/// A real texture-to-texture filter with optional descendant color input.
final class TintFilter: NSObject, Filter {
    var tint = SIMD4<Float>(1, 0.65, 0.35, 1) { didSet { changed() } }
    var sources: [IPR.Layer] = []
    var fails = false
    private(set) var applicationCount = 0
    var didApply: (() -> Void)?
    private(set) var lastSourcePresent = false
    private var pipeline: (any MTLComputePipelineState)?
    func changed() { NotificationCenter.default.post(name: .IPRFilterDidChange, object: self) }
    func sourceLayers() -> [IPR.Layer] { sources }

    func apply(with inputs: FilterInputs, context: RenderContext) -> FilterOutput? {
        applicationCount += 1
        defer { didApply?() }
        guard !fails else { return nil }
        if pipeline == nil {
            do {
                let library = try context.device.makeDefaultLibrary(bundle: Bundle(for: TintFilter.self))
                guard let function = library.makeFunction(name: "labTint") else { return nil }
                pipeline = try context.device.makeComputePipelineState(function: function)
            } catch {
                NSLog("Example tint pipeline: %@", error.localizedDescription)
                return nil
            }
        }
        let descriptor = TextureDescriptor(pixelFormat: .bgra8Unorm)
        descriptor.usage = [.shaderRead, .shaderWrite, .renderTarget]
        guard let pipeline,
            let output = context.acquireDrawableSizeTexture(with: descriptor),
            let encoder = context.currentCommandBuffer?.makeComputeCommandEncoder()
        else { return nil }
        let input = inputs.result
        let source = sources.first.flatMap { inputs.source(for: $0) }
        lastSourcePresent = source != nil
        func vector(_ r: CGRect) -> SIMD4<Float> { SIMD4(Float(r.minX), Float(r.minY), Float(r.width), Float(r.height)) }
        var params = [
            vector(input.frame), vector(input.atlasRect), vector(input.sampleRect),
            vector(source?.frame ?? .zero), vector(source?.atlasRect ?? .zero), vector(source?.sampleRect ?? .zero), tint,
            SIMD4(Float(context.renderScale), Float(context.drawableSize.width), Float(context.drawableSize.height), source == nil ? 0 : 1),
            SIMD4(Float(input.opacity), Float(source?.opacity ?? 1), 0, 0),
        ]
        encoder.setComputePipelineState(pipeline)
        encoder.setTexture(input.texture, index: 0)
        encoder.setTexture(source?.texture ?? input.texture, index: 1)
        encoder.setTexture(output, index: 2)
        encoder.setBytes(&params, length: params.count * MemoryLayout<SIMD4<Float>>.stride, index: 0)
        encoder.dispatchThreads(
            MTLSize(width: Int(context.drawableSize.width), height: Int(context.drawableSize.height), depth: 1),
            threadsPerThreadgroup: MTLSize(width: 8, height: 8, depth: 1)
        )
        encoder.endEncoding()
        return FilterOutput(texture: output, encoding: ContentEncoding.color())
    }
}
