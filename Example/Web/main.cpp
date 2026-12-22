//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// A browser host for IPR's WebGPU and WebGL 2 backends (Documentation/Backends.md): it
// requests a device, draws an animated gallery of layer effects into the page's canvas, and follows the
// canvas's size and the display's pixel ratio. Each tile shows one capability the backend executes:
// corner curves, layer and image shadows, shape paths, images clipped by a rounded container, group
// opacity with a color matrix, a perspective transform, a Gaussian blur, a backdrop blur, a variable blur,
// a signed distance field, Liquid Glass over a backdrop, and the pointwise filters. The page draws the
// tile captions over the canvas from the rectangles this host reports.

#include "Diagnostics/Diagnostics.h"
#include "Path/Path.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/Layer.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/ShapeLayer.h"
#include "Scene/VariableBlurFilter.h"
#if defined(IPR_DEMO_WEBGL)
#include "WebGL/Device.h"
#include "WebGL/LayerRenderer.h"
#include "WebGL/RenderOutput.h"
#else
#include "WebGPU/Device.h"
#include "WebGPU/LayerRenderer.h"
#include "WebGPU/RenderOutput.h"
#endif
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr const char *kCanvas = "#canvas";
constexpr double kMargin = 16;
constexpr double kCaptionHeight = 46;

// MARK: - Images

/// A procedural premultiplied BGRA8 image drawn by a per-pixel function of its normalized coordinates.
class ProceduralImage final : public ipr::ImageSource {
public:
    using Shader = std::function<ipr::Color(double, double)>;

    ProceduralImage(double width, double height, Shader shader) : size_{width, height}, shader_(std::move(shader)) {}

    ipr::Size pixelSize() const override {
        return size_;
    }

    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        pixels.resize(width * height * 4);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const ipr::Color color = shader_((x + 0.5) / double(width), (y + 0.5) / double(height));
                const auto channel = [&](float value) {
                    return static_cast<uint8_t>(std::lround(std::clamp(value * color.alpha, 0.0f, 1.0f) * 255));
                };
                uint8_t *texel = pixels.data() + (y * width + x) * 4;
                texel[0] = channel(color.blue);
                texel[1] = channel(color.green);
                texel[2] = channel(color.red);
                texel[3] = static_cast<uint8_t>(std::lround(std::clamp(color.alpha, 0.0f, 1.0f) * 255));
            }
        }
        return true;
    }

private:
    ipr::Size size_;
    Shader shader_;
};

/// A fully saturated color at `hue` in [0, 1).
ipr::Color hueColor(double hue, float alpha = 1) {
    const double sector = 6.0 * (hue - std::floor(hue));
    const auto channel = [&](double offset) {
        return static_cast<float>(std::clamp(std::abs(std::fmod(sector + offset, 6.0) - 3.0) - 1.0, 0.0, 1.0));
    };
    return {channel(0), channel(4), channel(2), alpha};
}

std::shared_ptr<ipr::ImageContent> image(double width, double height, ProceduralImage::Shader shader) {
    return std::make_shared<ipr::ImageContent>(std::make_shared<ProceduralImage>(width, height, std::move(shader)));
}

/// A hue sweep across that fades towards transparent downwards.
std::shared_ptr<ipr::ImageContent> gradientImage() {
    return image(256, 160, [](double u, double v) {
        return hueColor(u, static_cast<float>(1.0 - 0.75 * v));
    });
}

/// Diagonal stripes in a cycle of hues: the busy background the backdrop effects transform.
std::shared_ptr<ipr::ImageContent> stripesImage() {
    return image(256, 256, [](double u, double v) {
        const double band = std::floor((u + v) * 8);
        const ipr::Color color = hueColor(band / 7.0);
        const bool light = std::fmod(band, 2.0) == 0;
        const float mix = light ? 0.15f : 0.55f;
        return ipr::Color{
            color.red + (1 - color.red) * mix,
            color.green + (1 - color.green) * mix,
            color.blue + (1 - color.blue) * mix,
            1
        };
    });
}

/// A vertical alpha ramp, transparent at the top: the variable blur's mask.
std::shared_ptr<ipr::ImageContent> rampImage() {
    return image(8, 128, [](double, double v) {
        const double t = std::clamp((v - 0.15) / 0.7, 0.0, 1.0);
        return ipr::Color{0, 0, 0, static_cast<float>(t * t * (3 - 2 * t))};
    });
}

// MARK: - Geometry

/// A five-pointed star in a `size` × `size` box.
ipr::Path star(double size) {
    ipr::Path path;
    for (int point = 0; point < 10; ++point) {
        const double radius = (point % 2 == 0 ? 0.5 : 0.2) * size;
        const double angle = -M_PI / 2 + point * M_PI / 5;
        const ipr::path::Vec2 vertex{size / 2 + radius * std::cos(angle), size / 2 + radius * std::sin(angle)};
        if (point == 0) {
            path.moveToPoint(vertex);
        } else {
            path.addLineToPoint(vertex);
        }
    }
    path.closeSubpath();
    return path;
}

