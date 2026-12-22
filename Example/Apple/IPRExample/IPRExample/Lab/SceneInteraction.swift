//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR
import simd

/// Example-owned picking. IPR deliberately exposes no input or hit-testing API.
@MainActor final class SceneInteraction {
    struct Item {
        let key: String
        let layer: IPR.Layer
        let companions: [IPR.Layer]
        let contains: (CGPoint) -> Bool
        let moved: ((CGPoint) -> Void)?
    }
    private struct Drag {
        let item: Item
        let root: IPR.Layer
        let parent: IPR.Layer
        var point: CGPoint
    }
    private(set) var items: [Item] = []
    private var offsets: [String: CGPoint] = [:]
    private var drag: Drag?
    var began: (() -> Void)?
    var changed: (() -> Void)?
    private(set) var selection = ""

    func register(_ layer: IPR.Layer, key: String, companions: [IPR.Layer] = [], contains: ((CGPoint) -> Bool)? = nil, moved: ((CGPoint) -> Void)? = nil) {
        items.append(Item(key: key, layer: layer, companions: companions, contains: contains ?? { [weak layer] in layer?.bounds.contains($0) == true }, moved: moved))
    }

    func clear(preservingOffsets: Bool = false) {
        drag = nil
        items = []
        selection = ""
        if !preservingOffsets { offsets = [:] }
    }

    func restoreOffsets() {
        for item in items where item.moved == nil {
            if let offset = offsets[item.key] { translate(item, by: offset) }
        }
    }

    func animate(_ action: () -> Void) {
        // Animation functions write their original trajectories. Preserve the user's translation.
        for item in items where item.moved == nil {
            if let d = offsets[item.key] { translate(item, by: CGPoint(x: -d.x, y: -d.y)) }
        }
        action()
        restoreOffsets()
    }

    func bringToFront(_ layer: IPR.Layer) {
        guard let index = items.firstIndex(where: { $0.layer === layer }) else { return }
        items.append(items.remove(at: index))
    }

    @discardableResult func begin(at point: CGPoint, root: IPR.Layer, group: Bool = false) -> Bool {
        drag = nil
        guard root.bounds.size.width > 0, CGRect(origin: .zero, size: root.bounds.size).contains(point) else { return false }
        var hit: Item?
        for candidate in items.reversed() {
            for layer in [candidate.layer] + candidate.companions {
                guard let local = Self.localPoint(point, in: layer, root: root, checkClipping: true), candidate.contains(local) else { continue }
                let companions = ([candidate.layer] + candidate.companions).filter { $0 !== layer }
                hit = Item(key: candidate.key, layer: layer, companions: companions, contains: candidate.contains, moved: candidate.moved)
                break
            }
            if hit != nil { break }
        }
        guard var item = hit else { return false }
        if group {
            var ancestor = item.layer.superlayer
            while let layer = ancestor, layer !== root {
                if let parentItem = items.last(where: { $0.layer === layer }) {
                    item = parentItem
                    break
                }
                ancestor = layer.superlayer
            }
        }
        guard let parent = item.layer.superlayer,
            let local = Self.localPoint(point, in: parent, root: root, checkClipping: false)
        else { return false }
        began?()
        selection = item.key
        drag = Drag(item: item, root: root, parent: parent, point: local)
        changed?()
        return true
    }

    func move(to point: CGPoint) {
        guard var drag, drag.item.layer.superlayer === drag.parent,
            let local = Self.localPoint(point, in: drag.parent, root: drag.root, checkClipping: false)
        else { return }
        let delta = CGPoint(x: local.x - drag.point.x, y: local.y - drag.point.y)
        guard delta.x.isFinite, delta.y.isFinite else { return }
        translate(drag.item, by: delta)
        if let moved = drag.item.moved {
            moved(delta)
        } else {
            let old = offsets[drag.item.key] ?? .zero
            offsets[drag.item.key] = CGPoint(x: old.x + delta.x, y: old.y + delta.y)
        }
        drag.point = local
        self.drag = drag
        changed?()
    }

