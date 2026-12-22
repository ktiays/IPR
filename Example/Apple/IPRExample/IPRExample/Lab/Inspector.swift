//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit

@MainActor final class LabButton: NSButton {
    var invoke: (() -> Void)?
    convenience init(_ title: String, action: @escaping () -> Void) {
        self.init(title: title, target: nil, action: nil)
        self.target = self
        self.action = #selector(pressed)
        invoke = action
        bezelStyle = .rounded
    }
    @objc private func pressed() { invoke?() }
}

@MainActor final class LabPopup: NSPopUpButton {
    var selected: ((Int) -> Void)?
    convenience init(_ items: [String], index: Int = 0, selected: @escaping (Int) -> Void) {
        self.init(frame: .zero, pullsDown: false)
        addItems(withTitles: items)
        selectItem(at: index)
        target = self
        action = #selector(changed)
        self.selected = selected
    }
    @objc private func changed() { selected?(indexOfSelectedItem) }
}

@MainActor final class LabSlider: NSSlider {
    var updated: ((Double) -> Void)?
    convenience init(value: Double, range: ClosedRange<Double>, updated: @escaping (Double) -> Void) {
        self.init(value: value, minValue: range.lowerBound, maxValue: range.upperBound, target: nil, action: nil)
        self.updated = updated
        target = self
        action = #selector(changed)
        isContinuous = true
    }
    @objc private func changed() { updated?(doubleValue) }
}

@MainActor func labLabel(_ text: String, size: CGFloat = 12, color: NSColor = .labelColor) -> NSTextField {
    let label = NSTextField(wrappingLabelWithString: text)
    label.font = .systemFont(ofSize: size)
    label.textColor = color
    label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
    return label
}

@MainActor func verticalStack(_ views: [NSView] = [], spacing: CGFloat = 10) -> NSStackView {
    let stack = NSStackView(views: views)
    stack.orientation = .vertical
    stack.alignment = .leading
    stack.spacing = spacing
    return stack
}

@MainActor extension LabPage {
    func makeInspector() -> NSView {
        let stack = InspectorStack()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 18
        stack.edgeInsets = NSEdgeInsets(top: 18, left: 16, bottom: 24, right: 16)
        stack.addArrangedSubview(labLabel("PARAMETERS", size: 11, color: .secondaryLabelColor))
        for control in id.controls {
            switch control.kind {
            case .slider(let range):
                let label = labLabel("\(control.title)  \(String(format: "%.3g", value(control.key)))")
                let slider = LabSlider(value: value(control.key), range: range) { [weak self, weak label] value in
                    label?.stringValue = "\(control.title)  \(String(format: "%.3g", value))"
                    self?.set(control.key, value)
                }
                slider.setAccessibilityLabel(control.title)
                let row = verticalStack([label, slider], spacing: 5)
                stack.addArrangedSubview(row)
                slider.widthAnchor.constraint(equalTo: row.widthAnchor).isActive = true
                row.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -32).isActive = true
            case .toggle:
                let button = LabButton(control.title) {}
                button.setButtonType(.switch)
                button.state = flag(control.key) ? .on : .off
                button.invoke = { [weak self, weak button] in self?.set(control.key, button?.state == .on ? 1 : 0) }
                stack.addArrangedSubview(button)
            case .choice(let names):
                let popup = LabPopup(names, index: index(control.key)) { [weak self] value in self?.set(control.key, Double(value)) }
                popup.setAccessibilityLabel(control.title)
                let row = verticalStack([labLabel(control.title), popup], spacing: 5)
                stack.addArrangedSubview(row)
                row.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -32).isActive = true
                popup.widthAnchor.constraint(equalTo: row.widthAnchor).isActive = true
            case .action:
                let button = LabButton(control.title) { [weak self] in self?.perform(control.key) }
                stack.addArrangedSubview(button)
            case .heading:
                stack.addArrangedSubview(labLabel(control.title, size: 11, color: .secondaryLabelColor))
            }
        }
        let note = labLabel(
            "Drag positions survive parameter changes and playback. Option-drag moves the enclosing group. Reset restores the default scene and positions.",
            color: .secondaryLabelColor
        )
        stack.addArrangedSubview(note)
        note.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -32).isActive = true
        return stack
    }
}

@MainActor private final class InspectorStack: NSStackView {
    override var isFlipped: Bool { true }
}