/// A sine wave across `width`, centred vertically in `height`, at `phase`.
ipr::Path wave(double width, double height, double phase) {
    ipr::Path path;
    const int steps = 48;
    for (int step = 0; step <= steps; ++step) {
        const double x = width * step / steps;
        const double y = height / 2 + height * 0.35 * std::sin(phase + 2.5 * M_PI * step / steps);
        if (step == 0) {
            path.moveToPoint({x, y});
        } else {
            path.addLineToPoint({x, y});
        }
    }
    return path;
}

/// A rotation about the x and y axes seen through a perspective projection at `distance` (`m34 = -1/d`).
ipr::Transform3D perspectiveRotation(double angleX, double angleY, double distance) {
    ipr::Transform3D perspective;
    perspective.m34 = -1 / distance;
    return perspective.rotated(angleX, 1, 0, 0).rotated(angleY, 0, 1, 0);
}

ipr::Transform3D rotation(double angle) {
    return ipr::Transform3D::rotation(angle, 0, 0, 1);
}

/// Places a layer by its centre and size, so transforms rotate it about its centre.
void place(ipr::Layer &layer, double centerX, double centerY, double width, double height) {
    layer.setBounds(ipr::Rect(0, 0, width, height));
    layer.setPosition({centerX, centerY});
}

double wobble(double seconds, double rate, double phase = 0) {
    return 0.5 + 0.5 * std::sin(seconds * rate + phase);
}

// MARK: - Layers

std::shared_ptr<ipr::Layer> solid(ipr::Color color, double cornerRadius = 0) {
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBackgroundColor(color);
    if (cornerRadius > 0) {
        layer->setCornerRadius(cornerRadius);
    }
    return layer;
}

std::shared_ptr<ipr::ShapeLayer> shape(ipr::Path path, ipr::Color fill) {
    auto layer = std::make_shared<ipr::ShapeLayer>();
    layer->setPath(path.data());
    layer->setFillColor(fill);
    return layer;
}

std::shared_ptr<ipr::SDFElementLayer> sdfElement(double cornerRadius) {
    auto element = std::make_shared<ipr::SDFElementLayer>();
    element->setCornerRadius(cornerRadius);
    element->setCornerCurve(ipr::CornerCurve::Continuous);
    return element;
}

/// The content area of a tile: below its caption, inset by the margin.
struct Area {
    double x;
    double y;
    double width;
    double height;
    double midX() const {
        return x + width / 2;
    }
    double midY() const {
        return y + height / 2;
    }
};

/// One capability: a rounded tile, its caption, and how it lays out and animates in the tile's space.
struct Tile {
    const char *title;
    const char *detail;
    std::shared_ptr<ipr::Layer> layer;
    std::function<void(Area)> layout;
    std::function<void(Area, double)> animate;
    Area area{};
};

/// A clipping container filling the tile with a moving striped background, for the backdrop effects.
struct Backdrop {
    std::shared_ptr<ipr::Layer> clip;
    std::shared_ptr<ipr::Layer> stripes;
    std::vector<std::shared_ptr<ipr::ShapeLayer>> balls;
};

Backdrop makeBackdrop(ipr::Layer &tile) {
    Backdrop backdrop;
    backdrop.clip = std::make_shared<ipr::Layer>();
    backdrop.clip->setCornerRadius(18);
    backdrop.clip->setCornerCurve(ipr::CornerCurve::Continuous);
    backdrop.clip->setClipToBounds(true);
    backdrop.stripes = std::make_shared<ipr::Layer>();
    backdrop.stripes->setContent(stripesImage());
    backdrop.clip->addSublayer(backdrop.stripes);
    const ipr::Color colors[] = {{0.10f, 0.12f, 0.20f, 1}, {1.0f, 1.0f, 1.0f, 1}, {0.98f, 0.30f, 0.45f, 1}};
    for (const ipr::Color &color : colors) {
        auto ball = shape(ipr::Path::ellipse(ipr::Rect(0, 0, 44, 44)), color);
        backdrop.balls.push_back(ball);
        backdrop.clip->addSublayer(ball);
    }
    tile.addSublayer(backdrop.clip);
    return backdrop;
}

void layoutBackdrop(Backdrop &backdrop, Area area) {
    backdrop.clip->setFrame(ipr::Rect(area.x, area.y, area.width, area.height));
}

