//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

/// One page per built-in filter. Each scene exposes the filter's complete public parameter set
/// beside a preview; the engine's defaults are documented in the public headers.
extension LabPage {
    private static let backdropPatterns: [Fixtures.Pattern] = [.grid, .orientation, .checker, .gradient, .artwork]

    /// A full-canvas backdrop image and a draggable artwork that drifts beneath the filtered panel.
    private func showcaseBackdrop() {
        add(Fixtures.layer(CGRect(x: 0, y: 0, width: 620, height: 480), pattern: Self.backdropPatterns[index("backdrop")]))
        let floating = Fixtures.layer(CGRect(x: 60, y: 160, width: 170, height: 115), pattern: .artwork)
        add(floating)
        draggable(floating, "Floating artwork")
        animation = { time in floating.position.x = 300 + sin(time * 0.8) * 190 }
    }

    /// A vector path from the fixtures, centered and scaled so `size` is its half extent.
    private func showcasePath(_ index: Int, center: CGPoint, size: CGFloat) -> IPR.Path {
        let box = index == 0 ? CGPoint(x: 150, y: 130) : CGPoint(x: 150, y: 125)
        let scale = size / 115
        let transform = CGAffineTransform(translationX: center.x, y: center.y).scaledBy(x: scale, y: scale).translatedBy(x: -box.x, y: -box.y)
        return Fixtures.path(index).applying(transform)
    }

    /// The silhouettes shared by the glass and shadow pages: a rounded rectangle, a circle, a
    /// smooth union of both, or the heart path. The field covers `frame` in its parent's space.
    private func showcaseField(_ frame: CGRect, shape: Int, size: CGFloat, smoothness: CGFloat) -> (SDFLayer, [SDFElementLayer]) {
        let field = SDFLayer()
        field.frame = frame
        field.effect = SDFOutputEffect()
        field.smoothness = smoothness
        let center = CGPoint(x: frame.width / 2, y: frame.height / 2)
        let elements: [SDFElementLayer]
        if shape == 1 {
            elements = [Fixtures.element(0, center: center, radius: size * 0.75)]
        } else if shape == 2 {
            elements = [Fixtures.element(2, center: CGPoint(x: center.x - size * 0.35, y: center.y), radius: size * 0.9),
                Fixtures.element(0, center: CGPoint(x: center.x + size * 0.7, y: center.y), radius: size * 0.55)]
        } else {
            elements = [Fixtures.element(2, center: center, radius: size)]
        }
        for element in elements { field.addSublayer(element) }
        return (field, elements)
    }

    func buildDisplacementShowcase() {
        showcaseBackdrop()
        let frame = CGRect(x: 145, y: 110, width: 330, height: 260)
        let panel: IPR.Layer = index("input") == 1 ? Fixtures.layer(frame, pattern: .orientation) : BackdropLayer()
        panel.frame = frame
        let (field, _) = showcaseField(panel.bounds, shape: index("shape"), size: 130, smoothness: value("smooth"))
        let effect = SDFGlassDisplacementEffect()
        effect.height = value("height")
        effect.curvature = value("curvature")
        effect.angle = value("angle") * .pi / 180
        effect.maskOffset = value("maskOffset")
        field.effect = effect
        panel.addSublayer(field)
        let displacement = DisplacementMapFilter()
        field.compositesInParent = false
        displacement.map = field
        displacement.amount = value("amount")
        panel.filters = [displacement]
        add(panel)
        draggable(panel, "Displaced content")
        readout = { [weak self] in
            guard let self else { return "" }
            return String(format: "Displacement: %.1f pt · Band: %.1f pt\nCurvature: %.2f · Direction: %.0f° · Mask inset: %.1f pt",
                value("amount"), value("height"), value("curvature"), value("angle"), value("maskOffset"))
        }
    }

