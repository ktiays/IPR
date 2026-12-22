//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

enum Fixtures {
    enum Pattern: String, CaseIterable { case checker, gradient, artwork, orientation, grid }

    static func image(_ pattern: Pattern, width: Int = 257, height: Int = 173) -> CGImage {
        let space = CGColorSpaceCreateDeviceRGB()
        let context = CGContext(
            data: nil,
            width: width,
            height: height,
            bitsPerComponent: 8,
            bytesPerRow: width * 4,
            space: space,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        )!
        let w = CGFloat(width)
        let h = CGFloat(height)
        switch pattern {
        case .checker:
            for y in stride(from: 0, to: height, by: 8) {
                for x in stride(from: 0, to: width, by: 8) {
                    let c: CGFloat = (x / 8 + y / 8) % 2 == 0 ? 0.16 : 0.8
                    context.setFillColor(CGColor(red: c, green: c, blue: c, alpha: 1))
                    context.fill(CGRect(x: x, y: y, width: 8, height: 8))
                }
            }
        case .gradient, .grid:
            let colors = [
                CGColor(red: 0.12, green: 0.3, blue: 0.95, alpha: 1),
                CGColor(red: 0.95, green: 0.3, blue: 0.45, alpha: 1),
                CGColor(red: 1, green: 0.8, blue: 0.25, alpha: 1),
            ]
            let gradient = CGGradient(colorsSpace: space, colors: colors as CFArray, locations: [0, 0.5, 1])!
            // The bitmap context is y-up: the gradient runs from the image's top left to its bottom right.
            context.drawLinearGradient(gradient, start: CGPoint(x: 0, y: h), end: CGPoint(x: w, y: 0), options: [])
            if pattern == .grid {
                context.setStrokeColor(CGColor(gray: 1, alpha: 0.75))
                context.setLineWidth(1.5)
                for x in stride(from: 0, through: width, by: 16) {
                    context.move(to: CGPoint(x: x, y: 0))
                    context.addLine(to: CGPoint(x: x, y: height))
                }
                for y in stride(from: 0, through: height, by: 16) {
                    context.move(to: CGPoint(x: 0, y: y))
                    context.addLine(to: CGPoint(x: width, y: y))
                }
                context.strokePath()
            }
        case .artwork:
            context.setFillColor(CGColor(red: 0.15, green: 0.75, blue: 0.85, alpha: 0.9))
            context.fillEllipse(in: CGRect(x: 12, y: 12, width: w * 0.65, height: h - 24))
            context.setFillColor(CGColor(red: 1, green: 0.45, blue: 0.25, alpha: 0.75))
            context.fill(CGRect(x: w * 0.4, y: h * 0.2, width: w * 0.5, height: h * 0.6))
        case .orientation:
            let colors: [CGColor] = [
                CGColor(red: 0.18, green: 0.5, blue: 0.95, alpha: 1),
                CGColor(red: 0.95, green: 0.4, blue: 0.25, alpha: 1),
                CGColor(red: 0.1, green: 0.7, blue: 0.5, alpha: 1),
                CGColor(red: 0.65, green: 0.3, blue: 0.9, alpha: 1),
            ]
            // Quadrants in reading order; the bitmap context is y-up, so the top row has the larger y.
            for i in 0..<4 {
                let rect = CGRect(x: CGFloat(i % 2) * w / 2, y: CGFloat(1 - i / 2) * h / 2, width: w / 2, height: h / 2)
                context.setFillColor(colors[i])
                context.fill(rect)
            }
            // Drawing text directly into the bitmap keeps the fixture independent of view rendering and display scale.
            context.setFillColor(CGColor(gray: 1, alpha: 1))
            let font = CTFontCreateWithName("Menlo-Bold" as CFString, 18, nil)
            for (i, label) in ["TL", "TR", "BL", "BR"].enumerated() {
                let text = NSAttributedString(
                    string: label,
                    attributes: [
                        NSAttributedString.Key(kCTFontAttributeName as String): font,
                        NSAttributedString.Key(kCTForegroundColorAttributeName as String): CGColor(gray: 1, alpha: 1),
                    ]
                )
                // The baseline 32 px below the quadrant's top edge.
                context.textPosition = CGPoint(x: CGFloat(i % 2) * w / 2 + 14, y: CGFloat(1 - i / 2) * h / 2 + h / 2 - 32)
                CTLineDraw(CTLineCreateWithAttributedString(text), context)
            }
        }
        return context.makeImage()!
    }

