//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

extension LabPage {
    func buildPrimitives() {
        let field = SDFLayer()
        field.frame = CGRect(x: 55, y: 55, width: 480, height: 390)
        let element = Fixtures.element(index("shape"), center: CGPoint(x: 240, y: 195), radius: value("radius"),
            corners: [value("tl"), value("bl"), value("br"), value("tr")], degenerate: flag("degenerate"))
        field.addSublayer(element)
        add(field)
        draggable(field, "Primitive field")
        draggable(element, "Bounds element")
    }

    func buildSDFComposition() {
        let field = SDFLayer()
        field.frame = CGRect(x: 40, y: 50, width: 520, height: 390)
        field.smoothness = value("smooth")
        let container = IPR.Layer()
        container.frame = field.bounds
        field.addSublayer(container)
        for i in 0..<2 {
            if i == 1 && flag("empty") { continue }
            let element = Fixtures.element(i == 1 && flag("replace") ? 1 : 0,
                center: CGPoint(x: 260 + (i == 0 ? -1 : 1) * value("distance") / 2, y: 195), radius: 65)
            element.operation = i == 1 && index("blend") == 1 ? .subtraction : .union
            element.transform = CATransform3DMakeRotation(value("rotation") * .pi / 180, 0, 0, 1)
            container.addSublayer(element)
            draggable(element, "SDF element \(i + 1)")
        }
        add(field)
    }

    func glassShape(size: CGSize, separation: CGFloat = 70, smoothness: CGFloat = 35) -> (SDFLayer, SDFElementLayer, SDFElementLayer) {
        let field = SDFLayer()
        field.frame = CGRect(origin: .zero, size: size)
        field.effect = SDFOutputEffect()
        field.smoothness = smoothness
        let first = Fixtures.element(2, center: CGPoint(x: size.width / 2 - separation / 2, y: size.height / 2), radius: 80)
        let second = Fixtures.element(0, center: CGPoint(x: size.width / 2 + separation / 2, y: size.height / 2), radius: 64)
        field.addSublayer(first)
        field.addSublayer(second)
        return (field, first, second)
    }

    func buildGlass() {
        let bg = Fixtures.layer(CGRect(x: 20, y: 35, width: 560, height: 420), pattern: .grid)
        add(bg)
        let panel: IPR.Layer = flag("ordinary") ? Fixtures.layer(CGRect(x: 90, y: 100, width: 420, height: 290), pattern: .grid) : BackdropLayer()
        panel.frame = CGRect(x: 90, y: 100, width: 420, height: 290)
        let (shape, first, moving) = glassShape(size: panel.bounds.size, separation: value("distance"), smoothness: value("smooth"))
        panel.addSublayer(shape)
        let glass = GlassBackgroundFilter()
        glass.shape = shape
        glass.innerRefraction.height = value("height")
        glass.innerRefraction.amount = value("amount")
        glass.bleed.colorTransfer = ColorTransfer(white: 1, black: Float(value("bleedBlack")), saturation: 1.2)
        glass.bleed.darkenBlend = flag("bleedDarken")
        glass.bleed.opacity = value("bleedOpacity")
        glass.bleed.amount = value("bleedAmount")
        glass.bleed.height = value("bleedHeight")
        glass.bleed.blurRadius = value("bleedRadius")
        glass.face.opacity = value("faceOpacity")
        glass.outerRefraction.amount = value("outerAmount")
        glass.outerRefraction.height = value("outerHeight")
        glass.outerRefraction.opacity = value("outerOpacity")
        glass.outerRefraction.distances = DistanceRange(start: -80, end: 0)
        glass.face.colorTransfer.black = Float(value("faceBlack"))
        glass.face.colorTransfer.saturation = Float(value("faceSaturation"))
        glass.face.fillColor = RGBAColor(red: 1, green: 1, blue: 1, alpha: Float(value("faceFill")))
        glass.blur.radius = value("glassBlurRadius")
        glass.blur.distances = BlurDistances(first: -40, second: -20, third: -8, fourth: -2)
        let blurProfiles = [BlurWidths(first: 0, second: 0, third: 0, fourth: 0), BlurWidths(first: 1, second: 1, third: 1, fourth: 1), BlurWidths(first: 1, second: 0.75, third: 0.35, fourth: 0), BlurWidths(first: 0, second: 0, third: 0.8, fourth: 1)]
        glass.blur.widths = blurProfiles[index("glassBlurProfile")]
        glass.visualization = GlassVisualization(rawValue: Int(value("view"))) ?? GlassVisualization.none
        panel.filters = [glass]
        add(panel)

        draggable(panel, "Glass panel")
        let center = CGPoint(x: panel.bounds.midX, y: panel.bounds.midY)
        draggable(first, "Rounded glass shape", rect: CGRect(x: center.x - value("distance") / 2 - 80, y: center.y - 56, width: 160, height: 112))
        draggable(moving, "Circular glass shape", rect: CGRect(x: center.x + value("distance") / 2 - 64, y: center.y - 64, width: 128, height: 128))
        let start = moving.position.x
        animation = { time in
            moving.position.x = start + sin(time) * 45
        }
    }

