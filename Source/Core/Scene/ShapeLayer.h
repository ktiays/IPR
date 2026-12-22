//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Layer.h"
#include "Scene/Color.h"
#include "Path/PathCache.h"
#include <cstring>
#include <optional>

namespace ipr {



class ShapeLayer : public Layer {
public:
    ShapeLayer() = default;
    bool hasIntrinsicContent() const override { return true; }
    std::shared_ptr<Layer> makeRenderCopy() const override {
        return std::shared_ptr<Layer>(new ShapeLayer(RenderCopy{renderID()}));
    }
    void copyRenderState(const Layer &source) override {
        Layer::copyRenderState(source);
        const auto &shape = static_cast<const ShapeLayer &>(source);
        if (!identicalPaths(path_, shape.path_)) {
            setPath(shape.path_);
        }
        setFillRule(shape.fillRule_);
        setFills(shape.fills_);
        setFillColor(shape.fillColor_);
        setStrokeColor(shape.strokeColor_);
        setStroke(shape.stroke_);
    }
    const std::optional<path::Data> &pathData() const { return path_; }
    path::FillRule fillRule() const { return fillRule_; }
    bool fills() const { return fills_; }
    Color fillColor() const { return fillColor_; }
    Color strokeColor() const { return strokeColor_; }
    const std::optional<path::StrokeStyle> &stroke() const { return stroke_; }
    uint64_t geometryRevision() const { return geometryRevision_; }
    /// The fill color when the shape draws that one color over all of its bounds: it fills a
    /// single axis-aligned rectangle that covers the bounds, with a visible color and no stroke.
    /// Such content is uniform, so renderers draw it from a small solid raster stretched over
    /// the bounds instead of rasterizing the path at the layer's pixel size.
    std::optional<Color> uniformFillColor() const {
        if (!path_ || !fills_ || stroke_ || fillColor_.alpha <= 0) {
            return std::nullopt;
        }
        const auto &verbs = path_->verbs;
        const auto &points = path_->points;
        // Move, three or four lines, and an optional close.
        size_t lines = 0;
        for (size_t index = 1; index < verbs.size(); ++index) {
            if (verbs[index] == path::Verb::Line && lines < 4) {
                ++lines;
            } else if (!(verbs[index] == path::Verb::Close && index + 1 == verbs.size())) {
                return std::nullopt;
            }
        }
        if (verbs.empty() || verbs.front() != path::Verb::Move || lines < 3 || points.size() != lines + 1) {
            return std::nullopt;
        }
        if (lines == 4 && (points[4].x != points[0].x || points[4].y != points[0].y)) {
            return std::nullopt;
        }
        // Four distinct corners of the bounding box, each edge horizontal or vertical.
        path::Vec2 minimum;
        path::Vec2 maximum;
        if (!path_->boundingBox(minimum, maximum)) {
            return std::nullopt;
        }
        for (size_t index = 0; index < 4; ++index) {
            const auto &from = points[index];
            const auto &to = points[(index + 1) % 4];
            if ((from.x == to.x) == (from.y == to.y)) {
                return std::nullopt;
            }
            if ((from.x != minimum.x && from.x != maximum.x) || (from.y != minimum.y && from.y != maximum.y)) {
                return std::nullopt;
            }
            for (size_t other = 0; other < index; ++other) {
                if (points[other].x == from.x && points[other].y == from.y) {
                    return std::nullopt;
                }
            }
        }
        const Rect bounds = this->bounds();
        if (minimum.x > bounds.origin.x || minimum.y > bounds.origin.y ||
            maximum.x < bounds.origin.x + bounds.size.width || maximum.y < bounds.origin.y + bounds.size.height) {
            return std::nullopt;
        }
        return fillColor_;
    }
    size_t topologyPreparationCount() const { return topologies_.preparationCount(); }
    void setPath(std::optional<path::Data> data) {
        path_ = std::move(data);
        geometryDidChange();
    }
    void setFillRule(path::FillRule rule) {
        if (fillRule_ == rule) {
            return;
        }
        fillRule_ = rule;
        geometryDidChange();
    }
    void setFills(bool fills) {
        if (fills_ == fills) {
            return;
        }
        fills_ = fills;
        geometryDidChange();
    }
    void setFillColor(Color color) {
        if (fillColor_ == color) {
            return;
        }
        fillColor_ = color;
        setNeedsContentUpdate();
    }
    void setStrokeColor(Color color) {
        if (strokeColor_ == color) {
            return;
        }
        strokeColor_ = color;
        setNeedsContentUpdate();
    }
    void setStroke(std::optional<path::StrokeStyle> stroke) {
        if (stroke_ == stroke) {
            return;
        }
        stroke_ = std::move(stroke);
        geometryDidChange();
    }
    bool setBounds(Rect bounds) override {
        if (!Layer::setBounds(bounds)) {
            return false;
        }
        setNeedsContentUpdate();
        return true;
    }
    std::shared_ptr<const path::PathTopology> topology(double scale) const {
        if (!path_) {
            return nullptr;
        }
        path::TopologyRequest request;
        request.fill = fills_;
        request.fillRule = fillRule_ == path::FillRule::EvenOdd ? path::FillRule::EvenOdd : path::FillRule::NonZero;
        request.stroke = stroke_.has_value();
        if (stroke_) {
            request.strokeStyle = *stroke_;
        }
        request.unionSet = false;
        request.separateSets = true;
        return topologies_.get(*path_, geometryRevision_, 0, scale, request, path::PreparationPolicy());
    }
protected:
    explicit ShapeLayer(RenderCopy copy) : Layer(copy) {}

private:
    /// Bit for bit, so a path with a NaN coordinate equals itself.
    static bool identicalPaths(const std::optional<path::Data> &a, const std::optional<path::Data> &b) {
        if (a.has_value() != b.has_value()) {
            return false;
        }
        if (!a) {
            return true;
        }
        return a->verbs == b->verbs && a->points.size() == b->points.size() &&
            std::memcmp(a->points.data(), b->points.data(), a->points.size() * sizeof(path::Vec2)) == 0;
    }
    void geometryDidChange() {
        topologies_.clear();
        ++geometryRevision_;
        setNeedsContentUpdate();
    }
    std::optional<path::Data> path_;
    path::FillRule fillRule_ = path::FillRule::NonZero;
    bool fills_ = true;
    Color fillColor_;
    Color strokeColor_;
    std::optional<path::StrokeStyle> stroke_;
    uint64_t geometryRevision_ = 0;
    mutable path::PathTopologyCache topologies_;
};

} // namespace ipr
