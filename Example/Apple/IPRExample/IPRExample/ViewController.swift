//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

@MainActor final class ViewController: NSSplitViewController, NSTableViewDataSource, NSTableViewDelegate, NSToolbarDelegate {
    private let table = NSTableView()
    private var rows: [PageID?] = []
    private var headers: [Int: String] = [:]
    private let canvas = NSView()
    private let inspector = NSScrollView()
    private let titleLabel = labLabel("", size: 24)
    private let explanation = labLabel("", size: 13, color: .secondaryLabelColor)
    private let expected = labLabel("", size: 12)
    private let stats = labLabel("", size: 11, color: .secondaryLabelColor)
    private let toolbar = NSStackView()
    private let driver = AnimationDriver()
    private(set) var page: LabPage?
    private var host: NSView?
    private var diagnostic: DiagnosticHost?
    private var comparison: HostView?
    private var initializedWindow = false
    private var selectedScale: CGFloat?
    private var playButton: LabButton?
    private var presetPopup: LabPopup?

    override func viewDidLoad() {
        super.viewDidLoad()
        buildSidebar()
        let center = NSViewController()
        center.view = NSView()
        let centerStack = verticalStack(
            [
                titleLabel, explanation, toolbar, canvas,
                labLabel("EXPECTED BEHAVIOR", size: 10, color: .secondaryLabelColor), expected,
                labLabel("LIVE READOUT", size: 10, color: .secondaryLabelColor), stats,
            ],
            spacing: 12
        )
        centerStack.translatesAutoresizingMaskIntoConstraints = false
        center.view.addSubview(centerStack)
        NSLayoutConstraint.activate([
            centerStack.leadingAnchor.constraint(equalTo: center.view.leadingAnchor, constant: 22),
            centerStack.trailingAnchor.constraint(equalTo: center.view.trailingAnchor, constant: -22),
            centerStack.topAnchor.constraint(equalTo: center.view.safeAreaLayoutGuide.topAnchor, constant: 22),
            centerStack.bottomAnchor.constraint(equalTo: center.view.bottomAnchor, constant: -18),
            canvas.heightAnchor.constraint(greaterThanOrEqualToConstant: 320),
            stats.heightAnchor.constraint(equalToConstant: 106),
        ])
        for item in [titleLabel, explanation, canvas, expected, stats] {
            item.widthAnchor.constraint(equalTo: centerStack.widthAnchor).isActive = true
        }
        titleLabel.font = .systemFont(ofSize: 24, weight: .semibold)
        stats.font = .monospacedSystemFont(ofSize: 10, weight: .regular)
        stats.isSelectable = true
        canvas.wantsLayer = true
        canvas.layer?.backgroundColor = NSColor(calibratedWhite: 0.10, alpha: 1).cgColor
        canvas.layer?.cornerRadius = 8
        canvas.layer?.masksToBounds = true
        canvas.setContentHuggingPriority(.defaultLow, for: .vertical)
        toolbar.orientation = .horizontal
        toolbar.spacing = 8
        let centerItem = NSSplitViewItem(viewController: center)
        centerItem.minimumThickness = 610
        addSplitViewItem(centerItem)
        let inspectorController = NSViewController()
        inspectorController.view = inspector
        inspector.hasVerticalScroller = true
        inspector.drawsBackground = false
        let inspectorItem = NSSplitViewItem(viewController: inspectorController)
        inspectorItem.minimumThickness = 250
        inspectorItem.maximumThickness = 380
        addSplitViewItem(inspectorItem)
        let arguments = ProcessInfo.processInfo.arguments
        let initial: PageID
        if let index = arguments.firstIndex(of: "--page"), index + 1 < arguments.count,
            let id = PageID(rawValue: arguments[index + 1])
        {
            initial = id
        } else {
            initial = .composition
        }
        select(initial)
        if let index = arguments.firstIndex(of: "--preset"), index + 1 < arguments.count, let preset = Int(arguments[index + 1]),
            initial.presets.indices.contains(preset)
        {
            applyPreset(preset)
        }
    }