    func end() { drag = nil }

    private func translate(_ item: Item, by delta: CGPoint) {
        // frame cannot be assigned when a transform is active. Position is always in the parent plane.
        for layer in [item.layer] + item.companions {
            layer.position = CGPoint(x: layer.position.x + delta.x, y: layer.position.y + delta.y)
        }
    }

    private static func translation(_ point: CGPoint) -> simd_double3x3 {
        simd_double3x3(columns: (SIMD3(1, 0, 0), SIMD3(0, 1, 0), SIMD3(point.x, point.y, 1)))
    }

    /// Each subtree is flattened before its parent's projection, so compose plane homographies,
    /// not 4D transforms. Root position is ignored and bounds.origin maps to the canvas origin.
    static func localPoint(_ point: CGPoint, in layer: IPR.Layer, root: IPR.Layer, checkClipping: Bool) -> CGPoint? {
        var chain: [IPR.Layer] = []
        var next: IPR.Layer? = layer
        while let current = next {
            chain.append(current)
            if current === root { break }
            next = current.superlayer
        }
        guard chain.last === root else { return nil }
        var result = point
        for current in chain.reversed() {
            if checkClipping && current.opacity <= 0 { return nil }
            let bounds = current.bounds
            let anchor = CGPoint(x: bounds.minX + bounds.width * current.anchorPoint.x, y: bounds.minY + bounds.height * current.anchorPoint.y)
            let position = current === root ? CGPoint(x: anchor.x - bounds.minX, y: anchor.y - bounds.minY) : current.position
            let t = current.transform
            let plane = simd_double3x3(columns: (SIMD3(t.m11, t.m12, t.m14), SIMD3(t.m21, t.m22, t.m24), SIMD3(t.m41, t.m42, t.m44)))
            let matrix = simd_mul(simd_mul(translation(position), plane), translation(CGPoint(x: -anchor.x, y: -anchor.y)))
            guard abs(simd_determinant(matrix)) > 1e-12 else { return nil }
            let local = simd_mul(simd_inverse(matrix), SIMD3(result.x, result.y, 1))
            guard local.z > 1e-8 else { return nil }
            result = CGPoint(x: local.x / local.z, y: local.y / local.z)
            guard result.x.isFinite, result.y.isFinite else { return nil }
            if checkClipping && current.clipToBounds && !bounds.contains(result) { return nil }
        }
        return result
    }
}

@MainActor extension LabPage {
    func draggable(_ layer: IPR.Layer, _ title: String, rect: CGRect? = nil, companions: [IPR.Layer] = [], moved: ((CGPoint) -> Void)? = nil) {
        interaction.register(layer, key: title, companions: companions, contains: rect.map { rect in { rect.contains($0) } }, moved: moved)
    }
}

/// Shared mouse routing for both SurfaceOutput and the example's offscreen output view.
@MainActor final class CanvasMouseInput {
    weak var interaction: SceneInteraction?
    weak var root: IPR.Layer?
    private var dragging = false
    func down(_ event: NSEvent, in view: NSView) {
        guard let root else { return }
        dragging = interaction?.begin(at: point(event, in: view), root: root, group: event.modifierFlags.contains(.option)) == true
        if dragging { NSCursor.closedHand.push() }
    }
    func moved(_ event: NSEvent, in view: NSView) {
        if dragging { interaction?.move(to: point(event, in: view)) }
    }
    func up() {
        interaction?.end()
        if dragging { NSCursor.pop() }
        dragging = false
    }
    private func point(_ event: NSEvent, in view: NSView) -> CGPoint {
        let p = view.convert(event.locationInWindow, from: nil)
        return CGPoint(x: p.x - view.bounds.minX, y: view.isFlipped ? p.y - view.bounds.minY : view.bounds.maxY - p.y)
    }
}
