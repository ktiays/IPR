//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Path/PathGeometry.h"
#include "Path/PathStroke.h"
#include "Path/PathTopology.h"
#include "Scene/Layer.h"
#include <functional>
#include <optional>

namespace ipr {
enum class PathErrorCode { PrecisionUnattainable = 1, CoordinateRange = 2, InvalidInput = 3, NoncanonicalResult = 4 };
struct PathError {
    PathErrorCode code;
    std::string message;
};
class Path {
public:
    Path() = default;
    explicit Path(path::Data data) : data_(std::move(data)) {}
    static Path rectangle(Rect rect);
    static Path ellipse(Rect rect);
    static Path roundedRectangle(Rect rect, double cornerRadius);
    static constexpr double defaultTolerance = 0.01;
    const path::Data &data() const { return data_; }
    uint64_t revision() const { return revision_; }
    void moveToPoint(path::Vec2 point) {
        data_.moveTo(point);
        ++revision_;
    }
    void addLineToPoint(path::Vec2 point) {
        data_.lineTo(point);
        ++revision_;
    }
    void addQuadCurveToPoint(path::Vec2 point, path::Vec2 control) {
        data_.quadTo(control, point);
        ++revision_;
    }
    void addCurveToPoint(path::Vec2 point, path::Vec2 first, path::Vec2 second) {
        data_.cubicTo(first, second, point);
        ++revision_;
    }
    void closeSubpath() {
        data_.close();
        ++revision_;
    }
    void appendPath(const Path &path) {
        data_.append(path.data_);
        ++revision_;
    }
    void removeAllPoints() {
        data_ = {};
        ++revision_;
    }
    bool empty() const { return data_.empty(); }
    size_t elementCount() const { return data_.verbs.size(); }
    std::optional<Rect> boundingBox() const;
    void enumerateElements(const std::function<bool(path::Verb, const path::Vec2 *, size_t)> &visit) const;
    void applyTransform(double a, double b, double c, double d, double tx, double ty) {
        data_.transform(a, b, c, d, tx, ty);
        ++revision_;
    }
    std::optional<Path> booleanWithPath(const Path *other, path::BooleanOperation operation, path::FillRule rule, double tolerance, PathError *error) const;
    std::optional<Path> strokedOutline(const path::StrokeStyle *style, double tolerance, PathError *error) const;
private:
    path::Data data_;
    uint64_t revision_ = 0;
};
} // namespace ipr