void animateBackdrop(Backdrop &backdrop, Area area, double seconds) {
    const double width = area.width;
    const double height = area.height;
    const double side = std::max(width, height) + 256;
    const double travel = std::fmod(seconds * 24, 128.0);
    backdrop.stripes->setFrame(ipr::Rect(-128 + travel, -128 + travel, side, side));
    for (size_t index = 0; index < backdrop.balls.size(); ++index) {
        const double phase = index * 2.1;
        const double x = width * (0.15 + 0.7 * wobble(seconds, 0.7 + 0.2 * index, phase));
        const double y = height * (0.2 + 0.6 * wobble(seconds, 0.9 + 0.15 * index, phase + 1));
        backdrop.balls[index]->setFrame(ipr::Rect(x - 22, y - 22, 44, 44));
    }
}

// MARK: - Tiles

Tile cornerTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto circular = solid({0.99f, 0.60f, 0.22f, 1});
    circular->setCornerCurve(ipr::CornerCurve::Circular);
    auto continuous = solid({0.99f, 0.60f, 0.22f, 1});
    continuous->setCornerCurve(ipr::CornerCurve::Continuous);
    auto mixed = solid({0.36f, 0.62f, 1.0f, 1});
    tile->addSublayer(circular);
    tile->addSublayer(continuous);
    tile->addSublayer(mixed);
    auto sides = std::make_shared<double>(0);
    return {
        "Corner curves",
        "Circular, continuous, per-corner radii",
        tile,
        [=](Area area) {
            const double side = std::min((area.width - 2 * kMargin) / 3, area.height);
            *sides = side;
            const double y = area.midY() - side / 2;
            const double x = area.midX() - (side * 3 + kMargin * 2) / 2;
            circular->setFrame(ipr::Rect(x, y, side, side));
            continuous->setFrame(ipr::Rect(x + side + kMargin, y, side, side));
            mixed->setFrame(ipr::Rect(x + 2 * (side + kMargin), y, side, side));
        },
        [=](Area, double seconds) {
            const double radius = *sides * (0.08 + 0.38 * wobble(seconds, 1.1));
            circular->setCornerRadius(radius);
            continuous->setCornerRadius(radius);
            ipr::CornerRadii radii;
            radii.topLeft = *sides * 0.5 * wobble(seconds, 1.3);
            radii.topRight = *sides * 0.08;
            radii.bottomRight = *sides * 0.5 * wobble(seconds, 1.3, M_PI);
            radii.bottomLeft = *sides * 0.08;
            mixed->setCornerRadii(radii);
        },
    };
}

Tile shadowTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto card = solid({0.95f, 0.95f, 0.97f, 1}, 16);
    card->setCornerCurve(ipr::CornerCurve::Continuous);
    card->setShadowOpacity(0.6f);
    card->setShadowRadius(10);
    card->setShadowPathIsBounds(true);
    // Without a shadow path the shadow is the layer's own alpha, blurred and tinted (an image shadow).
    auto figure = shape(star(96), {1.0f, 0.84f, 0.25f, 1});
    figure->setShadowOpacity(0.9f);
    figure->setShadowColor(ipr::Color{0.55f, 0.25f, 1.0f, 1});
    figure->setShadowRadius(6);
    tile->addSublayer(card);
    tile->addSublayer(figure);
    return {
        "Shadows",
        "Bounds shadow, image shadow of a path",
        tile,
        [=](Area area) {
            const double side = std::min(area.width / 2 - kMargin * 2, area.height - kMargin);
            card->setFrame(ipr::Rect(area.midX() - side - kMargin, area.midY() - side / 2, side, side));
            figure->setFrame(ipr::Rect(area.midX() + kMargin, area.midY() - 48, 96, 96));
        },
        [=](Area, double seconds) {
            const ipr::Point offset{8 * std::cos(seconds * 1.2), 8 + 6 * std::sin(seconds * 1.2)};
            card->setShadowOffset(offset);
            figure->setShadowOffset(offset);
        },
    };
}

Tile pathTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto ring = shape(ipr::Path::ellipse(ipr::Rect(6, 6, 84, 84)), {0.30f, 0.80f, 0.47f, 0.3f});
    ring->setStrokeColor({0.30f, 0.80f, 0.47f, 1});
    ipr::path::StrokeStyle ringStyle;
    ringStyle.width = 8;
    ring->setStroke(ringStyle);
    auto line = std::make_shared<ipr::ShapeLayer>();
    line->setFills(false);
    line->setStrokeColor({0.36f, 0.62f, 1.0f, 1});
    ipr::path::StrokeStyle lineStyle;
    lineStyle.width = 5;
    lineStyle.cap = ipr::path::LineCap::Round;
    lineStyle.join = ipr::path::LineJoin::Round;
    line->setStroke(lineStyle);
    auto figure = shape(star(96), {1.0f, 0.42f, 0.38f, 1});
    tile->addSublayer(ring);
    tile->addSublayer(figure);
    tile->addSublayer(line);
    return {
        "Shape paths",
        "Fill, stroke, round caps and joins",
        tile,
        [=](Area area) {
            ring->setFrame(ipr::Rect(area.midX() - 96 - kMargin / 2, area.y, 96, 96));
            place(*figure, area.midX() + 48 + kMargin / 2, area.y + 48, 96, 96);
            line->setFrame(ipr::Rect(area.x, area.y + 96, area.width, std::max(0.0, area.height - 96)));
        },
        [=](Area area, double seconds) {
            line->setPath(wave(area.width, std::max(0.0, area.height - 96), seconds * 2.4).data());
            figure->setTransform(rotation(seconds * 0.6));
        },
    };
}

