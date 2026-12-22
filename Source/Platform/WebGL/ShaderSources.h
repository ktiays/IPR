//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

namespace ipr::webgl {

// The GLSL ES 3.00 files under `Shaders/`, embedded at build time by `Scripts/embed-shaders.py`.
// Programs assemble them in dependency order after the version header (`shaderSource`).
extern const char *const kCommonShader;
extern const char *const kRoundedClipCoverageShader;
extern const char *const kSamplingShader;
extern const char *const kAnalyticImageShader;
extern const char *const kColorOperationShader;
extern const char *const kCompositeShader;
extern const char *const kShadowCompositeShader;
extern const char *const kCompositeColorMatrixShader;
extern const char *const kCompositeGradientShader;
extern const char *const kCompositeMaskShader;
extern const char *const kSDFElementShader;
extern const char *const kSDFEffectShader;
extern const char *const kCompositeSDFEffectShader;
extern const char *const kSDFFieldShader;
extern const char *const kProjectionShader;
extern const char *const kMeshDrawShader;
extern const char *const kCornerMaskShader;
extern const char *const kFiltersShader;
extern const char *const kBlurShader;
extern const char *const kBackdropCopyShader;
extern const char *const kBackdropLumaShader;
extern const char *const kVariableBlurShader;
extern const char *const kGlassShader;
extern const char *const kMipmapShader;

} // namespace ipr::webgl