    func buildBackdrop() {
        add(Fixtures.layer(CGRect(x: 0, y: 0, width: 620, height: 480), pattern: .orientation))
        let earlier = Fixtures.layer(CGRect(x: 35, y: 145, width: 140, height: 200), pattern: .checker)
        add(earlier)
        draggable(earlier, "Earlier checker layer")
        let panel = BackdropLayer()
        panel.frame = CGRect(x: 140 + value("edge"), y: 100, width: 330, height: 300)
        let (shape, firstShape, secondShape) = glassShape(size: panel.bounds.size)
        let glass = GlassBackgroundFilter()
        glass.shape = shape
        glass.innerRefraction.amount = value("margin")
        if !flag("unfiltered") {
            panel.addSublayer(shape)
            panel.filters = [glass]
        }
        var foreground: IPR.Layer?
        if flag("foreground") {
            let artwork = Fixtures.layer(CGRect(x: 80, y: 95, width: 100, height: 90), pattern: .artwork)
            panel.addSublayer(artwork)
            foreground = artwork
        }
        var parent: IPR.Layer = root
        if flag("nested") {
            let outer = IPR.Layer()
            outer.frame = CGRect(x: 8, y: 9, width: 580, height: 450)
            let inner = IPR.Layer()
            inner.frame = CGRect(x: 10, y: 12, width: 550, height: 420)
            let tint = TintFilter()
            tint.tint = SIMD4(0.8, 1, 1, 1)
            outer.filters = [tint]
            inner.filters = [TintFilter()]
            outer.addSublayer(inner)
            add(outer)
            parent = inner
        }
        switch index("placement") {
        case 1: panel.transform = CATransform3DMakeRotation(0.1, 0, 0, 1)
        case 2, 4:
            let consumer = IPR.Layer()
            consumer.frame = CGRect(x: 0, y: 0, width: 620, height: 480)
            let tint = TintFilter()
            if index("placement") == 2 {
                let source = IPR.Layer()
                source.frame = consumer.bounds
                source.addSublayer(panel)
                consumer.addSublayer(source)
                tint.sources = [source]
            } else {
                consumer.addSublayer(panel)
                tint.sources = [panel]
            }
            consumer.filters = [tint]
            if parent === root { add(consumer) } else { parent.addSublayer(consumer) }
        case 3:
            let field = SDFLayer()
            field.frame = CGRect(x: 0, y: 0, width: 620, height: 480)
            field.addSublayer(panel)
            field.effect = SDFVisualizationEffect()
            if parent === root { add(field) } else { parent.addSublayer(field) }
        default: break
        }
        if index("placement") < 2 { if parent === root { add(panel) } else { parent.addSublayer(panel) } }
        if index("placement") == 0 {
            draggable(panel, "Backdrop panel")
            if !flag("unfiltered") {
                draggable(firstShape, "Backdrop rounded shape", rect: CGRect(x: 50, y: 94, width: 160, height: 112))
                draggable(secondShape, "Backdrop circular shape", rect: CGRect(x: 136, y: 86, width: 128, height: 128))
            }
            if let foreground { draggable(foreground, "Backdrop foreground") }
        }
        if flag("late") {
            let later = Fixtures.solid(CGRect(x: 365, y: 290, width: 130, height: 45), SIMD4(0.95, 0.8, 0.2, 1))
            add(later)
            draggable(later, "Later foreground layer")
        }
        animation = { time in earlier.position.x = 110 + sin(time) * 90 }
    }

    func buildBlur() {
        add(Fixtures.layer(CGRect(x: 0, y: 0, width: 620, height: 480), pattern: .orientation))
        let earlier = Fixtures.layer(CGRect(x: 35, y: 145, width: 140, height: 200), pattern: .checker)
        add(earlier)
        draggable(earlier, "Earlier checker layer")
        let frame = CGRect(x: 140 + value("edge"), y: 100, width: 330, height: 300)
        let panel: IPR.Layer = flag("ordinary") ? Fixtures.layer(frame, pattern: .artwork) : BackdropLayer()
        panel.frame = frame
        let blur = BlurFilter()
        blur.radius = value("radius")
        panel.filters = [blur]
        panel.clipToBounds = flag("clip")
        var foreground: IPR.Layer?
        if flag("foreground") {
            let artwork = Fixtures.layer(CGRect(x: 80, y: 95, width: 100, height: 90), pattern: .artwork)
            panel.addSublayer(artwork)
            foreground = artwork
        }
        add(panel)
        draggable(panel, "Blurred panel")
        if let foreground { draggable(foreground, "Blurred foreground") }
        if flag("late") {
            let later = Fixtures.solid(CGRect(x: 365, y: 290, width: 130, height: 45), SIMD4(0.95, 0.8, 0.2, 1))
            add(later)
            draggable(later, "Later foreground layer")
        }
        animation = { time in earlier.position.x = 110 + sin(time) * 90 }
    }

