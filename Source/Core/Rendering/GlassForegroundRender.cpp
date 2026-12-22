//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/GlassForegroundRender.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {
namespace {

float clampUnit(double value) {
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    return static_cast<float>(std::clamp(value, 0.0, 1.0));
}

} // namespace

GlassForegroundParams
glassForegroundRender(const GlassForegroundInputs &in, const GlassForegroundContext &context) {
    GlassForegroundParams p;
    const auto &t = context.transform;
    const float sw = static_cast<float>(context.sourceWidth);
    const float sh = static_cast<float>(context.sourceHeight);
    const float scale = context.sourceScale;
    const auto cleanZero = [](float v) { return v == 0.0f ? 0.0f : v; };
    p.uvMatrix = {
        cleanZero(static_cast<float>(t.m11) * scale / sw),
        cleanZero(static_cast<float>(t.m21) * scale / sw),
        cleanZero(static_cast<float>(t.m12) * scale / sh),
        cleanZero(static_cast<float>(t.m22) * scale / sh),
    };
    p.refraction = {
        static_cast<float>(in.refractionAmount),
        static_cast<float>(in.refractionHeight),
        static_cast<float>(in.refractionOffset),
        0.0f,
    };
    p.dispersion = {
        static_cast<float>(in.aberrationAmount),
        static_cast<float>(in.aberrationHeight),
        static_cast<float>(in.aberrationOffset),
        0.0f,
    };
    const float refAngle = static_cast<float>(in.refractionAngle);
    const float dispAngle = static_cast<float>(in.aberrationAngle);
    p.directions = {
        std::cos(refAngle),
        std::sin(refAngle),
        std::cos(dispAngle),
        std::sin(dispAngle),
    };
    p.edgeFade = {
        static_cast<float>(in.edgeStart),
        static_cast<float>(in.edgeEnd),
        clampUnit(in.edgeOpacityStart),
        clampUnit(in.edgeOpacityEnd),
    };
    return p;
}

double glassForegroundOutset(const GlassForegroundInputs &in) {
    return std::max(std::abs(in.refractionAmount), std::abs(in.aberrationAmount));
}

} // namespace ipr::rendering