    func buildBlurFilterShowcase() {
        showcaseBackdrop()
        let frame = CGRect(x: 145, y: 110, width: 330, height: 260)
        let panel: IPR.Layer = index("input") == 1 ? Fixtures.layer(frame, pattern: .artwork) : BackdropLayer()
        panel.frame = frame
        let blur = BlurFilter()
        blur.radius = value("radius")
        panel.filters = [blur]
        panel.clipToBounds = flag("clip")
        if flag("foreground") {
            let child = Fixtures.layer(CGRect(x: 95, y: 75, width: 140, height: 110), pattern: .orientation)
            panel.addSublayer(child)
            draggable(child, "Child inside the blurred layer")
        }
        add(panel)
        draggable(panel, "Blurred panel")
        readout = { [weak self] in
            guard let self else { return "" }
            let reach = 3 * value("radius")
            let input = index("input") == 1
                ? "Input: the layer's own raster; the output grows by the reach unless clipped"
                : "Input: the backdrop capture beneath the panel, dilated by the reach"
            return String(format: "Blur radius: %.1f pt (standard deviation)\nReach: 3 × radius = %.1f pt\n", value("radius"), reach) + input
                + (value("radius") < 0.5 ? "\nBelow half a point the input passes through unchanged" : "")
        }
    }

