//
//  Created by ktiays on 2026/9/20.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

extension LabPage {
    func buildContinuousCorners() {
        background()
        let gap: CGFloat = 36
        let width = min(260, max(96, (size.width - 56 - gap) / 2))
        let height = min(220, max(100, size.height - 180))
        let left = (size.width - 2 * width - gap) / 2
        let top = max(84, (size.height - height) / 2)
        let independent = flag("independent")
        let radii = CornerRadii(
            topLeft: value("tl"), bottomLeft: value("bl"),
            bottomRight: value("br"), topRight: value("tr")
        )
        var subjects: [IPR.Layer] = []
        for index in 0..<2 {
            let curve: CornerCurve = index == 0 ? .circular : .continuous
            let frame = CGRect(x: left + CGFloat(index) * (width + gap), y: top, width: width, height: height)
            let layer: IPR.Layer
            if self.index("mode") == 0 {
                layer = Fixtures.layer(frame, pattern: .grid)
                layer.clipToBounds = true
            } else {
                let field = SDFLayer()
                field.frame = frame.insetBy(dx: -16, dy: -16)
                field.effect = SDFVisualizationEffect()
                layer = field
            }
            layer.cornerCurve = curve
            if independent {
                layer.cornerRadii = radii
            } else {
                // The convenience setter writes all four authoritative radii.
                layer.cornerRadius = value("radius")
            }
            if let field = layer as? SDFLayer {
                let element = SDFElementLayer()
                element.frame = CGRect(x: 16, y: 16, width: width, height: height)
                element.cornerRadii = field.cornerRadii
                element.cornerCurve = field.cornerCurve
                field.addSublayer(element)
            }
            layer.transform = CATransform3DMakeRotation(value("rotation") * .pi / 180, 0, 0, 1)
            layer.name = index == 0 ? "Circular corners" : "Continuous corners"
            add(layer)
            draggable(layer, layer.name!)
            subjects.append(layer)
            add(cornerCaption(
                index == 0 ? "Circular" : "Continuous · default",
                frame: CGRect(x: frame.minX, y: top - 42, width: width, height: 24)
            ))
        }
        readout = {
            let layer = subjects[1]
            let radii = layer.cornerRadii
            let radius = layer.cornerRadius.isNaN ? "NaN — mixed corners" : String(format: "%.1f pt", layer.cornerRadius)
            return "cornerRadius: \(radius)\nRequested TL / TR / BL / BR: "
                + String(format: "%.1f / %.1f / %.1f / %.1f pt", radii.topLeft, radii.topRight, radii.bottomLeft, radii.bottomRight)
                + String(format: "\nDrawing clamp: %.1f pt per corner", min(width, height) / 2)
        }
    }

    private func cornerCaption(_ text: String, frame: CGRect) -> IPR.Layer {
        let scale: CGFloat = 2
        let context = CGContext(
            data: nil, width: Int(frame.width * scale), height: Int(frame.height * scale),
            bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpaceCreateDeviceRGB(),
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        )!
        context.scaleBy(x: scale, y: scale)
        // Baseline 18 points below the caption's top edge in the y-up bitmap context.
        context.textPosition = CGPoint(x: 0, y: frame.height - 18)
        let title = NSAttributedString(string: text, attributes: [
            .font: NSFont.systemFont(ofSize: 14, weight: .semibold),
            .foregroundColor: NSColor.white,
        ])
        CTLineDraw(CTLineCreateWithAttributedString(title), context)
        let layer = IPR.Layer()
        layer.frame = frame
        layer.content = LayerImageContent(cgImage: context.makeImage()!)
        return layer
    }
}
