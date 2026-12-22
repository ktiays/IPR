//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

extension LabPage {
    func buildExtensions() {
        background()
        let content = ProceduralContent()
        content.gradient = true
        content.highPrecision = flag("high")
        content.rasterSize = CGSize(width: value("raster"), height: 128)
        content.useStandalone = flag("standalone")
        let layer = IPR.Layer()
        layer.frame = CGRect(x: 75, y: 115, width: value("size"), height: value("size") * 0.66)
        layer.content = content
        add(layer)
        draggable(layer, "Procedural content")
        contents = [content]
        if index("demo") == 1 {
            let source = Fixtures.layer(CGRect(x: 30, y: 30, width: 105, height: 90), pattern: .artwork)
            layer.addSublayer(source)
            draggable(source, "Custom filter source")
            let tint = TintFilter()
            tint.sources = [source]
            layer.filters = [tint]
            filters = [tint]
        }
        actions["notify"] = {
            content.color = content.color.x < 0.5 ? SIMD4(1, 0.45, 0.2, 1) : SIMD4(0.15, 0.65, 0.95, 1)
            content.changed()
        }
        readout = {
            "Logical content: 240 × 160 pt\nRaster extent: \(Int(content.rasterSize.width)) × 128 px\nStorage request: \(content.highPrecision ? "RGBA16Unorm" : "BGRA8Unorm")"
        }
    }

    func outputScene(_ shared: LayerImageContent) -> (root: IPR.Layer, image: IPR.Layer, panel: IPR.Layer?) {
        let root = IPR.Layer()
        root.frame = CGRect(x: 0, y: 0, width: value("width"), height: value("height"))
        let image = IPR.Layer()
        image.frame = root.bounds
        image.content = shared
        root.addSublayer(image)
        var glassPanel: IPR.Layer?
        if flag("glass") {
            let panel = BackdropLayer()
            panel.frame = root.bounds
            let (shape, _, _) = glassShape(size: root.bounds.size, separation: 30)
            let glass = GlassBackgroundFilter()
            glass.shape = shape
            panel.addSublayer(shape)
            panel.filters = [glass]
            root.addSublayer(panel)
            glassPanel = panel
        }
        return (root, image, glassPanel)
    }

    func buildOutput() {
        let shared = LayerImageContent(cgImage: Fixtures.image(.orientation))
        let scene = outputScene(shared)
        let comparison = outputScene(shared)
        root.bounds.size = scene.root.bounds.size
        add(scene.root)
        refs["comparison"] = comparison.root
        // Each renderer owns its own layer tree; paired drag targets synchronize their geometry.
        draggable(scene.image, "Output image", companions: [comparison.image])
        if let panel = scene.panel, let other = comparison.panel {
            draggable(panel, "Output glass", rect: CGRect(x: scene.root.bounds.midX - 100, y: scene.root.bounds.midY - 65, width: 200, height: 130), companions: [other])
        }
        actions["render"] = { [weak self] in
            self?.root.setNeedsRedraw()
            self?.flush?()
        }
    }

    func buildInvalidation() {
        let content = ProceduralContent()
        content.gradient = true
        let tint = TintFilter()
        tint.tint = SIMD4(1, 1, 1, 1)
        let first = IPR.Layer()
        first.frame = CGRect(x: 50, y: 90, width: 230, height: 200)
        first.content = content
        first.filters = [tint]
        let second = IPR.Layer()
        second.frame = CGRect(x: 300, y: 180, width: 220, height: 200)
        second.content = content
        second.filters = [tint]
        add(first)
        add(second)
        draggable(first, "First shared-content layer")
        draggable(second, "Second shared-content layer")
        refs = ["first": first, "second": second]
        contents = [content]
        filters = [tint]
        actions["geometry"] = { first.position.x += first.position.x < 210 ? 40 : -40 }
        actions["content"] = {
            content.color.x = content.color.x < 0.5 ? 1 : 0.15
            content.changed()
        }
        actions["filter"] = { tint.tint = tint.tint.y > 0.7 ? SIMD4(1, 0.4, 1, 1) : SIMD4(1, 1, 1, 1) }
        actions["batch"] = {
            for i in 0..<12 {
                first.position.x = 165 + Double(i) * 2
                second.opacity = 1 - Double(i) * 0.025
            }
        }
        actions["detach"] = { [weak self] in
            first.removeFromSuperlayer()
            first.position.y += 8
            content.color.z = 0.4
            content.changed()
            self?.root.addSublayer(first)
        }
        actions["clear"] = {
            first.content = first.content == nil ? content : nil
            second.content = first.content
        }
        actions["fail"] = {
            content.fails.toggle()
            content.changed()
        }
        actions["filterFail"] = {
            tint.fails.toggle()
            tint.changed()
        }
        actions["render"] = { [weak self] in
            self?.root.setNeedsRedraw()
            self?.flush?()
        }
        readout = { "Content failure: \(content.fails)\nFilter failure: \(tint.fails)\nContent attached: \(first.content != nil)" }
    }