    func buildVariableBlurFilterShowcase() {
        showcaseBackdrop()
        let frame = CGRect(x: 145, y: 110, width: 330, height: 260)
        let panel: IPR.Layer = index("input") == 1 ? Fixtures.layer(frame, pattern: .artwork) : BackdropLayer()
        panel.frame = frame
        let blur = VariableBlurFilter()
        blur.radius = value("radius")
        blur.normalizesEdges = flag("normalizeEdges")
        blur.fade = flag("fade")
        let start = value("gradientStart"), end = value("gradientEnd")
        let span = String(format: "transparent at %.0f %%, opaque at %.0f %%", start * 100, end * 100)
        let maskNames = [
            "a vertical gradient, \(span) of the height", "a horizontal gradient, \(span) of the width",
            "a radial gradient, \(span) of the half diagonal", "a heart shape", "no mask: full strength everywhere",
        ]
        if index("mask") < 4 {
            let mask: IPR.Layer
            if index("mask") == 3 {
                let heart = ShapeLayer()
                heart.frame = panel.bounds
                heart.path = showcasePath(2, center: CGPoint(x: frame.width / 2, y: frame.height / 2), size: 120)
                heart.fillColor = RGBAColor(red: 1, green: 1, blue: 1, alpha: 1)
                mask = heart
            } else {
                mask = IPR.Layer()
                mask.frame = panel.bounds
                mask.content = LayerImageContent(cgImage: showcaseMaskImage(index("mask"), size: frame.size, start: start, end: end))
            }
            mask.compositesInParent = false
            panel.addSublayer(mask)
            blur.mask = mask
            draggable(mask, "Blur mask")
        }
        panel.filters = [blur]
        if flag("foreground") {
            let child = Fixtures.layer(CGRect(x: 95, y: 75, width: 140, height: 110), pattern: .grid)
            panel.addSublayer(child)
            draggable(child, "Child inside the blurred layer")
        }
        add(panel)
        draggable(panel, "Blurred panel")
        readout = { [weak self] in
            guard let self else { return "" }
            let deviation = 2 * value("radius")
            let input = index("input") == 1
                ? "Input: the layer's own raster; the output stays within the frame and its edges fade"
                : "Input: the backdrop capture beneath the panel, dilated by the reach"
            let edges = flag("normalizeEdges") ? "\nEdges normalized: the raster is opaque to its edge" : ""
            let clip = flag("fade") ? "\nFade: nothing is drawn where the mask is transparent" : ""
            return String(format: "Radius: %.1f pt; deviation at full strength: 2 × radius = %.1f pt; reach: %.1f pt\n", value("radius"), deviation, 3 * deviation)
                + "Mask: \(maskNames[index("mask")]); the deviation scales with its alpha\n" + input + edges + clip
                + (deviation < 0.5 ? "\nBelow half a point the input passes through unchanged" : "")
        }
    }
    /// A black image whose alpha is 0 up to the fraction `start` and 1 from the fraction `end` of
    /// the height, the width, or the half diagonal from the centre, linear between (a start past the
    /// end reverses the gradient). The context's origin is the top-left of the image as the layer
    /// shows it.
    private func showcaseMaskImage(_ kind: Int, size: CGSize, start: CGFloat, end: CGFloat) -> CGImage {
        let width = Int(size.width), height = Int(size.height)
        let space = CGColorSpaceCreateDeviceRGB()
        let context = CGContext(
            data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: space,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        )!
        let colors = [CGColor(gray: 0, alpha: 0), CGColor(gray: 0, alpha: 1)] as CFArray
        let gradient = CGGradient(colorsSpace: space, colors: colors, locations: [0, 1])!
        let options: CGGradientDrawingOptions = [.drawsBeforeStartLocation, .drawsAfterEndLocation]
        let centre = CGPoint(x: size.width / 2, y: size.height / 2)
        if abs(end - start) < 0.001 {
            // A zero-length gradient is a step: opaque from the end on, transparent before it.
            let opaque = CGRect(x: 0, y: 0, width: size.width, height: size.height)
            context.setFillColor(CGColor(gray: 0, alpha: 1))
            switch kind {
            case 0: context.fill(opaque.divided(atDistance: size.height * end, from: .maxYEdge).remainder)
            case 1: context.fill(opaque.divided(atDistance: size.width * end, from: .minXEdge).remainder)
            default:
                let radius = hypot(size.width, size.height) / 2 * end
                context.fill(opaque)
                context.setBlendMode(.clear)
                context.fillEllipse(in: CGRect(x: centre.x - radius, y: centre.y - radius, width: 2 * radius, height: 2 * radius))
            }
            return context.makeImage()!
        }
        switch kind {
        case 0:
            // Measured from the top in the y-up bitmap context.
            context.drawLinearGradient(gradient, start: CGPoint(x: 0, y: size.height * (1 - start)), end: CGPoint(x: 0, y: size.height * (1 - end)), options: options)
        case 1:
            context.drawLinearGradient(gradient, start: CGPoint(x: size.width * start, y: 0), end: CGPoint(x: size.width * end, y: 0), options: options)
        default:
            let half = hypot(size.width, size.height) / 2
            context.drawRadialGradient(gradient, startCenter: centre, startRadius: half * start, endCenter: centre, endRadius: half * end, options: options)
        }
        return context.makeImage()!
    }
    func buildColorMatrixFilterShowcase() {
        let matrix = showcaseColorMatrix()
        let filter = ColorMatrixFilter()
        filter.colorMatrix = matrix
        buildColorAdjustmentShowcase([filter])
        readout = {
            let rows = [
                [matrix.m11, matrix.m12, matrix.m13, matrix.m14, matrix.m15],
                [matrix.m21, matrix.m22, matrix.m23, matrix.m24, matrix.m25],
                [matrix.m31, matrix.m32, matrix.m33, matrix.m34, matrix.m35],
                [matrix.m41, matrix.m42, matrix.m43, matrix.m44, matrix.m45],
            ]
            let names = ["R'", "G'", "B'", "A'"]
            return zip(names, rows).map { name, row in
                name + " = [" + row.map { String(format: "% .3f", $0) }.joined(separator: "  ") + "]"
            }.joined(separator: "\n")
        }
    }

    func buildColorAddFilterShowcase() {
        let filter = ColorAddFilter()
        filter.color = RGBAColor(red: Float(value("red")), green: Float(value("green")), blue: Float(value("blue")), alpha: Float(value("alpha")))
        buildColorAdjustmentShowcase([filter])
        readout = { [weak self] in
            guard let self else { return "" }
            let a = value("alpha")
            return String(
                format: "Added per unit of alpha (premultiplied): (%.3f, %.3f, %.3f)\nAlpha is unchanged; a zero premultiplied color passes the input through",
                value("red") * a, value("green") * a, value("blue") * a
            )
        }
    }