Tile imageTile() {
    auto tile = std::make_shared<ipr::Layer>();
    // The image overflows a rounded container that clips it: its corners are masked.
    auto clip = std::make_shared<ipr::Layer>();
    clip->setCornerRadius(28);
    clip->setCornerCurve(ipr::CornerCurve::Continuous);
    clip->setClipToBounds(true);
    clip->setBackgroundColor({0.2f, 0.21f, 0.26f, 1});
    auto picture = std::make_shared<ipr::Layer>();
    picture->setContent(gradientImage());
    clip->addSublayer(picture);
    tile->addSublayer(clip);
    return {
        "Images & clipping",
        "Image content masked by rounded corners",
        tile,
        [=](Area area) {
            clip->setFrame(ipr::Rect(area.x + kMargin, area.y, area.width - 2 * kMargin, area.height));
        },
        [=](Area area, double seconds) {
            const double width = area.width * 1.4;
            const double height = area.height * 1.4;
            const double x = -(width - (area.width - 2 * kMargin)) * wobble(seconds, 0.8);
            const double y = -(height - area.height) * wobble(seconds, 0.6, 1);
            picture->setFrame(ipr::Rect(x, y, width, height));
        },
    };
}

Tile groupTile() {
    auto tile = std::make_shared<ipr::Layer>();
    // A translucent group of overlapping squares: drawn offscreen and composited once, so the overlap is no
    // brighter than either square, then tinted by a hue-rotating color matrix.
    auto group = std::make_shared<ipr::Layer>();
    group->setOpacity(0.7);
    std::vector<std::shared_ptr<ipr::Layer>> squares;
    for (int index = 0; index < 3; ++index) {
        auto square = solid({1, 1, 1, 1}, 14);
        square->setCornerCurve(ipr::CornerCurve::Continuous);
        squares.push_back(square);
        group->addSublayer(square);
    }
    auto tint = std::make_shared<ipr::ColorMatrixFilter>();
    group->setFilters({tint});
    tile->addSublayer(group);
    return {
        "Group opacity & color matrix",
        "One offscreen group, hue-rotated",
        tile,
        [=](Area area) {
            const double side = std::min(area.width, area.height) * 0.62;
            group->setFrame(ipr::Rect(area.midX() - side * 0.8, area.midY() - side * 0.75, side * 1.6, side * 1.5));
            squares[0]->setFrame(ipr::Rect(0, 0, side, side));
            squares[1]->setFrame(ipr::Rect(side * 0.6, side * 0.1, side, side));
            squares[2]->setFrame(ipr::Rect(side * 0.3, side * 0.5, side, side));
        },
        [=](Area, double seconds) {
            const ipr::Color color = hueColor(seconds * 0.08);
            ipr::ColorMatrix matrix;
            matrix.m11 = color.red;
            matrix.m22 = color.green;
            matrix.m33 = color.blue;
            tint->setColorMatrix(matrix);
        },
    };
}

Tile perspectiveTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto card = solid({0.36f, 0.62f, 1.0f, 1}, 18);
    card->setCornerCurve(ipr::CornerCurve::Continuous);
    std::vector<std::shared_ptr<ipr::Layer>> rows;
    for (int index = 0; index < 3; ++index) {
        auto row = solid({1, 1, 1, 0.85f - 0.25f * index}, 6);
        rows.push_back(row);
        card->addSublayer(row);
    }
    auto badge = shape(ipr::Path::ellipse(ipr::Rect(0, 0, 36, 36)), {1.0f, 0.84f, 0.25f, 1});
    card->addSublayer(badge);
    tile->addSublayer(card);
    return {
        "3D transform",
        "Rotation through a perspective projection",
        tile,
        [=](Area area) {
            const double width = std::min(area.width * 0.6, 220.0);
            const double height = std::min(area.height * 0.92, width * 0.75);
            place(*card, area.midX(), area.midY(), width, height);
            for (size_t index = 0; index < rows.size(); ++index) {
                rows[index]->setFrame(ipr::Rect(16, 64 + index * 22.0, width * (0.8 - 0.15 * index) - 16, 12));
            }
            badge->setFrame(ipr::Rect(16, 16, 36, 36));
        },
        [=](Area, double seconds) {
            card->setTransform(perspectiveRotation(0.25 * std::sin(seconds * 0.9), 0.9 * std::sin(seconds * 0.7), 400));
        },
    };
}