    func buildShadows() {
        background()
        let outer = IPR.Layer()
        outer.frame = CGRect(x: 95, y: 75, width: 380, height: 330)
        outer.clipToBounds = flag("parentClip")
        let panel: IPR.Layer = flag("backdrop") ? BackdropLayer() : Fixtures.layer(CGRect(x: 60, y: 65, width: 260, height: 200), pattern: .artwork)
        panel.frame = CGRect(x: 60, y: 65, width: 260, height: 200)
        // A layer shadow without a path uses the layer's blurred rendered alpha.
        panel.shadowRadius = value("radius")
        panel.shadowOffset = CGSize(width: value("dx"), height: value("dy"))
        panel.shadowOpacity = Float(value("opacity"))
        panel.shadowColor = [CGColor(red: 0, green: 0, blue: 0, alpha: 1), CGColor(red: 0.1, green: 0.3, blue: 1, alpha: 1), CGColor(red: 0.8, green: 0.1, blue: 0.6, alpha: 1)][index("color")]
        panel.clipToBounds = flag("clip")
        panel.transform = CATransform3DMakeRotation(value("rotation") * .pi / 180, 0, 0, 1)
        outer.addSublayer(panel)
        add(outer)
        draggable(outer, "Shadow group")
        draggable(panel, "Shadowed layer")

    }

    func buildPaths() {
        background()
        let path = Fixtures.path(index("shape"))
        let fillRule: PathFillRule = index("fillRule") == 1 ? .evenOdd : .nonZero
        let joins: [PathLineJoin] = [.miter, .bevel, .round]
        let caps: [PathLineCap] = [.butt, .square, .round]
        let stroke: PathStrokeStyle? = value("width") > 0
            ? PathStrokeStyle(width: value("width"), lineJoin: joins[index("join")], lineCap: caps[index("cap")], miterLimit: value("miterLimit"))
            : nil
        let frame = CGRect(x: 160, y: 110, width: 300, height: 260)

        let shape = ShapeLayer()
        shape.frame = frame.insetBy(dx: -40, dy: -40)
        shape.path = path.applying(CGAffineTransform(translationX: 40, y: 40))
        shape.fillRule = fillRule
        shape.fills = flag("fill")
        shape.fillColor = RGBAColor(red: 0.95, green: 0.55, blue: 0.15, alpha: 1)
        shape.stroke = stroke
        shape.strokeColor = RGBAColor(red: 0.1, green: 0.3, blue: 0.9, alpha: Float(value("strokeAlpha")))
        add(shape)
        draggable(shape, "Shape layer")
    }

    func buildFilters() {
        background()
        let consumer = IPR.Layer()
        consumer.frame = CGRect(x: 105, y: 100, width: 350, height: 280)
        let first = Fixtures.layer(CGRect(x: 20, y: 15, width: 220, height: 150), pattern: .artwork)
        let second = Fixtures.layer(CGRect(x: 130, y: 115, width: 190, height: 145), pattern: .gradient)
        consumer.addSublayer(first)
        consumer.addSublayer(second)
        let intermediate = IPR.Layer()
        intermediate.frame = consumer.bounds
        intermediate.opacity = value("opacity")
        let source = Fixtures.layer(CGRect(x: 65, y: 65, width: 100, height: 100), pattern: .orientation)
        let artwork = Fixtures.layer(CGRect(x: 50, y: 45, width: 125, height: 95), pattern: .artwork)
        intermediate.addSublayer(artwork)
        intermediate.addSublayer(source)
        consumer.addSublayer(intermediate)
        let tint = TintFilter()
        tint.tint = SIMD4(1, Float(value("tint")), 0.4, 1)
        if index("binding") != 1 { tint.sources = [source] }
        if index("binding") == 2 {
            source.removeFromSuperlayer()
            add(source)
        }
        if index("binding") == 4 {
            intermediate.clipToBounds = true
            source.position.x = 900
        }
        // The layer's image shadow uses its alpha after filtering.
        var chain: [any Filter] = [tint]
        if index("binding") == 3 {
            let duplicate = TintFilter()
            duplicate.sources = [source]
            chain.append(duplicate)
        }
        if flag("perChild") {
            // Each consumer owns its own strict descendant when filtering per child.
            source.removeFromSuperlayer()
            first.addSublayer(source)
            first.filters = chain
            let childTint = TintFilter()
            childTint.tint = tint.tint
            second.filters = [childTint]
            second.shadowOpacity = 1
            second.shadowRadius = 13
        } else {
            consumer.filters = chain
            consumer.shadowOpacity = 1
            consumer.shadowRadius = 13
            consumer.shadowOffset = CGSize(width: 15, height: 20)
        }
        filters = [tint]
        add(consumer)
        draggable(consumer, "Filtered group")
        draggable(first, "First filtered child")
        draggable(second, "Second filtered child")
        draggable(artwork, "Intermediate artwork")
        draggable(source, "Filter source")
    }
}


extension LabPage {
    /// Regular 168-by-108-point glass preset.
    /// Background response, vibrant highlight and exterior shadow use IPR composition.
    /// Keep recipe values independent of preview controls.
}