    func buildMultiplyColorFilterShowcase() {
        let filter = MultiplyColorFilter()
        filter.color = RGBAColor(red: Float(value("red")), green: Float(value("green")), blue: Float(value("blue")), alpha: Float(value("alpha")))
        buildColorAdjustmentShowcase([filter])
        readout = { [weak self] in
            guard let self else { return "" }
            let a = value("alpha")
            return String(
                format: "Factor per premultiplied channel: (%.3f, %.3f, %.3f, %.3f)\nOpaque white passes the input through",
                value("red") * a, value("green") * a, value("blue") * a, a
            )
        }
    }

    func buildVibrantColorMatrixFilterShowcase() {
        showcaseBackdrop()
        let frame = CGRect(x: 110, y: 90, width: 400, height: 300)
        let filter = VibrantColorMatrixFilter()
        let matrix = showcaseColorMatrix()
        filter.colorMatrix = matrix
        filter.clampLimit = value("clampLimit")
        filter.preservesHue = flag("preserveHue")
        filter.backdropAware = true
        var maskName = "no coverage: the whole backdrop panel"
        let panel: IPR.Layer
        if index("mask") < 3 {
            // An ordinary layer: its sublayer's shape is the coverage the mapped backdrop fills.
            panel = IPR.Layer()
            let coverage: IPR.Layer
            switch index("mask") {
            case 1:
                let heart = ShapeLayer()
                heart.frame = CGRect(x: 60, y: 30, width: 280, height: 240)
                heart.path = showcasePath(2, center: CGPoint(x: 140, y: 120), size: 115)
                heart.fillColor = RGBAColor(red: 1, green: 1, blue: 1, alpha: 1)
                coverage = heart
                maskName = "heart shape"
            case 2:
                coverage = Fixtures.layer(CGRect(x: 60, y: 40, width: 280, height: 220), pattern: .orientation)
                maskName = "orientation image"
            default:
                coverage = Fixtures.layer(CGRect(x: 60, y: 40, width: 280, height: 220), pattern: .artwork)
                maskName = "translucent artwork"
            }
            panel.addSublayer(coverage)
            draggable(coverage, "Vibrant coverage")
        } else {
            panel = BackdropLayer()
        }
        panel.frame = frame
        panel.filters = [filter]
        add(panel)
        draggable(panel, "Vibrant panel")
        readout = { [weak self] in
            guard let self else { return "" }
            let rows = [
                [matrix.m11, matrix.m12, matrix.m13, matrix.m14, matrix.m15],
                [matrix.m21, matrix.m22, matrix.m23, matrix.m24, matrix.m25],
                [matrix.m31, matrix.m32, matrix.m33, matrix.m34, matrix.m35],
                [matrix.m41, matrix.m42, matrix.m43, matrix.m44, matrix.m45],
            ]
            let names = ["R'", "G'", "B'", "A'"]
            let limit = value("clampLimit") > 0 ? String(format: "limit %.2f%@", value("clampLimit"), flag("preserveHue") ? " preserving hue" : "") : "no limit"
            return zip(names, rows).map { name, row in
                name + " = [" + row.map { String(format: "% .3f", $0) }.joined(separator: "  ") + "]"
            }.joined(separator: "\n") + "\nMapped backdrop through the \(maskName), \(limit)"
        }
    }

    func buildColorBrightnessFilterShowcase() {
        let filter = ColorBrightnessFilter()
        filter.amount = value("amount")
        buildColorAdjustmentShowcase([filter])
        readout = { [weak self] in
            guard let self else { return "" }
            return String(format: "Added to red, green and blue per unit of alpha: %.3f\nAlpha is unchanged; zero passes the input through", value("amount"))
        }
    }