Tile blurTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto group = std::make_shared<ipr::Layer>();
    std::vector<std::shared_ptr<ipr::ShapeLayer>> dots;
    for (int index = 0; index < 4; ++index) {
        auto dot = shape(ipr::Path::ellipse(ipr::Rect(0, 0, 64, 64)), hueColor(index / 4.0 + 0.02));
        dots.push_back(dot);
        group->addSublayer(dot);
    }
    auto blur = std::make_shared<ipr::BlurFilter>();
    group->setFilters({blur});
    tile->addSublayer(group);
    return {
        "Gaussian blur",
        "Blur filter with an animated radius",
        tile,
        [=](Area area) {
            group->setFrame(ipr::Rect(area.x, area.y, area.width, area.height));
            for (size_t index = 0; index < dots.size(); ++index) {
                const double x = area.width / 2 - 100 + index * 44.0;
                const double y = area.height / 2 - 32 + (index % 2 == 0 ? -14 : 14);
                dots[index]->setFrame(ipr::Rect(x, y, 64, 64));
            }
        },
        [=](Area, double seconds) {
            blur->setRadius(18 * wobble(seconds, 1.0, -M_PI / 2));
        },
    };
}

Tile backdropBlurTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto backdrop = std::make_shared<Backdrop>(makeBackdrop(*tile));
    // A frosted panel: what is behind it, blurred and lightened.
    auto panel = std::make_shared<ipr::BackdropLayer>();
    panel->setCornerRadius(20);
    panel->setCornerCurve(ipr::CornerCurve::Continuous);
    panel->setClipToBounds(true);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(14);
    auto lighten = std::make_shared<ipr::ColorAddFilter>();
    lighten->setColor({1, 1, 1, 0.18f});
    panel->setFilters({blur, lighten});
    tile->addSublayer(panel);
    return {
        "Backdrop blur",
        "Backdrop layer: captured, blurred, lightened",
        tile,
        [=](Area area) {
            layoutBackdrop(*backdrop, area);
            panel->setFrame(ipr::Rect(area.x + area.width * 0.18, area.y + area.height * 0.12, area.width * 0.64, area.height * 0.76));
        },
        [=](Area area, double seconds) {
            animateBackdrop(*backdrop, area, seconds);
        },
    };
}

Tile variableBlurTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto content = std::make_shared<ipr::Layer>();
    content->setCornerRadius(18);
    content->setCornerCurve(ipr::CornerCurve::Continuous);
    content->setClipToBounds(true);
    auto stripes = std::make_shared<ipr::Layer>();
    stripes->setContent(stripesImage());
    content->addSublayer(stripes);
    // The mask, a source sublayer kept out of composition: the blur grows with its alpha, downwards.
    auto mask = std::make_shared<ipr::Layer>();
    mask->setContent(rampImage());
    mask->setCompositesInParent(false);
    content->addSublayer(mask);
    auto blur = std::make_shared<ipr::VariableBlurFilter>();
    blur->setMask(mask);
    content->setFilters({blur});
    tile->addSublayer(content);
    return {
        "Variable blur",
        "Radius follows a mask layer's alpha",
        tile,
        [=](Area area) {
            content->setFrame(ipr::Rect(area.x, area.y, area.width, area.height));
            mask->setFrame(ipr::Rect(0, 0, area.width, area.height));
        },
        [=](Area area, double seconds) {
            const double side = std::max(area.width, area.height) + 256;
            const double travel = std::fmod(seconds * 20, 128.0);
            stripes->setFrame(ipr::Rect(-128 + travel, -128, side, side));
            blur->setRadius(4 + 8 * wobble(seconds, 0.9));
        },
    };
}

