//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

extension LabPage {
    func background() {
        let image = Fixtures.layer(CGRect(x: 0, y: 0, width: 1400, height: 1000), pattern: .checker)
        image.opacity = 0.22
        add(image)
    }

    func buildComposition() {
        background()
        let parent = IPR.Layer()
        parent.frame = CGRect(x: 65, y: 90, width: 300, height: 230)
        parent.bounds.origin.x = value("scroll") + value("fraction")
        parent.clipToBounds = flag("clip")
        let blue = Fixtures.solid(CGRect(x: 15, y: 20, width: 215, height: 155), SIMD4(0.1, 0.5, 0.95, 1))
        let orange = Fixtures.solid(CGRect(x: 120, y: 100, width: 230, height: 175), SIMD4(1, 0.4, 0.16, 1))
        parent.addSublayer(blue)
        parent.addSublayer(orange)
        add(parent)
        let other = IPR.Layer()
        other.frame = CGRect(x: 360, y: 250, width: 180, height: 160)
        add(other)
        if flag("individual") {
            blue.opacity = value("opacity")
            orange.opacity = value("opacity")
        } else {
            parent.opacity = value("opacity")
        }
        draggable(parent, "Composition group")
        draggable(blue, "Blue layer")
        draggable(orange, "Orange layer")
        refs = ["parent": parent, "blue": blue, "orange": orange]
        actions["detach"] = { if orange.superlayer == nil { parent.addSublayer(orange) } else { orange.removeFromSuperlayer() } }
        actions["reparent"] = { (orange.superlayer === other ? parent : other).addSublayer(orange) }
        actions["order"] = { [weak self] in
            blue.removeFromSuperlayer()
            parent.addSublayer(blue)
            self?.interaction.bringToFront(blue)
        }
        animation = { time in orange.position.x = 230 + sin(time) * 55 }
    }

    func buildImages() {
        background()
        let content = LayerImageContent(cgImage: Fixtures.image(Fixtures.Pattern.allCases[index("pattern")]))
        content.scale = value("imageScale")
        let gravity = LayerContentGravity(rawValue: UInt(index("gravity")))!
        for i in 0..<2 {
            let border = Fixtures.solid(CGRect(x: 35 + i * 295, y: 95, width: 270, height: 300), SIMD4(0.13, 0.16, 0.21, 1))
            add(border)
            draggable(border, "Image backing \(i + 1)")
            let layer = IPR.Layer()
            let factor = value("size") * (i == 0 ? 1 : 0.5)
            layer.frame = CGRect(x: 45 + Double(i) * 295, y: 115, width: 250 * factor + (flag("fractional") ? 0.5 : 0), height: 230 * factor + (flag("fractional") ? 0.25 : 0))
            layer.content = content
            layer.contentGravity = gravity
            let filter = LayerContentFilter(rawValue: UInt(index("filter")))!
            layer.minificationFilter = filter
            layer.magnificationFilter = filter
            layer.clipToBounds = flag("clip")
            add(layer)
            draggable(layer, "Image \(i + 1)")
        }
        readout = { "Shared native fixture: 257 × 173 px\nLogical image: \(String(format: "%.2f × %.2f", 257 / content.scale, 173 / content.scale)) pt" }
    }

    func buildTransforms() {
        background()
        let card = Fixtures.layer(CGRect(x: 150, y: 120, width: 280, height: 210), pattern: .orientation)
        let child = Fixtures.layer(CGRect(x: 150, y: 140, width: 170, height: 100), pattern: .artwork)
        card.addSublayer(child)
        card.clipToBounds = flag("clip")
        // Keep the background outside this transparent group so only the card casts a shadow.
        let shadowParent = Layer()
        shadowParent.frame = CGRect(origin: .zero, size: size)
        shadowParent.name = "transform-shadow-parent"
        shadowParent.addSublayer(card)
        add(shadowParent)
        if flag("shadow") {
            // An image shadow: a layer shadow without a path blurs the layer's rendered alpha.
            let shadowTarget = flag("parentShadow") ? shadowParent : card
            shadowTarget.shadowOpacity = 1
            shadowTarget.shadowRadius = 12
            shadowTarget.shadowOffset = CGSize(width: 10, height: 15)
        }
        let target = flag("root") ? root : card
        target.anchorPoint = CGPoint(x: value("ax"), y: value("ay"))
        if target !== root { target.position = CGPoint(x: 300 + value("tx"), y: 230 + value("ty")) }
        var matrix = CATransform3DIdentity
        matrix.m34 = value("perspective")
        matrix = CATransform3DTranslate(matrix, flag("root") ? value("tx") : 0, flag("root") ? value("ty") : 0, 0)
        matrix = CATransform3DRotate(matrix, value("rx") * .pi / 180, 1, 0, 0)
        matrix = CATransform3DRotate(matrix, value("ry") * .pi / 180, 0, 1, 0)
        matrix = CATransform3DRotate(matrix, value("rz") * .pi / 180, 0, 0, 1)
        matrix = CATransform3DScale(matrix, value("sx"), value("sy"), 1)
        matrix.m21 += value("shear")
        target.transform = matrix
        if flag("nested") { child.transform = CATransform3DMakeRotation(-value("rz") * .pi / 180, 0, 0, 1) }
        draggable(card, "Transformed card")
        draggable(child, "Card artwork")
        refs["transformed"] = target
        let shadowDescription =
            !flag("shadow")
            ? "Shadow disabled"
            : flag("root")
                ? "Root transform projects the entire scene, including its shadow"
                : flag("parentShadow")
                    ? "Shadow on parent: generated after card projection"
                    : "Shadow on card: generated before projection and transformed with the card"
        readout = { [root] in
            "Projected frame: \(NSStringFromRect(target.frame))\nAnchor: \(NSStringFromPoint(target.anchorPoint))\nCanvas: \(NSStringFromSize(root.bounds.size))\n\(shadowDescription)"
        }
        let initial = matrix
        animation = { time in target.transform = CATransform3DRotate(initial, sin(time) * 0.4, 0, 1, 0) }
    }
}


extension LabPage {
    func buildReferences() {
        add(Fixtures.layer(CGRect(origin: .zero, size: size), pattern: .grid))
        let source = BackdropLayer()
        let panelSize = CGSize(width: size.width * 0.3, height: size.height * 0.22)
        let left = size.width * 0.09
        let right = size.width * 0.55
        let top = size.height * 0.08
        let bottom = size.height * 0.4
        source.frame = CGRect(origin: CGPoint(x: left, y: top), size: panelSize)
        let blur = BlurFilter()
        blur.radius = 7
        source.filters = [blur]
        add(source)
        let portal = PortalLayer()
        portal.sourceLayer = source
        portal.frame = CGRect(origin: CGPoint(x: right, y: top), size: panelSize)
        add(portal)
        let live = LayerOutput(sourceLayer: source, updateMode: .live)
        let frozen = LayerOutput(sourceLayer: source, updateMode: .manual)
        for (index, output) in [live, frozen].enumerated() {
            let copy = IPR.Layer()
            copy.frame = CGRect(origin: CGPoint(x: index == 0 ? left : right, y: bottom), size: panelSize)
            copy.content = LayerOutputContent(output: output)
            add(copy)
            draggable(copy, index == 0 ? "Live output" : "Frozen output")
        }
        draggable(source, "Source")
        draggable(portal, "Portal replay")
        let originalX = source.position.x
        let step = size.width * 0.12
        actions["moveSource"] = { source.position.x += source.position.x < originalX + step * 0.5 ? step : -step }
        actions["refresh"] = { frozen.requestUpdate() }
    }
}