    /// A subject beside its unfiltered copy, with `filters` on the right-hand copy.
    private func buildColorAdjustmentShowcase(_ filters: [any Filter]) {
        background()
        let subjectSize = CGSize(width: 250, height: 190)
        let copies = flag("reference") ? 2 : 1
        for copy in 0..<copies {
            let origin = CGPoint(x: copies == 2 ? 40 + CGFloat(copy) * 290 : 185, y: 145)
            let subject: IPR.Layer
            switch index("subject") {
            case 1:
                subject = Fixtures.layer(CGRect(origin: origin, size: subjectSize), pattern: .artwork)
            case 2:
                // A group whose bounds leave a transparent margin around its children, so a constant
                // alpha term (`m45`) is visible across the whole raster, not only where content draws.
                subject = IPR.Layer()
                subject.frame = CGRect(origin: origin, size: subjectSize)
                let image = Fixtures.layer(CGRect(x: 30, y: 25, width: 150, height: 100), pattern: .orientation)
                let artwork = Fixtures.layer(CGRect(x: 95, y: 70, width: 130, height: 95), pattern: .artwork)
                subject.addSublayer(image)
                subject.addSublayer(artwork)
            default:
                subject = Fixtures.layer(CGRect(origin: origin, size: subjectSize), pattern: .orientation)
            }
            if copy == copies - 1 { subject.filters = filters }
            add(subject)
            draggable(subject, copy == copies - 1 ? "Filtered subject" : "Unfiltered reference")
        }
    }

    func buildAlphaThresholdFilterShowcase() {
        background()
        let subjectSize = CGSize(width: 250, height: 190)
        let copies = flag("reference") ? 2 : 1
        for copy in 0..<copies {
            let origin = CGPoint(x: copies == 2 ? 40 + CGFloat(copy) * 290 : 185, y: 145)
            let frame = CGRect(origin: origin, size: subjectSize)
            let subject: IPR.Layer
            switch index("subject") {
            case 1:
                let disc = ShapeLayer()
                disc.frame = frame
                disc.path = IPR.Path(ellipseIn: CGRect(x: 50, y: 20, width: 150, height: 150))
                disc.fillColor = RGBAColor(red: 0.2, green: 0.6, blue: 0.9, alpha: 1)
                subject = disc
            case 2:
                subject = Fixtures.layer(frame, pattern: .artwork)
            case 3:
                let heart = ShapeLayer()
                heart.frame = frame
                heart.path = showcasePath(2, center: CGPoint(x: frame.width / 2, y: frame.height / 2), size: 95)
                heart.fillColor = RGBAColor(red: 0.2, green: 0.6, blue: 0.9, alpha: 1)
                subject = heart
            default:
                subject = Fixtures.layer(frame, pattern: .artwork)
            }
            if copy == copies - 1 {
                var chain: [any Filter] = []
                if value("blur") > 0 {
                    let blur = BlurFilter()
                    blur.radius = value("blur")
                    chain.append(blur)
                }
                let color = RGBAColor(red: Float(value("red")), green: Float(value("green")), blue: Float(value("blue")), alpha: Float(value("alpha")))
                if id == .alphaSmoothThresholdFilter {
                    let threshold = AlphaSmoothThresholdFilter()
                    threshold.start = value("start")
                    threshold.end = value("end")
                    threshold.amount = value("amount")
                    threshold.color = color
                    chain.append(threshold)
                } else {
                    let threshold = AlphaThresholdFilter()
                    threshold.amount = value("amount")
                    threshold.color = color
                    chain.append(threshold)
                }
                subject.filters = chain
            }
            add(subject)
            draggable(subject, copy == copies - 1 ? "Thresholded subject" : "Unfiltered reference")
        }
        readout = { [weak self] in
            guard let self else { return "" }
            let blur = value("blur") > 0 ? String(format: "after a blur of %.1f pt", value("blur")) : "on the raster's own alpha"
            let color = String(format: "Color (%.2f, %.2f, %.2f) at alpha %.2f", value("red"), value("green"), value("blue"), value("alpha"))
            if id == .alphaSmoothThresholdFilter {
                let shape = value("amount") == 0.5 ? "a straight ramp" : value("amount") == 0 ? "a hard step at the middle" : value("amount") == 1 ? "a flat half inside the range" : String(format: "Schlick's gain %.2f", value("amount"))
                return String(format: "Alpha from %.2f to %.2f mapped through %@ %@\n%@; each texel maps its own alpha", value("start"), value("end"), shape, blur, color)
            }
            return String(format: "Painted where alpha > %.3f %@\n%@; the edge is antialiased from the alpha at the pixel corners", value("amount"), blur, color)
        }
    }