Tile fieldTile() {
    auto tile = std::make_shared<ipr::Layer>();
    // Elements of a signed distance field united with a smooth minimum, one subtracted; drawn through the
    // field's visualization effect.
    auto clip = std::make_shared<ipr::Layer>();
    clip->setCornerRadius(14);
    clip->setCornerCurve(ipr::CornerCurve::Continuous);
    clip->setClipToBounds(true);
    auto field = std::make_shared<ipr::SDFLayer>();
    field->setSmoothness(22);
    std::vector<std::shared_ptr<ipr::SDFElementLayer>> elements;
    for (int index = 0; index < 3; ++index) {
        auto element = sdfElement(index == 0 ? 20 : 32);
        elements.push_back(element);
        field->addSublayer(element);
    }
    auto hole = sdfElement(12);
    hole->setOperation(ipr::SDFElementOperation::Subtraction);
    field->addSublayer(hole);
    clip->addSublayer(field);
    tile->addSublayer(clip);
    return {
        "Signed distance field",
        "Smooth union and subtraction of elements",
        tile,
        [=](Area area) {
            clip->setFrame(ipr::Rect(area.x, area.y, area.width, area.height));
            field->setFrame(ipr::Rect(0, 0, area.width, area.height));
        },
        [=](Area area, double seconds) {
            const double cx = area.width / 2;
            const double cy = area.height / 2;
            elements[0]->setFrame(ipr::Rect(cx - 50, cy - 40, 100, 80));
            for (size_t index = 1; index < elements.size(); ++index) {
                const double angle = seconds * 0.9 + index * M_PI;
                const double reach = std::min(area.width, area.height * 1.6) * 0.32;
                const double x = cx + reach * std::cos(angle);
                const double y = cy + reach * 0.45 * std::sin(angle);
                elements[index]->setFrame(ipr::Rect(x - 32, y - 32, 64, 64));
            }
            const double size = 18 + 10 * wobble(seconds, 1.6);
            hole->setFrame(ipr::Rect(cx - size, cy - size, size * 2, size * 2));
        },
    };
}

Tile glassTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto backdrop = std::make_shared<Backdrop>(makeBackdrop(*tile));
    // Glass material over a backdrop: a backdrop layer whose glass background filter reads its shape from
    // a distance field. Two pills merge as they pass through each other.
    auto panel = std::make_shared<ipr::BackdropLayer>();
    auto field = std::make_shared<ipr::SDFLayer>();
    field->setEffect(ipr::SDFOutputEffect{});
    field->setSmoothness(28);
    field->setCompositesInParent(false);
    auto left = sdfElement(30);
    auto right = sdfElement(30);
    field->addSublayer(left);
    field->addSublayer(right);
    panel->addSublayer(field);
    auto glass = std::make_shared<ipr::GlassBackgroundFilter>();
    glass->setShape(field);
    ipr::GlassBackgroundInputs inputs = glass->inputs();
    inputs.innerRefractionAmount = -40;
    inputs.innerRefractionHeight = 24;
    inputs.outerRefractionAmount = 30;
    inputs.outerRefractionHeight = 16;
    inputs.blurRadius = 4;
    inputs.shadowRadius = 12;
    inputs.shadowOffset = {0, 6};
    inputs.shadowOpacity = 0.6;
    glass->setInputs(inputs);
    panel->setFilters({glass});
    tile->addSublayer(panel);
    return {
        "Liquid Glass",
        "Glass background over a backdrop, SDF shape",
        tile,
        [=](Area area) {
            layoutBackdrop(*backdrop, area);
            panel->setFrame(ipr::Rect(area.x, area.y, area.width, area.height));
            field->setFrame(ipr::Rect(0, 0, area.width, area.height));
        },
        [=](Area area, double seconds) {
            animateBackdrop(*backdrop, area, seconds);
            const double width = std::min(area.width * 0.38, 150.0);
            const double height = std::min(area.height * 0.6, 60.0);
            const double spread = (area.width / 2 - width / 2 - 8) * wobble(seconds, 0.8);
            const double y = area.height / 2 - height / 2;
            left->setFrame(ipr::Rect(area.width / 2 - width / 2 - spread, y, width, height));
            right->setFrame(ipr::Rect(area.width / 2 - width / 2 + spread, y, width, height));
        },
    };
}

Tile pointwiseTile() {
    auto tile = std::make_shared<ipr::Layer>();
    auto brightness = std::make_shared<ipr::ColorBrightnessFilter>();
    auto add = std::make_shared<ipr::ColorAddFilter>();
    auto multiply = std::make_shared<ipr::MultiplyColorFilter>();
    auto saturation = std::make_shared<ipr::ColorMatrixFilter>();
    auto threshold = std::make_shared<ipr::AlphaThresholdFilter>();
    threshold->setColor({1, 1, 1, 1});
    const std::vector<std::shared_ptr<ipr::Filter>> filters = {brightness, add, multiply, saturation, threshold};
    std::vector<std::shared_ptr<ipr::Layer>> swatches;
    for (const auto &filter : filters) {
        auto swatch = std::make_shared<ipr::Layer>();
        swatch->setContent(gradientImage());
        swatch->setCornerRadius(10);
        swatch->setCornerCurve(ipr::CornerCurve::Continuous);
        swatch->setClipToBounds(true);
        swatch->setFilters({filter});
        swatches.push_back(swatch);
        tile->addSublayer(swatch);
    }
    return {
        "Pointwise filters",
        "Brightness · add · multiply · saturation · alpha threshold",
        tile,
        [=](Area area) {
            const double gap = 8;
            const double width = (area.width - gap * (swatches.size() - 1)) / swatches.size();
            for (size_t index = 0; index < swatches.size(); ++index) {
                swatches[index]->setFrame(ipr::Rect(area.x + index * (width + gap), area.y, width, area.height));
            }
        },
        [=](Area, double seconds) {
            const double t = wobble(seconds, 1.2);
            brightness->setAmount(-0.4 + 0.8 * t);
            add->setColor({0.2f, 0.3f, 1.0f, static_cast<float>(0.6 * t)});
            const ipr::Color color = hueColor(seconds * 0.1);
            multiply->setColor(color);
            // Rec. 709 luminance weights: 0 is grey, 1 the identity, 2 doubles the saturation.
            const float s = static_cast<float>(2 * t);
            const float r = 0.2126f * (1 - s);
            const float g = 0.7152f * (1 - s);
            const float b = 0.0722f * (1 - s);
            ipr::ColorMatrix matrix;
            matrix.m11 = r + s;
            matrix.m12 = g;
            matrix.m13 = b;
            matrix.m21 = r;
            matrix.m22 = g + s;
            matrix.m23 = b;
            matrix.m31 = r;
            matrix.m32 = g;
            matrix.m33 = b + s;
            saturation->setColorMatrix(matrix);
            threshold->setAmount(0.2 + 0.6 * t);
        },
    };
}