    static func layer(_ frame: CGRect, pattern: Pattern = .gradient) -> IPR.Layer {
        let layer = IPR.Layer()
        layer.frame = frame
        layer.content = LayerImageContent(cgImage: image(pattern))
        return layer
    }

    static func solid(_ frame: CGRect, _ color: SIMD4<Float>) -> IPR.Layer {
        let layer = IPR.Layer()
        layer.frame = frame
        let content = ProceduralContent()
        content.logicalSize = CGSize(width: 8, height: 8)
        content.rasterSize = CGSize(width: 8, height: 8)
        content.color = color
        layer.content = content
        return layer
    }

    static func element(_ index: Int, center: CGPoint = CGPoint(x: 140, y: 120), radius: CGFloat = 65,
                        corners: [CGFloat] = [24, 44, 8, 32], degenerate: Bool = false) -> SDFElementLayer {
        let element = SDFElementLayer()
        let radius = degenerate ? 0 : radius
        element.frame = index == 0
            ? CGRect(x: center.x - radius, y: center.y - radius, width: radius * 2, height: radius * 2)
            : CGRect(x: center.x - radius, y: center.y - radius * 0.7, width: radius * 2, height: radius * 1.4)
        element.cornerCurve = .circular
        if index == 0 { element.cornerRadius = radius }
        if index == 2 {
            element.cornerRadii = CornerRadii(topLeft: corners[0], bottomLeft: corners[1], bottomRight: corners[2], topRight: corners[3])
        }
        return element
    }

    /// Vector paths in a 300 × 260 local box: a self-crossing star, a glyph-like shape with holes,
    /// a heart of cubic curves, and the circle of radius 10 whose wide stroke must fill a disc.
    static func path(_ index: Int) -> IPR.Path {
        let path = IPR.Path()
        switch index {
        case 0:
            let center = CGPoint(x: 150, y: 130)
            for k in 0..<5 {
                let angle = -CGFloat.pi / 2 + CGFloat(k) * 4 * .pi / 5
                let point = CGPoint(x: center.x + 110 * cos(angle), y: center.y + 110 * sin(angle))
                if k == 0 { path.move(to: point) } else { path.addLine(to: point) }
            }
            path.closeSubpath()
        case 1:
            path.append(IPR.Path(roundedRect: CGRect(x: 30, y: 20, width: 240, height: 220), cornerRadius: 40))
            path.append(IPR.Path(roundedRect: CGRect(x: 70, y: 60, width: 60, height: 140), cornerRadius: 12))
            path.append(IPR.Path(ellipseIn: CGRect(x: 160, y: 60, width: 80, height: 80)))
            path.append(IPR.Path(rect: CGRect(x: 160, y: 160, width: 80, height: 40)))
        case 2:
            path.move(to: CGPoint(x: 150, y: 240))
            path.addCurve(to: CGPoint(x: 20, y: 90), controlPoint1: CGPoint(x: 60, y: 190), controlPoint2: CGPoint(x: 20, y: 150))
            path.addCurve(to: CGPoint(x: 150, y: 70), controlPoint1: CGPoint(x: 20, y: 10), controlPoint2: CGPoint(x: 120, y: 10))
            path.addCurve(to: CGPoint(x: 280, y: 90), controlPoint1: CGPoint(x: 180, y: 10), controlPoint2: CGPoint(x: 280, y: 10))
            path.addCurve(to: CGPoint(x: 150, y: 240), controlPoint1: CGPoint(x: 280, y: 150), controlPoint2: CGPoint(x: 240, y: 190))
            path.closeSubpath()
        case 4:
            path.move(to: CGPoint(x: 60, y: 130))
            path.addQuadCurve(to: CGPoint(x: 60, y: 130), controlPoint: CGPoint(x: 300, y: 130))
        default:
            path.append(IPR.Path(ellipseIn: CGRect(x: 140, y: 120, width: 20, height: 20)))
        }
        return path
    }

    static func field(_ frame: CGRect, primitive: Int = 2, radius: CGFloat = 80) -> SDFLayer {
        let field = SDFLayer()
        field.frame = frame
        field.effect = SDFOutputEffect()
        let element = element(primitive, center: CGPoint(x: frame.width / 2, y: frame.height / 2), radius: radius)
        field.addSublayer(element)
        return field
    }
}