    /// The inspector's matrix: a base matrix followed by saturation, hue rotation, contrast,
    /// brightness and alpha terms, composed in that order. Rows are 4 × 5 like `ColorMatrix`.
    private func showcaseColorMatrix() -> ColorMatrix {
        typealias Rows = [[Float]]
        let luminance: [Float] = [0.2126, 0.7152, 0.0722]
        let identity: Rows = [[1, 0, 0, 0, 0], [0, 1, 0, 0, 0], [0, 0, 1, 0, 0], [0, 0, 0, 1, 0]]
        func linear(_ rgb: [[Float]]) -> Rows {
            rgb.map { $0 + [0, 0] } + [[0, 0, 0, 1, 0]]
        }
        func compose(_ outer: Rows, _ inner: Rows) -> Rows {
            (0..<4).map { i in
                (0..<5).map { j in
                    var sum: Float = j == 4 ? outer[i][4] : 0
                    for k in 0..<4 { sum += outer[i][k] * inner[k][j] }
                    return sum
                }
            }
        }
        let base: Rows
        switch index("basis") {
        case 1: base = linear([luminance, luminance, luminance])
        case 2: base = linear([[0.393, 0.769, 0.189], [0.349, 0.686, 0.168], [0.272, 0.534, 0.131]])
        case 3: base = [[-1, 0, 0, 0, 1], [0, -1, 0, 0, 1], [0, 0, -1, 0, 1], [0, 0, 0, 1, 0]]
        case 4: base = linear([[0, 0, 1], [0, 1, 0], [1, 0, 0]])
        case 5: base = [[1, 0, 0, 0, 0], [0, 1, 0, 0, 0], [0, 0, 1, 0, 0], luminance + [0, 0]]
        default: base = identity
        }
        let s = Float(value("saturation"))
        let saturation = linear((0..<3).map { i in (0..<3).map { j in luminance[j] * (1 - s) + (i == j ? s : 0) } })
        let angle = Float(value("hue")) * .pi / 180
        let c = cos(angle)
        let n = sin(angle)
        let hue = linear([
            [0.213 + c * 0.787 - n * 0.213, 0.715 - c * 0.715 - n * 0.715, 0.072 - c * 0.072 + n * 0.928],
            [0.213 - c * 0.213 + n * 0.143, 0.715 + c * 0.285 + n * 0.140, 0.072 - c * 0.072 - n * 0.283],
            [0.213 - c * 0.213 - n * 0.787, 0.715 - c * 0.715 + n * 0.715, 0.072 + c * 0.928 + n * 0.072],
        ])
        let k = Float(value("contrast"))
        let b = Float(value("brightness"))
        let tone: Rows = (0..<3).map { i in (0..<5).map { j in j == i ? k : j == 4 ? 0.5 * (1 - k) + b : 0 } } + [[0, 0, 0, 1, 0]]
        let alpha: Rows = [[1, 0, 0, 0, 0], [0, 1, 0, 0, 0], [0, 0, 1, 0, 0], [0, 0, 0, Float(value("alphaScale")), Float(value("alphaConstant"))]]
        let rows = compose(alpha, compose(tone, compose(hue, compose(saturation, base))))
        let fields: [WritableKeyPath<ColorMatrix, Float>] = [
            \.m11, \.m12, \.m13, \.m14, \.m15,
            \.m21, \.m22, \.m23, \.m24, \.m25,
            \.m31, \.m32, \.m33, \.m34, \.m35,
            \.m41, \.m42, \.m43, \.m44, \.m45,
        ]
        var matrix = ColorMatrix.identity
        for (field, entry) in zip(fields, rows.flatMap { $0 }) { matrix[keyPath: field] = entry }
        return matrix
    }