    func buildStress() {
        let count = [100, 500, 2000][index("count")]
        let shared = ProceduralContent()
        shared.logicalSize = CGSize(width: 12, height: 12)
        shared.rasterSize = shared.logicalSize
        let columns = 40
        var nodes: [IPR.Layer] = []
        for groupIndex in 0..<10 {
            let group = IPR.Layer()
            group.frame = CGRect(x: 10, y: 15 + groupIndex * 44, width: 570, height: 48)
            group.clipToBounds = flag("clip")
            draggable(group, "Stress group \(groupIndex + 1)")
            if flag("filters") {
                let tint = TintFilter()
                tint.tint = SIMD4(1, 0.8, 0.7, 1)
                group.filters = [tint]
                filters.append(tint)
            }
            for i in 0..<(count / 10) {
                let layer = IPR.Layer()
                let spacing = flag("overlap") ? 5.0 : 13.5
                layer.frame = CGRect(x: Double(i % columns) * spacing, y: Double(i / columns) * 5, width: 12, height: 12)
                let content: ProceduralContent
                if flag("unique") {
                    content = ProceduralContent()
                    content.logicalSize = shared.logicalSize
                    content.rasterSize = shared.rasterSize
                    content.color = SIMD4(Float((i * 17 + groupIndex * 5) % 97) / 96, 0.55, 0.85, 1)
                    contents.append(content)
                } else {
                    content = shared
                }
                layer.content = content
                group.addSublayer(layer)
                nodes.append(layer)
                draggable(layer, "Stress layer \(groupIndex * (count / 10) + i + 1)")
            }
            add(group)
        }
        if !flag("unique") { contents = [shared] }
        let positions = nodes.map(\.position)
        animation = { time in
            for (i, layer) in nodes.enumerated() { layer.position.x = positions[i].x + sin(time + Double(i) * 0.03) * 5 }
        }
        if pool == nil, let device = MTLCreateSystemDefaultDevice() { pool = TexturePool(device: device) }
        actions["acquire"] = { [weak self] in
            guard let self, let pool else { return }
            // Replace the previous lease set rather than accumulate unbounded test allocations.
            pooled.forEach { pool.release($0) }
            pooled = []
            for width in [129, 257] {
                if let texture = pool.acquireTexture(withWidth: UInt(width), height: 129, pixelFormat: .bgra8Unorm, usage: [.shaderRead, .renderTarget]) { pooled.append(texture) }
            }
            poolMessage = "Acquired: " + pooled.map { "\($0.width) × \($0.height)" }.joined(separator: ", ")
        }
        actions["release"] = { [weak self] in
            guard let self, let pool, let old = pooled.first else { return }
            pool.release(old)
            if let new = pool.acquireTexture(withWidth: 129, height: 129, pixelFormat: .bgra8Unorm, usage: [.shaderRead, .renderTarget]) {
                pooled[0] = new
                poolMessage = "Released / reacquired same texture: \(new === old)"
            }
        }
        actions["end"] = { [weak self] in
            self?.pool?.endFrame()
            self?.pooled = []
            self?.poolMessage = "End frame: leases returned."
        }
        actions["purge"] = { [weak self] in
            self?.pool?.purge()
            self?.pooled = []
            self?.poolMessage = "Pool purged."
        }
        readout = { [weak self] in
            guard let self else { return "" }
            var text = "Layers: \(count)\n\(poolMessage)"
            #if DEBUG
            if let pool { text += "\nExample pool textures: \(pool.totalCachedTextures)\nExample pool bytes: \(pool.totalMemoryUsage)" }
            #endif
            return text
        }
    }
}
