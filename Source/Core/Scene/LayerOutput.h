//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/LayerContent.h"
#include "Diagnostics/Diagnostics.h"

namespace ipr {
enum class LayerOutputUpdateMode { Live, Manual };

class LayerOutput {
public:
    explicit LayerOutput(std::shared_ptr<Layer> source, LayerOutputUpdateMode mode = LayerOutputUpdateMode::Live)
        : LayerOutput(std::move(source), mode, nextRenderID()) {}
    /// The render copy of an output with `renderID`, reading `source`'s render copy.
    LayerOutput(std::shared_ptr<Layer> source, LayerOutputUpdateMode mode, uint64_t renderID)
        : renderID_(renderID), source_(source), mode_(mode) {
        if (source) {
            source->addRenderingObserver(this, [this](Layer &, LayerChange) {
                if (mode_ == LayerOutputUpdateMode::Live && !notifying_) {
                    notifying_ = true;
                    observers_.notify();
                    notifying_ = false;
                }
            });
        }
    }
    ~LayerOutput() {
        if (auto source = source_.lock()) {
            source->removeRenderingObserver(this);
        }
    }
    /// A process-unique identity; the render copy of an output keeps its model's.
    uint64_t renderID() const { return renderID_; }
    std::shared_ptr<Layer> sourceLayer() const { return source_.lock(); }
    LayerOutputUpdateMode updateMode() const { return mode_; }
    uint64_t updateRevision() const { return revision_; }
    void requestUpdate() {
        ++revision_;
        observers_.notify();
    }
    void addObserver(const void *owner, std::function<void()> callback) { observers_.set(owner, std::move(callback)); }
    void removeObserver(const void *owner) { observers_.remove(owner); }
    std::optional<Size> capturedSize() const { return capturedSize_; }
    /// The size of the result last captured, in the source's points. Only a manual output's content
    /// takes its size from it (`LayerOutputContent::contentSize`), so only then do the observers
    /// hear of a change; a live output's content follows the source's bounds, which notify through
    /// the source. Under a scale the captured size moves by a fraction of a point from frame to
    /// frame; reporting that for a live output asked a render thread for a second frame of every
    /// commit.
    void setCapturedSize(Size size) {
        if (capturedSize_ == size) {
            return;
        }
        capturedSize_ = size;
        if (mode_ == LayerOutputUpdateMode::Manual && !notifying_) {
            notifying_ = true;
            observers_.notify();
            notifying_ = false;
        }
    }
    bool requireSource(bool available) {
        if (available) {
            sourceGate_.reset();
        } else {
            sourceGate_.report(DiagnosticLevel::Error, "LayerOutput", "capture requires an original source instance in the current scene");
        }
        return available;
    }
    bool bindRenderer(const std::shared_ptr<void> &identity) {
        if (!bound_) {
            renderer_ = identity;
            bound_ = true;
        }
        const bool matches = renderer_.lock() == identity;
        if (!matches) {
            rendererGate_.report(DiagnosticLevel::Error, "LayerOutput", "output belongs to another renderer");
        }
        return matches;
    }
private:
    uint64_t renderID_;
    std::weak_ptr<Layer> source_;
    LayerOutputUpdateMode mode_;
    uint64_t revision_ = 0;
    ChangeObservers<> observers_;
    std::weak_ptr<void> renderer_;
    DiagnosticGate rendererGate_;
    DiagnosticGate sourceGate_;
    std::optional<Size> capturedSize_;
    bool bound_ = false;
    bool notifying_ = false;
};

class LayerOutputContent : public LayerContent {
public:
    explicit LayerOutputContent(std::shared_ptr<LayerOutput> output) : output_(std::move(output)) {
        observeOutput();
    }
    /// The render copy of the content with `renderID`, showing `output`'s render copy.
    LayerOutputContent(std::shared_ptr<LayerOutput> output, uint64_t renderID)
        : LayerContent(renderID), output_(std::move(output)) {
        observeOutput();
    }
    ~LayerOutputContent() override {
        if (output_) {
            output_->removeObserver(this);
        }
    }
    const std::shared_ptr<LayerOutput> &output() const { return output_; }
    Size contentSize(double scale) override {
        const auto source = output_ ? output_->sourceLayer() : nullptr;
        if (output_ && output_->updateMode() == LayerOutputUpdateMode::Manual && output_->capturedSize()) {
            size_ = *output_->capturedSize();
        } else if (source) {
            size_ = source->bounds().size;
        }
        return {size_.width * scale, size_.height * scale};
    }
private:
    void observeOutput() {
        if (output_) {
            output_->addObserver(this, [this] { didChange(); });
        }
    }

    std::shared_ptr<LayerOutput> output_;
    Size size_;
};
} // namespace ipr