    func buildGlassFilterShowcase() {
        showcaseBackdrop()
        let frame = CGRect(x: 110, y: 90, width: 400, height: 300)
        let panel: IPR.Layer = index("input") == 1 ? Fixtures.layer(frame, pattern: .grid) : BackdropLayer()
        panel.frame = frame
        let (shape, elements) = showcaseField(panel.bounds, shape: index("shape"), size: value("size"), smoothness: value("smooth"))
        panel.addSublayer(shape)
        let glass = GlassBackgroundFilter()
        glass.shape = shape
        glass.innerRefraction = GlassInnerRefraction(amount: value("amount"), height: value("height"))
        glass.outerRefraction = GlassOuterRefraction(
            amount: value("outerAmount"),
            height: value("outerHeight"),
            distances: DistanceRange(start: Float(value("outerStart")), end: Float(value("outerEnd"))),
            opacity: value("outerOpacity")
        )
        glass.blur = GlassBlur(
            radius: value("blurRadius"),
            distances: BlurDistances(
                first: Float(value("blurDistance1")),
                second: Float(value("blurDistance2")),
                third: Float(value("blurDistance3")),
                fourth: Float(value("blurDistance4"))
            ),
            widths: BlurWidths(
                first: Float(value("blurWidth1")),
                second: Float(value("blurWidth2")),
                third: Float(value("blurWidth3")),
                fourth: Float(value("blurWidth4"))
            )
        )
        let fills = [RGBAColor(red: 1, green: 1, blue: 1, alpha: 1), RGBAColor(red: 0, green: 0, blue: 0, alpha: 1), RGBAColor(red: 0.25, green: 0.5, blue: 1, alpha: 1), RGBAColor(red: 1, green: 0.7, blue: 0.2, alpha: 1)]
        var fill = fills[index("fillColor")]
        fill.alpha = Float(value("fillAlpha"))
        glass.face = GlassFace(
            colorTransfer: ColorTransfer(white: Float(value("faceWhite")), black: Float(value("faceBlack")), saturation: Float(value("faceSaturation"))),
            fillColor: fill,
            opacity: value("faceOpacity"),
            maxLuminanceComplement: 0
        )
        glass.bleed = GlassBleed(
            amount: value("bleedAmount"),
            height: value("bleedHeight"),
            blurRadius: value("bleedRadius"),
            opacity: value("bleedOpacity"),
            distances: DistanceRange(start: Float(value("bleedStart")), end: Float(value("bleedEnd"))),
            colorTransfer: ColorTransfer(white: Float(value("bleedWhite")), black: Float(value("bleedBlack")), saturation: Float(value("bleedSaturation"))),
            darkenBlend: flag("bleedDarken")
        )
        for element in elements { element.gradientOvalization = value("ovalization") }
        glass.visualization = GlassVisualization(rawValue: index("view")) ?? GlassVisualization.none
        panel.filters = [glass]
        add(panel)
        draggable(panel, "Glass panel")
        for (i, element) in elements.enumerated() where elements.count > 1 {
            let box = element.bounds
            draggable(element, "Glass shape \(i + 1)", rect: box)
        }
        readout = { [weak self] in
            guard let self else { return "" }
            var lines = [String(format: "Inner refraction: amount %.1f pt over %.1f pt", value("amount"), value("height"))]
            lines.append(value("outerOpacity") > 0 && value("outerAmount") != 0 ? String(format: "Outer ray: amount %.1f pt, opacity %.2f", value("outerAmount"), value("outerOpacity")) : "Outer ray: disabled")
            let widths = ["blurWidth1", "blurWidth2", "blurWidth3", "blurWidth4"].map { self.value($0) }
            lines.append(value("blurRadius") > 0 && widths.contains { $0 > 0 } ? String(format: "Layered blur: radius %.1f pt", value("blurRadius")) : "Layered blur: disabled")
            lines.append(value("bleedOpacity") > 0 ? String(format: "Bleed: amount %.1f pt, opacity %.2f", value("bleedAmount"), value("bleedOpacity")) : "Bleed: disabled")
            return lines.joined(separator: "\n")
        }
    }