// MARK: - Host

struct Demo {
    #if defined(IPR_DEMO_WEBGL)
    std::shared_ptr<ipr::webgl::Device> device;
    std::shared_ptr<ipr::webgl::SurfaceOutput> output;
    std::unique_ptr<ipr::webgl::LayerRenderer> renderer;
    #else
    std::shared_ptr<ipr::webgpu::DeviceRequest> request;
    std::shared_ptr<ipr::webgpu::Device> device;
    std::shared_ptr<ipr::webgpu::SurfaceOutput> output;
    std::unique_ptr<ipr::webgpu::LayerRenderer> renderer;
    #endif
    std::shared_ptr<ipr::Layer> root;
    std::vector<Tile> tiles;
    double cssWidth = 0;
    double cssHeight = 0;
    double pixelRatio = 0;
    size_t reportedUnsupported = 0;
    bool failed = false;
};

Demo demo;

void buildScene() {
    demo.root = solid({0.06f, 0.07f, 0.09f, 1});
    demo.tiles = {
        cornerTile(),
        shadowTile(),
        pathTile(),
        imageTile(),
        groupTile(),
        perspectiveTile(),
        blurTile(),
        backdropBlurTile(),
        variableBlurTile(),
        fieldTile(),
        glassTile(),
        pointwiseTile(),
    };
    for (Tile &tile : demo.tiles) {
        tile.layer->setBackgroundColor({0.12f, 0.13f, 0.17f, 1});
        tile.layer->setCornerRadius(18);
        tile.layer->setCornerCurve(ipr::CornerCurve::Continuous);
        demo.root->addSublayer(tile.layer);
    }
}

/// Lays the tiles out in a grid for the canvas's size in CSS pixels, the layers' points, and reports
/// each tile's rectangle to the page for its caption.
void layout(double width, double height) {
    demo.root->setFrame(ipr::Rect(0, 0, width, height));
    const size_t count = demo.tiles.size();
    const size_t columns = width >= 1180 ? 4 : (width >= 840 ? 3 : 2);
    const size_t rows = (count + columns - 1) / columns;
    const double tileWidth = (width - kMargin * (columns + 1)) / columns;
    const double tileHeight = std::max(190.0, (height - kMargin * (rows + 1)) / rows);
    for (size_t index = 0; index < count; ++index) {
        Tile &tile = demo.tiles[index];
        const double x = kMargin + (index % columns) * (tileWidth + kMargin);
        const double y = kMargin + (index / columns) * (tileHeight + kMargin);
        tile.layer->setFrame(ipr::Rect(x, y, tileWidth, tileHeight));
        tile.area = {kMargin, kCaptionHeight, tileWidth - 2 * kMargin, tileHeight - kCaptionHeight - kMargin};
        tile.layout(tile.area);
        EM_ASM(
            { window['setCaption']($0, $1, $2, UTF8ToString($3), UTF8ToString($4)); },
            static_cast<int>(index), x, y, tile.title, tile.detail
        );
    }
}

/// Matches the canvas's backing store to its CSS size times the pixel ratio; false while it has none.
bool updateSize() {
    double width = 0;
    double height = 0;
    emscripten_get_element_css_size(kCanvas, &width, &height);
    const double ratio = emscripten_get_device_pixel_ratio();
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (width == demo.cssWidth && height == demo.cssHeight && ratio == demo.pixelRatio) {
        return true;
    }
    demo.cssWidth = width;
    demo.cssHeight = height;
    demo.pixelRatio = ratio;
    const int pixelWidth = static_cast<int>(std::lround(width * ratio));
    const int pixelHeight = static_cast<int>(std::lround(height * ratio));
    emscripten_set_canvas_element_size(kCanvas, pixelWidth, pixelHeight);
    if (!demo.output->configure(static_cast<uint32_t>(pixelWidth), static_cast<uint32_t>(pixelHeight))) {
        return false;
    }
    demo.renderer->setRenderScale(ratio);
    layout(width, height);
    return true;
}

