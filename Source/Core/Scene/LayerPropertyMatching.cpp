//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/Layer.h"
#include <algorithm>
#include <stdexcept>

namespace ipr {
namespace {

void validateProperties(LayerProperty properties) {
    if ((static_cast<uint32_t>(properties) & ~static_cast<uint32_t>(LayerProperty::All)) != 0) {
        throw std::invalid_argument("Unknown layer property match selection");
    }
}

bool contains(LayerProperty properties, LayerProperty property) {
    return (properties & property) != LayerProperty::None;
}

} // namespace

struct Layer::PropertyMatch {
    std::weak_ptr<Layer> source;
    LayerProperty property;

    ~PropertyMatch() {
        if (const auto layer = source.lock()) {
            layer->propertyObservers_.remove(this);
        }
    }
};

std::shared_ptr<Layer> Layer::propertyMatchSource(LayerProperty property) const {
    validateProperties(property);
    const auto bits = static_cast<uint32_t>(property);
    if (bits == 0 || (bits & (bits - 1)) != 0) {
        throw std::invalid_argument("Query requires exactly one layer property");
    }
    for (const auto &match : propertyMatches_) {
        if (match->property == property) {
            return match->source.lock();
        }
    }
    return nullptr;
}

void Layer::setPropertyMatch(const std::shared_ptr<Layer> &source, LayerProperty properties) {
    validateProperties(properties);
    if (!source) {
        throw std::invalid_argument("Property matching requires a source layer");
    }
    if (properties == LayerProperty::None) {
        return;
    }
    const auto lifetime = shared_from_this();
    // Validate every selected dependency before changing any existing
    // declaration.
    for (uint32_t bit = 1; bit <= static_cast<uint32_t>(LayerProperty::All); bit <<= 1) {
        const auto property = static_cast<LayerProperty>(bit);
        if (!contains(properties, property)) {
            continue;
        }
        for (auto current = source; current; current = current->propertyMatchSource(property)) {
            if (current.get() == this) {
                throw std::invalid_argument("Layer property matching cannot create a cycle");
            }
        }
    }
    std::vector<std::shared_ptr<PropertyMatch>> additions;
    for (uint32_t bit = 1; bit <= static_cast<uint32_t>(LayerProperty::All); bit <<= 1) {
        const auto property = static_cast<LayerProperty>(bit);
        if (!contains(properties, property) || propertyMatchSource(property) == source) {
            continue;
        }
        auto match = std::make_shared<PropertyMatch>();
        match->source = source;
        match->property = property;
        additions.push_back(match);
    }
    propertyMatches_.reserve(propertyMatches_.size() + additions.size());
    for (const auto &match : additions) {
        const std::weak_ptr<Layer> target = lifetime;
        const std::weak_ptr<PropertyMatch> weakMatch = match;
        source->propertyObservers_.set(match.get(), [target, weakMatch](LayerProperty changed) {
            const auto match = weakMatch.lock();
            const auto layer = target.lock();
            if (layer && match && contains(changed, match->property)) {
                layer->applyPropertyMatch(match);
            }
        });
    }
    for (const auto &match : additions) {
        removePropertyMatches(match->property);
        propertyMatches_.push_back(match);
    }
    for (const auto &match : additions) {
        applyPropertyMatch(match);
    }
}

void Layer::removePropertyMatches(LayerProperty properties) {
    validateProperties(properties);
    std::erase_if(propertyMatches_, [&](const auto &match) { return contains(properties, match->property); });
}

void Layer::applyPropertyMatch(const std::shared_ptr<PropertyMatch> &match) {
    // Earlier synchronous callbacks may have removed or replaced this
    // declaration.
    if (std::find(propertyMatches_.begin(), propertyMatches_.end(), match) == propertyMatches_.end()) {
        return;
    }
    const auto source = match->source.lock();
    if (!source) {
        return;
    }
    switch (match->property) {
        case LayerProperty::Bounds:
            setBounds(source->bounds());
            break;
        case LayerProperty::Position:
            setPosition(source->position());
            break;
        case LayerProperty::AnchorPoint:
            setAnchorPoint(source->anchorPoint());
            break;
        case LayerProperty::Transform:
            setTransform(source->transform());
            setFlipsHorizontalAxis(source->flipsHorizontalAxis());
            break;
        case LayerProperty::Opacity:
            setOpacity(source->opacity());
            break;
        case LayerProperty::CornerRadii:
            if (source->hasExplicitCornerRadii()) {
                setCornerRadii(source->cornerRadii());
            } else {
                setCornerRadius(source->cornerRadius());
            }
            break;
        case LayerProperty::CornerCurve:
            setCornerCurve(source->cornerCurve());
            break;
        case LayerProperty::ClipToBounds:
            setClipToBounds(source->clipToBounds());
            break;
        case LayerProperty::CompositesInParent:
            setCompositesInParent(source->compositesInParent());
            break;
        case LayerProperty::CompositingMode:
            setCompositingMode(source->compositingMode());
            break;
        case LayerProperty::IsolatesCompositing:
            setIsolatesCompositing(source->isolatesCompositing());
            break;
        case LayerProperty::ContentGravity:
            setContentGravity(source->contentGravity());
            break;
        case LayerProperty::MinificationFilter:
            setMinificationFilter(source->minificationFilter());
            break;
        case LayerProperty::MagnificationFilter:
            setMagnificationFilter(source->magnificationFilter());
            break;
        case LayerProperty::MeshTransform:
            setMeshTransform(source->meshTransform());
            break;
        case LayerProperty::None:
        case LayerProperty::All:
            break;
    }
}

} // namespace ipr