    func buildGlassForegroundShowcase() {
        showcaseBackdrop()
        let frame = CGRect(x: 110, y: 90, width: 400, height: 300)
        let panel: IPR.Layer = index("input") == 1 ? Fixtures.layer(frame, pattern: .orientation) : BackdropLayer()
        panel.frame = frame
        let (shape, elements) = showcaseField(panel.bounds, shape: index("shape"), size: value("size"), smoothness: value("smooth"))
        shape.compositesInParent = false
        panel.addSublayer(shape)
        let foreground = GlassForegroundFilter()
        foreground.shape = shape
        foreground.aberrationAmount = value("aberrationAmount")
        foreground.aberrationHeight = value("aberrationHeight")
        foreground.aberrationOffset = value("aberrationOffset")
        foreground.aberrationAngle = value("aberrationAngle") * .pi / 180
        foreground.refractionAmount = value("refractionAmount")
        foreground.refractionHeight = value("refractionHeight")
        foreground.refractionOffset = value("refractionOffset")
        foreground.refractionAngle = value("refractionAngle") * .pi / 180
        foreground.edgeStart = value("edgeStart")
        foreground.edgeEnd = value("edgeEnd")
        foreground.edgeOpacityStart = value("edgeOpacityStart")
        foreground.edgeOpacityEnd = value("edgeOpacityEnd")
        panel.filters = [foreground]
        add(panel)
        draggable(panel, "Foreground glass")
        for (index, element) in elements.enumerated() where elements.count > 1 {
            draggable(element, "Foreground shape \(index + 1)", rect: element.bounds)
        }
        readout = { [weak self] in
            guard let self else { return "" }
            return String(
                format: "Dispersion: %.2f pt · Refraction: %.2f pt\nEdge band: %.1f to %.1f pt · Attenuation: %.2f to %.2f\nDrag the panel across the background to inspect the spectral edge.",
                value("aberrationAmount"), value("refractionAmount"), value("edgeStart"), value("edgeEnd"),
                value("edgeOpacityStart"), value("edgeOpacityEnd")
            )
        }
    }

    func buildShadowFilterShowcase() {
        background()
        let frame = CGRect(x: 180, y: 140, width: 260, height: 200)
        let subject: IPR.Layer
        switch index("subject") {
        case 1:
            subject = Fixtures.layer(frame, pattern: .artwork)
        case 2:
            let shape = ShapeLayer()
            shape.frame = frame
            shape.path = showcasePath(2, center: CGPoint(x: frame.width / 2, y: frame.height / 2), size: 95)
            shape.fillColor = RGBAColor(red: 0.95, green: 0.55, blue: 0.15, alpha: 1)
            subject = shape
        default:
            subject = Fixtures.layer(frame, pattern: .orientation)
        }
        // A layer shadow without a path uses the layer's blurred rendered alpha.
        subject.shadowRadius = value("radius")
        subject.shadowOffset = CGSize(width: value("dx"), height: value("dy"))
        subject.shadowOpacity = Float(value("opacity"))
        subject.shadowColor = CGColor(red: value("red"), green: value("green"), blue: value("blue"), alpha: value("alpha"))
        subject.clipToBounds = flag("clip")
        add(subject)
        draggable(subject, "Shadowed layer")
        readout = { [weak self] in
            guard let self else { return "" }
            let silhouette = "the input's alpha (blurred)"
            return String(
                format: "Silhouette: %@\nOffset: (%.0f, %.0f) pt · standard deviation %.1f pt · reach %.1f pt beyond the offset\nColor: (%.2f, %.2f, %.2f, %.2f) × opacity %.2f",
                silhouette, value("dx"), value("dy"), value("radius"), 2.8 * value("radius"), value("red"), value("green"), value("blue"), value("alpha"), value("opacity")
            )
        }
    }

    func buildSDFVisualizationFilterShowcase() {
        let (field, elements) = showcaseField(CGRect(x: 40, y: 40, width: 540, height: 400),
            shape: index("shape"), size: value("radius"), smoothness: value("smooth"))
        field.effect = SDFVisualizationEffect()
        add(field)
        for element in elements { draggable(element, "Bounds element") }
    }
}