#if defined(IPR_DEMO_WEBGL)

void startWebGL() {
    ipr::setDiagnosticSink([](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Trace) {
            return;
        }
        const std::string line =
            std::string("IPR [") + (diagnostic.category ? diagnostic.category : "WebGL") + "]: " + std::string(diagnostic.message);
        EM_ASM({ console.error(UTF8ToString($0)); }, line.c_str());
    });
    auto device = ipr::webgl::Device::create(kCanvas);
    if (!device) {
        demo.failed = true;
        EM_ASM({ document.getElementById('status').textContent = 'WebGL 2 is not available in this browser.'; });
        return;
    }
    demo.device = std::shared_ptr<ipr::webgl::Device>(std::move(device));
    demo.output = std::make_shared<ipr::webgl::SurfaceOutput>(*demo.device);
    demo.renderer = std::make_unique<ipr::webgl::LayerRenderer>(demo.device);
    buildScene();
    demo.renderer->setLayer(demo.root);
    updateSize();
    demo.renderer->prepare(demo.output->format());
    demo.renderer->prepareAsync(demo.output->format(), [](bool) {});
    demo.renderer->setOutput(demo.output);
    const std::string status = "WebGL 2 — " + demo.device->adapterDescription();
    EM_ASM({ document.getElementById('status').textContent = UTF8ToString($0); }, status.c_str());
}

#else

void start(std::unique_ptr<ipr::webgpu::Device> device) {
    if (!device) {
        demo.failed = true;
        EM_ASM({ document.getElementById('status').textContent = 'WebGPU is not available in this browser.'; });
        return;
    }
    demo.device = std::move(device);
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = ipr::webgpu::stringView(kCanvas);
    WGPUSurfaceDescriptor descriptor = WGPU_SURFACE_DESCRIPTOR_INIT;
    descriptor.nextInChain = &canvas.chain;
    WGPUSurface surface = wgpuInstanceCreateSurface(demo.device->instance(), &descriptor);
    demo.output = std::make_shared<ipr::webgpu::SurfaceOutput>(*demo.device, surface);
    wgpuSurfaceRelease(surface);
    demo.renderer = std::make_unique<ipr::webgpu::LayerRenderer>(demo.device);
    buildScene();
    demo.renderer->setLayer(demo.root);
    if (!updateSize()) {
        return;
    }
    demo.renderer->prepare(demo.output->format());
    demo.renderer->setOutput(demo.output);
    const std::string status = "WebGPU — " + demo.device->adapterDescription();
    EM_ASM({ document.getElementById('status').textContent = UTF8ToString($0); }, status.c_str());
}

#endif

/// Lists features the scene uses that the backend does not support yet, once each, on the console.
void reportUnsupportedFeatures() {
    const auto &features = demo.renderer->unsupportedFeatures();
    if (features.size() == demo.reportedUnsupported) {
        return;
    }
    demo.reportedUnsupported = features.size();
    std::string list;
    for (const std::string &feature : features) {
        list += (list.empty() ? "" : ", ") + feature;
    }
    #if defined(IPR_DEMO_WEBGL)
    EM_ASM({ console.warn('IPR: not yet supported on WebGL 2: ' + UTF8ToString($0)); }, list.c_str());
    #else
    EM_ASM({ console.warn('IPR: not yet supported on WebGPU: ' + UTF8ToString($0)); }, list.c_str());
    #endif
}

bool tick(double milliseconds, void *) {
    if (demo.failed) {
        return false;
    }
    #if !defined(IPR_DEMO_WEBGL)
    if (!demo.device) {
        // The device arrives in a callback inside `processEvents`.
        demo.request->processEvents();
        return true;
    }
    #endif
    demo.device->processEvents();
    if (!demo.renderer || !updateSize()) {
        return true;
    }
    const double seconds = milliseconds / 1000;
    for (Tile &tile : demo.tiles) {
        tile.animate(tile.area, seconds);
    }
    demo.renderer->renderIfNeeded();
    reportUnsupportedFeatures();
    // The canvas presents when this callback returns.
    return true;
}

} // namespace

int main() {
    #if defined(IPR_DEMO_WEBGL)
    startWebGL();
    if (demo.failed) {
        return 1;
    }
    #else
    demo.request = ipr::webgpu::DeviceRequest::start(start);
    if (!demo.request) {
        return 1;
    }
    #endif
    emscripten_request_animation_frame_loop(tick, nullptr);
    return 0;
}