    override func viewDidAppear() {
        super.viewDidAppear()
        if page == nil {
            select(table.selectedRow >= 0 ? rows[table.selectedRow] ?? .composition : .composition)
        }
        if !initializedWindow, let window = view.window {
            initializedWindow = true
            window.title = page?.id.title ?? "IPR Engine Test Lab"
            window.subtitle = "IPR Engine Test Lab"
            window.styleMask.insert(.fullSizeContentView)
            window.toolbarStyle = .unified
            let windowToolbar = NSToolbar(identifier: "EngineLabToolbar")
            windowToolbar.delegate = self
            windowToolbar.displayMode = .iconOnly
            window.toolbar = windowToolbar
            windowToolbar.isVisible = true
            window.minSize = CGSize(width: 1130, height: 780)
            window.setContentSize(CGSize(width: 1240, height: 880))
            window.center()
            window.setFrameAutosaveName("IPRExampleLab")
        }
    }

    override func viewWillDisappear() {
        super.viewWillDisappear()
        driver.stop()
        page?.teardown()
        diagnostic?.stop()
        page = nil
        host?.removeFromSuperview()
        host = nil
        diagnostic = nil
        comparison = nil
        driver.tick = nil
        inspector.documentView = nil
    }

    private func buildSidebar() {
        splitView.isVertical = true
        var previous = ""
        for id in PageID.allCases {
            if id.category != previous {
                headers[rows.count] = id.category
                rows.append(nil)
                previous = id.category
            }
            rows.append(id)
        }
        table.addTableColumn(NSTableColumn(identifier: NSUserInterfaceItemIdentifier("page")))
        table.headerView = nil
        table.dataSource = self
        table.delegate = self
        table.style = .sourceList
        table.rowSizeStyle = .medium
        table.backgroundColor = .clear
        table.focusRingType = .none
        table.setAccessibilityLabel("Engine test pages")
        let scroll = NSScrollView()
        scroll.drawsBackground = false
        scroll.borderType = .noBorder
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        let controller = NSViewController()
        controller.view = scroll
        let item = NSSplitViewItem(sidebarWithViewController: controller)
        item.minimumThickness = 210
        item.maximumThickness = 290
        item.canCollapse = true
        addSplitViewItem(item)
    }

    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }
    func tableView(_ tableView: NSTableView, shouldSelectRow row: Int) -> Bool { rows[row] != nil }
    func tableView(_ tableView: NSTableView, isGroupRow row: Int) -> Bool { rows[row] == nil }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let label = NSTextField(labelWithString: rows[row]?.title ?? headers[row] ?? "")
        label.font = .systemFont(ofSize: rows[row] == nil ? 11 : 13, weight: rows[row] == nil ? .semibold : .regular)
        label.textColor = rows[row] == nil ? .secondaryLabelColor : .labelColor
        let cell = NSTableCellView()
        cell.addSubview(label)
        cell.textField = label
        label.translatesAutoresizingMaskIntoConstraints = false
        if let id = rows[row] {
            let icon = NSImageView(image: NSImage(systemSymbolName: id.symbol, accessibilityDescription: nil) ?? NSImage())
            icon.contentTintColor = .controlAccentColor
            icon.translatesAutoresizingMaskIntoConstraints = false
            cell.addSubview(icon)
            cell.imageView = icon
            NSLayoutConstraint.activate([
                icon.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 4),
                icon.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
                icon.widthAnchor.constraint(equalToConstant: 18),
                icon.heightAnchor.constraint(equalToConstant: 18),
            ])
        }
        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: rows[row] == nil ? 4 : 30),
            label.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -4),
            label.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
        ])
        return cell
    }
    func tableViewSelectionDidChange(_ notification: Notification) {
        if table.selectedRow >= 0, let id = rows[table.selectedRow], id != page?.id { select(id) }
    }

    func select(_ id: PageID) {
        driver.stop()
        driver.tick = nil
        diagnostic?.stop()
        page?.teardown()
        canvas.subviews.forEach { $0.removeFromSuperview() }
        host = nil
        diagnostic = nil
        comparison = nil
        guard let device = MTLCreateSystemDefaultDevice() else {
            expected.stringValue = "A Metal-capable device is required to render IPR examples."
            return
        }
        let page = LabPage(id)
        self.page = page
        selectedScale = nil
        view.window?.title = id.title
        titleLabel.stringValue = id.title
        explanation.stringValue =
            id.explanation + " Drag elements to move them; Option-drag moves their group."
        expected.stringValue = id.expected
        if let index = rows.firstIndex(where: { $0 == id }) { table.selectRowIndexes(IndexSet(integer: index), byExtendingSelection: false) }
        if id.instrumented {
            let host = DiagnosticHost(root: page.root, device: device)
            host.tracksViewSize = id != .output
            host.resized = { [weak self, weak page] size in
                page?.resize(size)
                self?.updateStatus()
            }
            host.scaleChanged = { [weak self, weak page] scale in
                page?.renderScale = scale
                self?.updateStatus()
            }
            host.output.completed = { [weak self] in
                DispatchQueue.main.async { self?.updateStatus() }
            }
            diagnostic = host
            self.host = host
            if id == .output { buildComparisonLayout(host, page: page) } else { fillCanvas(host) }
            page.flush = { [weak host] in
                host?.renderer.setNeedsRedraw()
                host?.renderer.renderIfNeeded()
            }
        } else {
            let host = LabHostView(layer: page.root)
            host.resized = { [weak self, weak page] size in
                page?.resize(size)
                self?.updateStatus()
            }
            host.scaleChanged = { [weak self, weak page] scale in
                page?.renderScale = scale
                self?.updateStatus()
            }
            self.host = host
            fillCanvas(host)
        }
        let mouseInput = (host as? LabHostView)?.mouseInput ?? diagnostic?.mouseInput
        mouseInput?.interaction = page.interaction
        mouseInput?.root = page.root
        page.interaction.began = { [weak self] in
            self?.driver.stop()
            self?.playButton?.title = "Play"
        }
        page.interaction.changed = { [weak self] in
            self?.diagnostic?.renderer.renderIfNeeded()
            self?.updateStatus()
        }
        page.configureOutput = { [weak self] in self?.configureRenderer() }
        page.changed = { [weak self] in self?.updateStatus() }
        configureRenderer()
        buildToolbar()
        rebuildInspector()
        updateStatus()
        page.activate()
        driver.tick = { [weak page] delta in page?.step(delta) }
    }

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.toggleSidebar, .sidebarTrackingSeparator, .flexibleSpace]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        toolbarDefaultItemIdentifiers(toolbar)
    }

    func toolbar(_ toolbar: NSToolbar, itemForItemIdentifier identifier: NSToolbarItem.Identifier, willBeInsertedIntoToolbar flag: Bool) -> NSToolbarItem? {
        if identifier == .sidebarTrackingSeparator {
            return NSTrackingSeparatorToolbarItem(identifier: identifier, splitView: splitView, dividerIndex: 0)
        }
        return NSToolbarItem(itemIdentifier: identifier)
    }

    private func fillCanvas(_ child: NSView) {
        child.translatesAutoresizingMaskIntoConstraints = false
        canvas.addSubview(child)
        NSLayoutConstraint.activate([
            child.leadingAnchor.constraint(equalTo: canvas.leadingAnchor), child.trailingAnchor.constraint(equalTo: canvas.trailingAnchor),
            child.topAnchor.constraint(equalTo: canvas.topAnchor), child.bottomAnchor.constraint(equalTo: canvas.bottomAnchor),
        ])
    }

    private func buildComparisonLayout(_ host: DiagnosticHost, page: LabPage) {
        let native = LabHostView(layer: page.refs["comparison"]!)
        native.mouseInput.interaction = page.interaction
        native.mouseInput.root = page.refs["comparison"]
        comparison = native
        let left = verticalStack([labLabel("CUSTOM OUTPUT", size: 10, color: .white), host])
        let right = verticalStack([labLabel("HOSTVIEW / SURFACEOUTPUT", size: 10, color: .white), native])
        let row = NSStackView(views: [left, right])
        row.orientation = .horizontal
        row.alignment = .top
        row.spacing = 12
        let scroll = NSScrollView()
        scroll.drawsBackground = false
        scroll.hasHorizontalScroller = true
        scroll.hasVerticalScroller = true
        let document = ComparisonDocument(frame: CGRect(x: 0, y: 0, width: page.value("width") * 2 + 36, height: page.value("height") + 60))
        row.translatesAutoresizingMaskIntoConstraints = false
        document.addSubview(row)
        NSLayoutConstraint.activate([
            row.leadingAnchor.constraint(equalTo: document.leadingAnchor, constant: 12), row.topAnchor.constraint(equalTo: document.topAnchor, constant: 28),
        ])
        scroll.documentView = document
        fillCanvas(scroll)
        for child in [host, native] {
            child.translatesAutoresizingMaskIntoConstraints = false
            child.widthAnchor.constraint(equalToConstant: page.value("width")).isActive = true
            child.heightAnchor.constraint(equalToConstant: page.value("height")).isActive = true
        }
    }

    private func configureRenderer() {
        guard let page else { return }
        let scale = selectedScale ?? view.window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 1
        page.renderScale = scale
        (host as? HostView)?.overrideRenderScale = selectedScale
        diagnostic?.scaleOverride = selectedScale
        if page.id == .output, let diagnostic {
            diagnostic.output.sampleable = page.flag("sampleable")
            // Rebuild only the two view wrappers after a scenario/size change; the primary renderer remains observable.
            canvas.subviews.forEach { $0.removeFromSuperview() }
            buildComparisonLayout(diagnostic, page: page)
            comparison?.overrideRenderScale = selectedScale
            diagnostic.renderer.setNeedsRedraw()
        }
    }

    private func buildToolbar() {
        toolbar.arrangedSubviews.forEach {
            toolbar.removeArrangedSubview($0)
            $0.removeFromSuperview()
        }
        guard let page else { return }
        let preset = LabPopup(page.id.presets.map(\.title)) { [weak self] index in self?.applyPreset(index) }
        preset.setAccessibilityLabel("Scenario preset")
        preset.widthAnchor.constraint(lessThanOrEqualToConstant: 230).isActive = true
        presetPopup = preset
        toolbar.addArrangedSubview(preset)
        toolbar.addArrangedSubview(
            LabButton("Reset") { [weak self, weak preset] in
                self?.driver.stop()
                self?.playButton?.title = "Play"
                preset?.selectItem(at: 0)
                self?.page?.reset()
                self?.rebuildInspector()
            }
        )
        if page.id.animated {
            let play = LabButton("Play") { [weak self] in
                guard let self else { return }
                if driver.isRunning {
                    driver.stop()
                    playButton?.title = "Play"
                } else {
                    driver.start(in: canvas)
                    playButton?.title = "Pause"
                }
            }
            playButton = play
            toolbar.addArrangedSubview(play)
            toolbar.addArrangedSubview(
                LabButton("Step") { [weak self] in
                    self?.driver.stop()
                    self?.playButton?.title = "Play"
                    self?.page?.step()
                }
            )
        }
        let scale = LabPopup(["Auto scale", "1×", "1.25×", "1.5×", "2×"]) { [weak self] index in
            self?.selectedScale = [nil, 1, 1.25, 1.5, 2][index]
            self?.configureRenderer()
            self?.updateStatus()
        }
        scale.setAccessibilityLabel("Render scale")
        toolbar.addArrangedSubview(scale)
    }

    private func applyPreset(_ index: Int) {
        driver.stop()
        playButton?.title = "Play"
        presetPopup?.selectItem(at: index)
        page?.applyPreset(index)
        rebuildInspector()
    }

    private func rebuildInspector() {
        guard let page else { return }
        let content = page.makeInspector()
        content.translatesAutoresizingMaskIntoConstraints = false
        inspector.documentView = content
        content.widthAnchor.constraint(equalTo: inspector.contentView.widthAnchor).isActive = true
    }

    private func updateStatus() {
        guard let page else { return }
        var text = "\(page.id.rawValue)  ·  render scale \(String(format: "%.2f", page.renderScale))×"
        if let output = diagnostic?.output {
            text += "  ·  frames \(output.frameCount)  ·  CPU wall \(String(format: "%.2f", output.durationMS)) ms"
            if let texture = output.texture {
                text += "\nOutput: \(texture.width) × \(texture.height) px"
                if let pixel = output.pixel(x: texture.width / 2, y: texture.height / 2) {
                    text += String(format: "  ·  center RGBA (%.3f, %.3f, %.3f, %.3f)", pixel.x, pixel.y, pixel.z, pixel.w)
                }
            }
        } else {
            text += "  ·  HostView / SurfaceOutput"
        }
        let detail = page.diagnosticText
        if !detail.isEmpty { text += "\n" + detail.replacingOccurrences(of: "\n\n", with: "\n") }
        stats.stringValue = text
    }
}

@MainActor private final class ComparisonDocument: NSView {
    override var isFlipped: Bool { true }
}
