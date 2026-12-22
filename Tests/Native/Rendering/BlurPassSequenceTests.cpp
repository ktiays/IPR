//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BlurPassSequence.h"
#include "Rendering/SDFField.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <vector>

using namespace ipr::rendering;
using ipr::Rect;

namespace {

using Kind = BlurPassKind;

// A 200 x 200 source drawn into a 200 x 200 destination, the clip covering it.
BlurSurfaces squareSurfaces() {
    BlurSurfaces surfaces;
    surfaces.sourceBounds = {0, 0, 200, 200};
    surfaces.sourceAllocatedWidth = 200;
    surfaces.sourceAllocatedHeight = 200;
    surfaces.destinationBounds = {0, 0, 200, 200};
    surfaces.destinationClip = {{0, 0, 200, 200}};
    return surfaces;
}

BlurParameters gaussian(float sigmaX, float sigmaY) {
    BlurParameters parameters;
    parameters.sigmaX = sigmaX;
    parameters.sigmaY = sigmaY;
    return parameters;
}

BlurParameters gaussian(float sigma) {
    return gaussian(sigma, sigma);
}

BlurPassSequence blur(const BlurParameters &parameters, const BlurCapabilities &capabilities = {}) {
    return createBlurPassSequence(parameters, squareSurfaces(), capabilities);
}

std::vector<Kind> kinds(const BlurPassSequence &sequence) {
    std::vector<Kind> result;
    for (const BlurPass &pass : sequence.passes) {
        result.push_back(pass.kind);
    }
    return result;
}

bool sameBounds(const std::array<float, 4> &a, float x0, float y0, float x1, float y1) {
    return a[0] == x0 && a[1] == y0 && a[2] == x1 && a[3] == y1;
}

bool near(double a, double b, double tolerance = 1e-6) {
    return std::fabs(a - b) <= tolerance;
}

// Inputs that draw nothing: an empty allocation, a non-finite sigma, empty work bounds without final scale.
void nothingIsDrawnForEmptyInputs() {
    BlurSurfaces surfaces = squareSurfaces();
    surfaces.sourceAllocatedWidth = 0;
    BlurPassSequence sequence = createBlurPassSequence(gaussian(2), surfaces, {});
    CHECK(sequence.outcome == BlurOutcome::none && sequence.passes.empty());
    sequence = blur(gaussian(INFINITY, 2));
    CHECK(sequence.outcome == BlurOutcome::none);
    sequence = blur(gaussian(2, NAN));
    CHECK(sequence.outcome == BlurOutcome::none);
    surfaces = squareSurfaces();
    surfaces.destinationClip = {};
    sequence = createBlurPassSequence(gaussian(2), surfaces, {});
    CHECK(sequence.outcome == BlurOutcome::none);
    CHECK(sequence.workBounds.width == 0 && sequence.workBounds.height == 0);
    // With the final scale requested the blur continues over the empty bounds.
    surfaces.requestsFinalScale = true;
    sequence = createBlurPassSequence(gaussian(2), surfaces, {});
    CHECK(sequence.outcome == BlurOutcome::upsample);
}

// Work bounds grow by ceil(3 * sigma), shift back by offset, scale by destination/source scale,
// and intersect with optional bounds and source bounds.
void workBoundsGrowByTheGaussianReach() {
    BlurSurfaces surfaces = squareSurfaces();
    surfaces.sourceBounds = {0, 0, 400, 400};
    surfaces.sourceAllocatedWidth = 400;
    surfaces.sourceAllocatedHeight = 400;
    surfaces.destinationBounds = {0, 0, 400, 400};
    surfaces.destinationClip = {{50, 50, 100, 100}};
    BlurPassSequence sequence = createBlurPassSequence(gaussian(6), surfaces, {});
    CHECK(sequence.workBounds == (PixelBounds{32, 32, 136, 136}));
    sequence = createBlurPassSequence(gaussian(0.5f), surfaces, {});
    CHECK(sequence.workBounds == (PixelBounds{48, 48, 104, 104}));
    // Single pass dilates level by one; level surface adds a texel of padding.
    CHECK(sameBounds(sequence.passes[0].levelBounds, 47, 47, 153, 153));
    CHECK(sequence.passes[0].levelSurfaceBounds == (PixelBounds{46, 46, 108, 108}));
    // Different sigma per axis grows each axis by its own reach.
    sequence = createBlurPassSequence(gaussian(6, 0.5f), surfaces, {});
    CHECK(sequence.workBounds == (PixelBounds{32, 48, 136, 104}));
    BlurParameters moved = gaussian(6);
    moved.offsetX = 10;
    moved.offsetY = -5;
    sequence = createBlurPassSequence(moved, surfaces, {});
    CHECK(sequence.workBounds == (PixelBounds{22, 37, 136, 136}));
    surfaces.destinationScale = 2;
    sequence = createBlurPassSequence(gaussian(6), surfaces, {});
    CHECK(sequence.workBounds == (PixelBounds{82, 82, 236, 236}));
    surfaces.destinationScale = 1;
    surfaces.destinationClip = {{0, 0, 100, 100}};
    sequence = createBlurPassSequence(gaussian(6), surfaces, {});
    CHECK(sequence.workBounds == (PixelBounds{0, 0, 118, 118}));
    BlurParameters bounded = gaussian(6);
    bounded.bounds = Rect(60, 60, 20, 20);
    sequence = createBlurPassSequence(bounded, surfaces, {});
    CHECK(sequence.boundsRect == (PixelBounds{61, 61, 18, 18}));
    CHECK(sequence.workBounds == (PixelBounds{61, 61, 18, 18}));
    bounded.destinationShape = std::vector<PixelBounds>{{90, 90, 20, 20}};
    sequence = createBlurPassSequence(bounded, surfaces, {});
    CHECK(sequence.boundsRect == (PixelBounds{61, 61, 48, 48}));
}

// Residual variance <= 0.5 uses a single 4-tap bilinear pass with offset 2*g/(1 + 2*g).
void smallVariancesTakeTheSinglePass() {
    BlurPassSequence sequence = blur(gaussian(0.5f));
    CHECK(kinds(sequence) == std::vector<Kind>{Kind::singlePassBlur});
    CHECK(sequence.residual == BlurResidual::singlePass);
    const BlurPass &pass = sequence.passes[0];
    CHECK(pass.readLevel == -1 && pass.writeLevel == 0 && pass.target == BlurPassTarget::level);
    CHECK(pass.extension == 0 && pass.clearsOnAttach && pass.edges == BlurEdgeTreatment::none);
    const double g = std::exp(-0.5 / 0.25);
    const float o = static_cast<float>((2.0 * g) / (1.0 + 2.0 * g));
    const float expected[8] = {-o, o, o, o, -o, -o, o, -o};
    for (int index = 0; index < 8; ++index) {
        CHECK(near(pass.offsets[index], expected[index], 1e-6));
    }
    CHECK(pass.offsetCount == 8 && pass.weightCount == 4 && pass.weights[0] == 0.25f && pass.weights[1] == 0);
    CHECK(sequence.outcome == BlurOutcome::upsample && sequence.upsample->readLevel == 0);
    // Different variances give each axis its own offset.
    sequence = blur(gaussian(0.5f, 0.7f));
    CHECK(near(sequence.passes[0].offsets[0], -o, 1e-6) && sequence.passes[0].offsets[1] != o);
    // Boundary at variance = 0.5: 0.70^2 = 0.49 <= 0.5 < 0.72^2 = 0.5184.
    CHECK(blur(gaussian(0.70f)).residual == BlurResidual::singlePass);
    CHECK(blur(gaussian(0.72f)).residual == BlurResidual::separable);
    // Without single-pass support a small variance takes one separable pass per axis.
    BlurCapabilities noSinglePass;
    noSinglePass.singlePassBlur = false;
    sequence = blur(gaussian(0.5f), noSinglePass);
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur}));
    // sigma = 0 still draws the single pass; without it, nothing is drawn and the source is upsampled.
    CHECK(kinds(blur(gaussian(0))) == std::vector<Kind>{Kind::singlePassBlur});
    sequence = blur(gaussian(0), noSinglePass);
    CHECK(sequence.passes.empty() && sequence.residual == BlurResidual::none);
    CHECK(sequence.upsample->readLevel == -1);
}

// Separable passes interleave X then Y in each round, dilating the level by kernel reach.
void separablePassesInterleaveAxes() {
    BlurPassSequence sequence = blur(gaussian(2));
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur}));
    CHECK(sequence.residualPassesX == 1 && sequence.residualPassesY == 1);
    float offsets[kSeparableBlurOffsetCount];
    float weights[kSeparableBlurWeightCount];
    const int pairs = separableGaussianKernel(4.0f, kSeparableBlurMaxPairs, true, offsets, weights);
    const BlurPass &x = sequence.passes[0];
    const BlurPass &y = sequence.passes[1];
    CHECK(x.horizontal && !y.horizontal);
    CHECK(x.pairCount == pairs && !x.hasCenter);
    for (int index = 0; index < 2 * pairs; ++index) {
        CHECK(x.offsets[index] == offsets[index]);
    }
    for (int index = 0; index < pairs; ++index) {
        CHECK(x.weights[index] == weights[index]);
    }
    const float reach = static_cast<float>(2 * pairs + 1);
    CHECK(sameBounds(x.levelBounds, -reach, -reach, 200 + reach, 200 + reach));
    CHECK(y.levelBounds == x.levelBounds);
    CHECK(x.readLevel == -1 && x.writeLevel == 0 && y.readLevel == 0 && y.writeLevel == 1);
    CHECK(x.edges == BlurEdgeTreatment::clear && x.edgeBand >= 24.0f && x.clearsOnAttach);
    CHECK(sequence.upsample->readLevel == 1);

    // Restricting maxSeparablePairs to 4 (max single-pass sigma = 3.0, variance = 9.0) splits X into 2 passes
    // while Y stays 1 pass for an anisotropic blur.
    BlurCapabilities cap4;
    cap4.maxSeparablePairs = 4;
    sequence = blur(gaussian(3.8f, 2.5f), cap4);
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur, Kind::separableBlur}));
    CHECK(sequence.residualPassesX == 2 && sequence.residualPassesY == 1);
    CHECK(sequence.passes[0].horizontal && !sequence.passes[1].horizontal && sequence.passes[2].horizontal);
    const std::array<float, 4> &round1 = sequence.passes[0].levelBounds;
    const std::array<float, 4> &round2 = sequence.passes[2].levelBounds;
    CHECK(round2[1] == round1[1] - 1 && round2[3] == round1[3] + 1);
    CHECK(round2[0] < round1[0] - 1);
}

// The box pyramid uses Nyquist thresholds (standard: 4, 10, 24; low quality: 3, 6, 16)
// and deducts exact discrete box variance plus 1/6 bilinear upsampling variance.
void boxLadderFollowsTheThresholds() {
    struct Case {
        float sigma;
        std::vector<Kind> expected;
        float levelScale;
    };
    const std::vector<Case> cases = {
        {2, {Kind::separableBlur, Kind::separableBlur}, 1.0f},
        {6, {Kind::boxDownsampleByTwo, Kind::separableBlur, Kind::separableBlur}, 0.5f},
        {14, {Kind::boxDownsampleByFour, Kind::separableBlur, Kind::separableBlur}, 0.25f},
        {40, {Kind::boxDownsampleByEight, Kind::boxDownsampleByTwo, Kind::separableBlur, Kind::separableBlur}, 0.0625f},
        {120, {Kind::boxDownsampleByEight, Kind::boxDownsampleByFour, Kind::separableBlur, Kind::separableBlur}, 0.03125f},
    };
    for (const Case &test : cases) {
        const BlurPassSequence sequence = blur(gaussian(test.sigma));
        CHECK(kinds(sequence) == test.expected);
        CHECK(sequence.residualVarianceX == sequence.residualVarianceY);
        CHECK(sequence.residualVarianceX > 0.0);
        CHECK(sequence.passes.back().levelScale[0] == test.levelScale);
        CHECK(sequence.passes.back().levelScale[1] == test.levelScale);
        CHECK(sequence.residualPassesX == 1 && sequence.residualPassesY == 1);
    }
    // Verify exact variance conservation on sigma = 14 (4x box: 5/64 + 1/6 bilinear).
    {
        const BlurPassSequence s14 = blur(gaussian(14));
        const double expectedVar = 196.0 / 16.0 - 5.0 / 64.0 - 1.0 / 6.0;
        CHECK(near(s14.residualVarianceX, expectedVar, 1e-12));
    }
    // Low quality lowers thresholds (3, 6, 16): sigma = 20 takes 8x instead of 4x.
    BlurParameters low = gaussian(20);
    low.lowQuality = true;
    BlurPassSequence sequence = blur(low);
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::boxDownsampleByEight, Kind::separableBlur, Kind::separableBlur}));
    // Without 8x box downsampling, sigma = 42 quarters twice.
    BlurCapabilities noEight;
    noEight.boxDownsampleByEight = false;
    sequence = blur(gaussian(42), noEight);
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::boxDownsampleByFour, Kind::boxDownsampleByFour, Kind::separableBlur, Kind::separableBlur}));
    // Anisotropic: sigmaX = 14, sigmaY = 2 halves X twice while leaving Y at scale 1.
    sequence = blur(gaussian(14, 2));
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::boxDownsampleByTwo, Kind::boxDownsampleByTwo, Kind::separableBlur, Kind::separableBlur}));
    CHECK(sequence.passes[0].samplingScaleX == 2 && sequence.passes[0].samplingScaleY == 1);
    CHECK(sequence.passes.back().levelScale[0] == 0.25f && sequence.passes.back().levelScale[1] == 1.0f);
}

// Box pass geometry: scaled and rounded outward, padded by one texel; by-4 uses (+-1, +-1), by-8 uses (1/3, 1/3).
void boxDownsampleGeometry() {
    BlurPassSequence sequence = blur(gaussian(14));
    const BlurPass &box = sequence.passes[0];
    CHECK(sameBounds(box.levelBounds, 0, 0, 50, 50));
    CHECK(box.levelSurfaceBounds == (PixelBounds{-1, -1, 52, 52}));
    CHECK(box.levelScale[0] == 0.25f && box.samplingScaleX == 4 && box.samplingScaleY == 4);
    CHECK(box.offsetCount == 8 && box.offsets[0] == -1 && box.offsets[1] == 1 && box.offsets[7] == -1);
    CHECK(box.weightCount == 4 && box.weights[3] == 0.25f);
    CHECK(box.edges == BlurEdgeTreatment::clear && box.edgeBand == 24 && box.extension == 24);
    // The by-8 offsets: (1, 1), (1, 3), (3, 1), (3, 3).
    sequence = blur(gaussian(40));
    const float eight[8] = {1, 1, 1, 3, 3, 1, 3, 3};
    for (int index = 0; index < 8; ++index) {
        CHECK(sequence.passes[0].offsets[index] == eight[index]);
    }
    CHECK(sequence.passes[0].samplingScaleX == 8);
    CHECK(sequence.passes[1].readLevel == 0 && sequence.passes[1].writeLevel == 1);
    CHECK(sequence.passes[1].readSurfaceBounds == sequence.passes[0].levelSurfaceBounds);
}

// Per-axis Nyquist-prefiltered decimation: by 4 while var/16 - 1 >= 4, then by 2 while var > 16.
void prefilteredLadderRunsPerAxis() {
    BlurParameters parameters = gaussian(6);
    parameters.prefilteredPerAxis = true;
    BlurPassSequence sequence = blur(parameters);
    CHECK(kinds(sequence) ==
          (std::vector<Kind>{
              Kind::prefilteredDownsampleByTwo,
              Kind::prefilteredDownsampleByTwo,
              Kind::separableBlur,
              Kind::separableBlur,
          }));
    CHECK(near(sequence.residualVarianceX, 36.0 * 0.25 + kPrefilteredTwoDecrement, 1e-12));
    CHECK(!sequence.levelFormat.requestsEightBitFormat);
    const BlurPass &x = sequence.passes[0];
    const BlurPass &y = sequence.passes[1];
    CHECK(x.horizontal && !y.horizontal);
    CHECK(x.pairCount == 3 && x.hasCenter);
    CHECK(x.offsetCount == 6 && x.weightCount == 4);
    for (int index = 0; index < 6; ++index) {
        CHECK(x.offsets[index] == downsampleBlur2Offsets()[index + 1]);
        CHECK(y.offsets[index] == downsampleBlur2Offsets()[index]);
    }
    CHECK(sameBounds(x.levelBounds, -2, 0, 102, 200));
    CHECK(sameBounds(y.levelBounds, -2, -2, 102, 102));
    CHECK(x.samplingScaleX == 2 && x.samplingScaleY == 1 && y.samplingScaleX == 1 && y.samplingScaleY == 2);

    parameters = gaussian(14);
    parameters.prefilteredPerAxis = true;
    sequence = blur(parameters);
    CHECK(kinds(sequence) ==
          (std::vector<Kind>{
              Kind::prefilteredDownsampleByFour,
              Kind::prefilteredDownsampleByFour,
              Kind::separableBlur,
              Kind::separableBlur,
          }));
    CHECK(near(sequence.residualVarianceY, 196.0 * 0.0625 + kPrefilteredFourDecrement, 1e-12));
    CHECK(sequence.passes[0].pairCount == 6 && sequence.passes[0].hasCenter);
    CHECK(sequence.passes[0].offsetCount == 12 && sequence.passes[0].weightCount == 7);
    CHECK(sameBounds(sequence.passes[0].levelBounds, -4, 0, 54, 200));
    // Without the prefiltered by-4 step, by-2 steps alternate axes.
    BlurCapabilities noFour;
    noFour.prefilteredDownsampleByFour = false;
    sequence = blur(parameters, noFour);
    CHECK(kinds(sequence) ==
          (std::vector<Kind>{
              Kind::prefilteredDownsampleByTwo,
              Kind::prefilteredDownsampleByTwo,
              Kind::prefilteredDownsampleByTwo,
              Kind::prefilteredDownsampleByTwo,
              Kind::separableBlur,
              Kind::separableBlur,
          }));
    CHECK(sequence.passes[0].horizontal && !sequence.passes[1].horizontal && sequence.passes[2].horizontal);
}

// Bounds rectangle sets a 16-texel band (vs 24 without) and inserts a copy if it differs from source.
void bandsFollowTheBoundsRectangle() {
    BlurParameters exact = gaussian(14);
    exact.bounds = Rect(-1, -1, 202, 202);
    BlurPassSequence sequence = blur(exact);
    CHECK(sequence.boundsRect == (PixelBounds{0, 0, 200, 200}));
    CHECK(sequence.passes[0].kind == Kind::boxDownsampleByFour);
    CHECK(sequence.passes[0].extension == 16 && sequence.passes[0].edgeBand == 16);
    // With a bounds rectangle the separable passes dilate by one unless edges are replicated.
    const BlurPass &sep = sequence.passes[1];
    CHECK(sameBounds(sep.levelBounds, -1, -1, 51, 51));
    exact.edgeMode = BlurEdgeMode::replicate;
    sequence = blur(exact);
    CHECK(sequence.passes[1].levelBounds[0] < -1);

    BlurParameters inner = gaussian(2);
    inner.bounds = Rect(10, 10, 100, 100);
    sequence = blur(inner);
    CHECK(sequence.boundsRect == (PixelBounds{11, 11, 98, 98}));
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::copy, Kind::separableBlur, Kind::separableBlur}));
    const BlurPass &copy = sequence.passes[0];
    CHECK(sameBounds(copy.levelBounds, 11, 11, 109, 109));
    CHECK(copy.levelSurfaceBounds == (PixelBounds{10, 10, 100, 100}));
    CHECK(copy.extension == 16 && copy.edgeBand == 16 && copy.edges == BlurEdgeTreatment::clear);
    CHECK(copy.samplingScaleX == 1 && copy.readLevel == -1 && copy.writeLevel == 0);
    inner.edgeMode = BlurEdgeMode::replicate;
    sequence = blur(inner);
    CHECK(sequence.passes[0].extension == 16 && sequence.passes[0].edges == BlurEdgeTreatment::replicate);
    inner.edgeMode = BlurEdgeMode::normalize;
    sequence = blur(inner);
    CHECK(sequence.passes[0].extension == 16 && sequence.passes[0].edges == BlurEdgeTreatment::clear);
    // `noBoundsInset`: no inset and no copy.
    inner.edgeMode = BlurEdgeMode::clear;
    inner.noBoundsInset = true;
    sequence = blur(inner);
    CHECK(sequence.boundsRect == (PixelBounds{10, 10, 100, 100}));
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur}));
    // An allocation larger than the bounds also copies.
    BlurSurfaces padded = squareSurfaces();
    padded.sourceAllocatedWidth = 256;
    sequence = createBlurPassSequence(exact, padded, {});
    CHECK(sequence.passes[0].kind == Kind::copy);
}

// Edge modes: replicated bands, cleared bands, and normalized alpha division on destination pass.
void edgeModesShapeThePasses() {
    BlurParameters parameters = gaussian(2);
    parameters.edgeMode = BlurEdgeMode::replicate;
    CHECK(blur(parameters).passes[0].edges == BlurEdgeTreatment::replicate);
    parameters.edgeMode = BlurEdgeMode::clear;
    const BlurPassSequence cleared = blur(parameters);
    CHECK(cleared.passes[0].edges == BlurEdgeTreatment::clear && !cleared.passes[0].divides);
    parameters.edgeMode = BlurEdgeMode::normalize;
    const BlurPassSequence normalized = blur(parameters);
    CHECK(normalized.passes[0].edges == BlurEdgeTreatment::clear);
    CHECK(normalized.passes[0].levelBounds[0] == cleared.passes[0].levelBounds[0] - 1);
    CHECK(!normalized.passes[0].divides && !normalized.passes[1].divides);
    parameters.destinationShape = std::vector<PixelBounds>{{0, 0, 200, 200}};
    const BlurPassSequence written = blur(parameters);
    CHECK(written.passes[1].target == BlurPassTarget::destination && written.passes[1].divides);
    CHECK(!written.passes[0].divides);
}

// Destination shape writes directly into destination on the final Y pass when scales match.
void destinationShapeWritesTheLastPass() {
    BlurParameters parameters = gaussian(2);
    parameters.destinationShape = std::vector<PixelBounds>{{0, 0, 200, 200}};
    BlurPassSequence sequence = blur(parameters);
    CHECK(sequence.outcome == BlurOutcome::destinationWritten && !sequence.upsample.has_value());
    CHECK(!sequence.finalScale.has_value());
    const BlurPass &last = sequence.passes.back();
    CHECK(last.target == BlurPassTarget::destination && last.readLevel == 0 && last.extension == 0);
    CHECK(last.destinationRects == (std::vector<PixelBounds>{{0, 0, 201, 201}}));
    CHECK(last.edges == BlurEdgeTreatment::none);
    const std::vector<BlurQuad> quads = blurPassQuads(last);
    CHECK(quads.size() == 1 && quads[0].rect[3] == 201);
    CHECK(quads[0].texcoords[0] == static_cast<float>(-last.readSurfaceBounds.x));
    CHECK(quads[0].texcoords[2] == static_cast<float>(201 - last.readSurfaceBounds.x));
    // A color matrix follows on the destination.
    parameters.hasColorMatrix = true;
    sequence = blur(parameters);
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur, Kind::colorMatrix}));
    CHECK(sequence.passes[2].target == BlurPassTarget::destination && sequence.passes[2].readLevel == -2);
    parameters.hasColorMatrix = false;
    // Software renderer never writes the destination directly.
    BlurCapabilities software;
    software.softwareRenderer = true;
    CHECK(blur(parameters, software).outcome == BlurOutcome::upsample);
    // Single pass writes destination too.
    BlurParameters small = parameters;
    small.sigmaX = 0.5f;
    small.sigmaY = 0.5f;
    sequence = blur(small);
    CHECK(kinds(sequence) == std::vector<Kind>{Kind::singlePassBlur});
    CHECK(sequence.outcome == BlurOutcome::destinationWritten && !sequence.passes[0].divides);
    // Downsampled level writes destination only when final scale is requested.
    BlurParameters large = parameters;
    large.sigmaX = 14;
    large.sigmaY = 14;
    CHECK(blur(large).outcome == BlurOutcome::upsample);
    BlurSurfaces surfaces = squareSurfaces();
    surfaces.requestsFinalScale = true;
    sequence = createBlurPassSequence(large, surfaces, {});
    CHECK(sequence.outcome == BlurOutcome::destinationWritten && sequence.finalScale == 0.25f);
    CHECK(sequence.passes.back().destinationBounds == (PixelBounds{0, 0, 50, 50}));
    CHECK(sequence.passes.back().destinationRects == (std::vector<PixelBounds>{{-1, -1, 52, 52}}));
    // Unequal level scales never write destination directly.
    BlurParameters uneven = parameters;
    uneven.sigmaX = 14;
    uneven.sigmaY = 2;
    CHECK(createBlurPassSequence(uneven, surfaces, {}).outcome == BlurOutcome::upsample);
    // More X passes than Y passes leaves the last pass on a level.
    BlurCapabilities cap4;
    cap4.maxSeparablePairs = 4;
    BlurParameters more = parameters;
    more.sigmaX = 3.8f;
    more.sigmaY = 2.5f;
    sequence = createBlurPassSequence(more, surfaces, cap4);
    CHECK(sequence.outcome == BlurOutcome::upsample);
    CHECK(sequence.passes.back().target == BlurPassTarget::level);
}

// Upsample quad, texcoords, scissors, and composite functions.
void upsamplePolicy() {
    BlurParameters parameters = gaussian(14);
    parameters.offsetX = 3;
    parameters.offsetY = 4;
    BlurPassSequence sequence = blur(parameters);
    const BlurPass &last = sequence.passes.back();
    const BlurUpsample &upsample = *sequence.upsample;
    const std::array<float, 4> &b = last.levelBounds;
    CHECK(upsample.readLevel == last.writeLevel && upsample.readSurfaceBounds == last.levelSurfaceBounds);
    CHECK(near(upsample.quad[0], 4.0f * b[0] + 3.0f, 1e-5) && near(upsample.quad[3], 4.0f * b[3] + 4.0f, 1e-5));
    const float ox = static_cast<float>(last.levelSurfaceBounds.x);
    CHECK(upsample.texcoords[0] == b[0] - ox && upsample.texcoords[2] == b[2] - ox);
    CHECK(upsample.scissors == (std::vector<PixelBounds>{{0, 0, 200, 200}}));
    CHECK(upsample.function == BlurUpsampleFunction::asGiven && !upsample.drawsSurround && !upsample.blends);
    // Source scale / destination scale ratio.
    BlurSurfaces surfaces = squareSurfaces();
    surfaces.sourceScale = 2;
    sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(near(sequence.upsample->quad[0], 8.0f * sequence.passes.back().levelBounds[0] + 3.0f, 1e-5));
    // Field resolve intersects clip rects with field scissor.
    BlurParameters field = gaussian(2);
    field.resolvesField = true;
    field.fieldScissor = {10, 10, 50, 50};
    surfaces = squareSurfaces();
    surfaces.destinationClip = {{0, 0, 100, 100}, {150, 150, 10, 10}};
    sequence = createBlurPassSequence(field, surfaces, {});
    CHECK(sequence.upsample->function == BlurUpsampleFunction::fieldResolve && sequence.upsample->blends);
    CHECK(sequence.upsample->scissors == (std::vector<PixelBounds>{{10, 10, 50, 50}, {150, 150, 0, 0}}));
    field.fieldScissor = {};
    sequence = createBlurPassSequence(field, surfaces, {});
    CHECK(sequence.upsample->scissors == (std::vector<PixelBounds>{{0, 0, 0, 0}, {150, 150, 0, 0}}));
    // Kept source mask.
    BlurParameters kept = gaussian(2);
    kept.keepSource = true;
    surfaces = squareSurfaces();
    surfaces.compositeFunction = BlurCompositeFunction::colorTimesInverseSourceAlpha;
    sequence = createBlurPassSequence(kept, surfaces, {});
    CHECK(sequence.upsample->function == BlurUpsampleFunction::keptSourceMask);
    CHECK(sequence.upsample->bindsKeptSource && sequence.upsample->keptSourceTexcoords == sequence.upsample->quad);
    CHECK(!sequence.upsample->drawsSurround);
    // Without keepSource, inverted shadow draws surround.
    sequence = createBlurPassSequence(gaussian(2), surfaces, {});
    CHECK(sequence.upsample->drawsSurround && sequence.upsample->function == BlurUpsampleFunction::asGiven);
    // Dither marks written levels only.
    BlurParameters dither = gaussian(2);
    dither.dither = true;
    CHECK(blur(dither).upsample->marksDither);
    dither.sigmaX = 0;
    dither.sigmaY = 0;
    BlurCapabilities noSinglePass;
    noSinglePass.singlePassBlur = false;
    CHECK(!blur(dither, noSinglePass).upsample->marksDither);
    // Destination shape grows each scissor by one pixel at the destination's edges.
    BlurParameters shaped = gaussian(2);
    shaped.destinationShape = std::vector<PixelBounds>{{0, 0, 200, 200}};
    BlurCapabilities software;
    software.softwareRenderer = true;
    CHECK(blur(shaped, software).upsample->scissors == (std::vector<PixelBounds>{{-1, -1, 202, 202}}));
}

// Color matrix placement: in-place on last level unless normalized (where upsample unpremultiplies).
void colorMatrixPlacement() {
    BlurParameters parameters = gaussian(2);
    parameters.hasColorMatrix = true;
    BlurPassSequence sequence = blur(parameters);
    CHECK(sequence.passes.back().kind == Kind::colorMatrix);
    CHECK(sequence.passes.back().target == BlurPassTarget::inPlace && sequence.passes.back().writeLevel == 1);
    CHECK(sequence.upsample->function == BlurUpsampleFunction::asGiven);
    parameters.edgeMode = BlurEdgeMode::normalize;
    sequence = blur(parameters);
    CHECK(sequence.passes.back().kind == Kind::separableBlur);
    CHECK(sequence.upsample->function == BlurUpsampleFunction::colorMatrix);
    CHECK(sequence.upsample->colorMatrixUnpremultiplies);
    BlurSurfaces surfaces = squareSurfaces();
    surfaces.compositeFunction = BlurCompositeFunction::sourceTimesColor;
    sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(sequence.upsample->function == BlurUpsampleFunction::colorMatrixScaledByColor);
    parameters.hasColorMatrix = false;
    CHECK(blur(parameters).upsample->function == BlurUpsampleFunction::unpremultipliedSource);
    sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(sequence.upsample->function == BlurUpsampleFunction::unpremultipliedSourceTimesColor);
    surfaces.compositeFunction = BlurCompositeFunction::other;
    CHECK(createBlurPassSequence(parameters, surfaces, {}).upsample->function == BlurUpsampleFunction::asGiven);
    // No level written: upsample applies matrix without unpremultiplication.
    BlurParameters none = gaussian(0);
    none.hasColorMatrix = true;
    BlurCapabilities noSinglePass;
    noSinglePass.singlePassBlur = false;
    sequence = blur(none, noSinglePass);
    CHECK(sequence.passes.empty() && sequence.upsample->function == BlurUpsampleFunction::colorMatrix);
    CHECK(!sequence.upsample->colorMatrixUnpremultiplies);
    const std::array<float, 20> identity = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0};
    const std::array<float, 20> folded = foldedBlurColorMatrix(identity, {0.25f, 0.5f, 0.5f, 0.5f});
    CHECK(folded[0] == 0.5f && folded[6] == 1.0f && folded[12] == 1.0f && folded[18] == 0.5f);
    CHECK(foldedBlurColorMatrix(identity, {0.25f, 0.5f, 0.5f, 0})[0] == 0);
}

// Linear blur conversions: in-place for linear sources, sRGB view reinterpretation otherwise.
void linearBlurConversions() {
    BlurParameters parameters = gaussian(2);
    parameters.linear = true;
    BlurSurfaces surfaces = squareSurfaces();
    surfaces.sourceLinear = true;
    BlurPassSequence sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(kinds(sequence) ==
          (std::vector<Kind>{Kind::sourceToLinear, Kind::separableBlur, Kind::separableBlur, Kind::linearToSRGB}));
    CHECK(sequence.passes[0].target == BlurPassTarget::inPlace && sequence.passes[0].readLevel == -1);
    CHECK(sequence.passes[3].target == BlurPassTarget::inPlace && sequence.passes[3].readLevel == 1);
    CHECK(sequence.levelFormat.linear && !sequence.levelFormat.srgbVariant);
    CHECK(blurPassQuads(sequence.passes[0]).size() == 1);
    parameters.sourceClip = std::vector<PixelBounds>{{20, 20, 40, 40}};
    sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(sequence.passes[0].sourceClip.has_value() && blurPassQuads(sequence.passes[0]).empty());
    parameters.sourceClip = std::nullopt;
    surfaces.sourceLinear = false;
    sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur}));
    CHECK(sequence.levelFormat.srgbVariant && sequence.upsample->reinterpretsRead);
    parameters.edgeMode = BlurEdgeMode::normalize;
    CHECK(createBlurPassSequence(parameters, surfaces, {}).passes[0].divides);
    parameters.edgeMode = BlurEdgeMode::clear;
    parameters.destinationShape = std::vector<PixelBounds>{{0, 0, 200, 200}};
    surfaces.destinationLinear = true;
    sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur, Kind::linearToSRGB}));
    CHECK(sequence.passes[2].target == BlurPassTarget::destination && !sequence.passes[1].reinterpretsDestination);
    surfaces.destinationLinear = false;
    sequence = createBlurPassSequence(parameters, surfaces, {});
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::separableBlur, Kind::separableBlur}));
    CHECK(sequence.passes[1].reinterpretsDestination);
}

// Quads and edge bands emitted for render passes.
void passQuadsAndBands() {
    BlurPassSequence sequence = blur(gaussian(14));
    const BlurPass &box = sequence.passes[0];
    std::vector<BlurQuad> quads = blurPassQuads(box);
    CHECK(quads.size() == 1);
    CHECK(quads[0].rect == (std::array<float, 4>{0, 0, 50, 50}));
    CHECK(quads[0].texcoords == (std::array<float, 4>{0, 0, 200, 200}));
    std::vector<BlurQuad> bands = blurEdgeQuads(box);
    CHECK(bands.size() == 8);
    CHECK(bands[0].rect == (std::array<float, 4>{-24, 0, 0, 50}));
    CHECK(bands[7].rect == (std::array<float, 4>{50, 50, 74, 74}));
    BlurParameters replicate = gaussian(14);
    replicate.edgeMode = BlurEdgeMode::replicate;
    sequence = blur(replicate);
    bands = blurEdgeQuads(sequence.passes[0]);
    CHECK(bands[0].texcoords == (std::array<float, 4>{0.5f, 0.5f, 0.5f, 199.5f}));
    CHECK(bands[7].texcoords == (std::array<float, 4>{199.5f, 199.5f, 199.5f, 199.5f}));
    const BlurPass &sep = sequence.passes[1];
    quads = blurPassQuads(sep);
    CHECK(quads[0].texcoords[0] == sep.levelBounds[0] + 1);
    BlurParameters shaped = gaussian(14);
    shaped.destinationShape = std::vector<PixelBounds>{{0, 0, 100, 200}, {100, 0, 100, 200}};
    sequence = blur(shaped);
    CHECK(sequence.passes[0].shape->size() == 2);
    CHECK(blurPassQuads(sequence.passes[0]).size() == 2 && blurEdgeQuads(sequence.passes[0]).size() == 16);
    CHECK((*sequence.passes[0].shape)[1] == (PixelBounds{25, 0, 25, 50}));
}

// Levels exceeding maxTextureExtent are skipped.
void oversizedLevelsAreSkipped() {
    BlurCapabilities small;
    small.maxTextureExtent = 100;
    BlurPassSequence sequence = blur(gaussian(2), small);
    CHECK(sequence.passes.empty() && sequence.upsample->readLevel == -1);
    sequence = blur(gaussian(14), small);
    CHECK(kinds(sequence) == (std::vector<Kind>{Kind::boxDownsampleByFour, Kind::separableBlur, Kind::separableBlur}));
}

// Render fragments and uniform packing for box 8, box 4, separable, and normalized passes.
void renderFormFragmentsAndArguments() {
    const BlurPassSequence sequence = blur(gaussian(40));
    bool sawBoxEight = false;
    bool sawSeparable = false;
    for (const BlurPass &pass : sequence.passes) {
        const BlurRenderFragment fragment = blurRenderFragment(pass);
        CHECK(fragment != BlurRenderFragment::unsupported);
        const BlurRenderUniforms arguments = blurRenderUniforms(pass, 256, 128);
        if (pass.kind == Kind::boxDownsampleByEight) {
            sawBoxEight = true;
            CHECK(fragment == BlurRenderFragment::boxDownsampleByEight);
            const float expected[8] = {1.0f / 256, 1.0f / 128, 1.0f / 256, 3.0f / 128, 3.0f / 256, 1.0f / 128, 3.0f / 256, 3.0f / 128};
            for (int index = 0; index < 8; index++) {
                CHECK(arguments.offsets[static_cast<size_t>(index)] == expected[index]);
            }
        }
        if (pass.kind == Kind::separableBlur) {
            sawSeparable = true;
            CHECK(fragment == BlurRenderFragment::separableBlur);
            CHECK(arguments.divide == 0.0f);
            CHECK(arguments.pairCount == pass.pairCount && arguments.hasCenter == 0);
            for (int index = 0; index < pass.weightCount; index++) {
                CHECK(arguments.weights[static_cast<size_t>(index)] == pass.weights[static_cast<size_t>(index)]);
            }
            CHECK(arguments.offsets[0] == pass.offsets[0] * (1.0f / 256));
            CHECK(arguments.offsets[1] == pass.offsets[1] * (1.0f / 128));
        }
        if (pass.kind == Kind::copy) {
            CHECK(fragment == BlurRenderFragment::sample);
            CHECK(pass.edges == BlurEdgeTreatment::clear);
        }
    }
    CHECK(sawBoxEight);
    CHECK(sawSeparable);

    const BlurPassSequence four = blur(gaussian(14));
    bool sawBoxFour = false;
    for (const BlurPass &pass : four.passes) {
        if (pass.kind == Kind::boxDownsampleByFour) {
            sawBoxFour = true;
            CHECK(blurRenderFragment(pass) == BlurRenderFragment::boxDownsampleByFour);
            const BlurRenderUniforms arguments = blurRenderUniforms(pass, 64, 32);
            const float expected[8] = {-1.0f / 64, 1.0f / 32, 1.0f / 64, 1.0f / 32, -1.0f / 64, -1.0f / 32, 1.0f / 64, -1.0f / 32};
            for (int index = 0; index < 8; index++) {
                CHECK(arguments.offsets[static_cast<size_t>(index)] == expected[index]);
            }
            CHECK(arguments.weights[0] == 0.25f && arguments.weights[3] == 0.25f);
        }
    }
    CHECK(sawBoxFour);

    BlurParameters normalize = gaussian(2);
    normalize.edgeMode = BlurEdgeMode::normalize;
    const BlurPassSequence normalized = blur(normalize);
    bool sawFinalSeparable = false;
    for (const BlurPass &pass : normalized.passes) {
        if (pass.kind == Kind::separableBlur && pass.target == BlurPassTarget::destination) {
            sawFinalSeparable = true;
            CHECK(blurRenderUniforms(pass, 200, 200).divide == 1.0f);
        }
    }
    CHECK(sawFinalSeparable || normalized.outcome == BlurOutcome::upsample);
}

// Field blur for the 360 x 280 SDF scene at sigma 12:
// 4x prefiltered downsamples along x and y, then separable residual passes along x and y, followed by field resolve.
void fieldBlurUsesExpectedPassSequence() {
    const PixelBounds field = {0, 0, 360, 280};
    const PixelBounds domain = {30, 40, 300, 200};
    const BlurPassSequence sequence = sdfGaussianBlurSequence(12, 12, field, 384, 320, domain, {});
    CHECK(sequence.outcome == BlurOutcome::upsample);
    CHECK(!sequence.levelFormat.requestsEightBitFormat);
    CHECK(sequence.passes.size() == 4);
    if (sequence.passes.size() == 4) {
        const Kind expected[] = {
            Kind::prefilteredDownsampleByFour,
            Kind::prefilteredDownsampleByFour,
            Kind::separableBlur,
            Kind::separableBlur,
        };
        for (size_t index = 0; index < 4; ++index) {
            const BlurPass &pass = sequence.passes[index];
            CHECK(pass.kind == expected[index]);
            CHECK(pass.horizontal == (index % 2 == 0));
            CHECK(pass.target == BlurPassTarget::level);
            CHECK(pass.edges == BlurEdgeTreatment::replicate);
            CHECK(blurRenderFragment(pass) == BlurRenderFragment::separableBlur);
        }
        CHECK(sequence.passes[0].hasCenter && sequence.passes[0].pairCount == 6);
        CHECK(!sequence.passes[2].hasCenter && sequence.passes[2].pairCount >= 4 && sequence.passes[2].pairCount <= 7);
        CHECK(sequence.residual == BlurResidual::separable);
        const BlurUpsample &upsample = *sequence.upsample;
        CHECK(upsample.function == BlurUpsampleFunction::fieldResolve && upsample.blends);
        CHECK(upsample.readLevel == sequence.passes.back().writeLevel);
        CHECK(upsample.scissors == (std::vector<PixelBounds>{domain}));
    }
}

void levelFormatsFollowTheRequest() {
    using ipr::DestinationPrecision;
    using ipr::PixelFormat;
    BlurParameters layer;
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::Unorm8) == PixelFormat::BGRA8Unorm);
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::Float16) == PixelFormat::BGRA8Unorm);
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::Unorm16) == PixelFormat::BGRA8Unorm);
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::Unorm10) == PixelFormat::BGRA8Unorm);
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::ExtendedRange) == PixelFormat::RGBA16Float);
    layer.requestsFloatLevels = true;
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::Unorm8) == PixelFormat::RGBA16Float);
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::Unorm10) == PixelFormat::RGBA16Float);
    CHECK(blurLevelPixelFormat(layer, DestinationPrecision::Float16) == PixelFormat::RGBA16Float);
    BlurParameters prefiltered;
    prefiltered.prefilteredPerAxis = true;
    CHECK(blurLevelPixelFormat(prefiltered, DestinationPrecision::Unorm8) == PixelFormat::BGRA8Unorm);
    CHECK(blurLevelPixelFormat(prefiltered, DestinationPrecision::Unorm16) == PixelFormat::RGBA16Unorm);
    CHECK(blurLevelPixelFormat(prefiltered, DestinationPrecision::Unorm10) == PixelFormat::RGBA16Unorm);
    BlurParameters field;
    field.requestsFloatLevels = true;
    field.prefilteredPerAxis = true;
    CHECK(blurLevelPixelFormat(field, DestinationPrecision::Unorm8) == PixelFormat::RGBA16Float);
}

void intermediateFormatsFollowTheAlphaRequest() {
    using ipr::DestinationPrecision;
    using ipr::PixelFormat;
    CHECK(ipr::intermediatePixelFormat(DestinationPrecision::Unorm8) == PixelFormat::BGRA8Unorm);
    CHECK(ipr::intermediatePixelFormat(DestinationPrecision::Unorm10) == PixelFormat::RGBA16Unorm);
    CHECK(ipr::intermediatePixelFormat(DestinationPrecision::Unorm16) == PixelFormat::RGBA16Unorm);
    CHECK(ipr::intermediatePixelFormat(DestinationPrecision::Float16) == PixelFormat::RGBA16Float);
    CHECK(ipr::intermediatePixelFormat(DestinationPrecision::ExtendedRange) == PixelFormat::RGBA16Float);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"nothingIsDrawnForEmptyInputs", nothingIsDrawnForEmptyInputs},
        {"workBoundsGrowByTheGaussianReach", workBoundsGrowByTheGaussianReach},
        {"smallVariancesTakeTheSinglePass", smallVariancesTakeTheSinglePass},
        {"separablePassesInterleaveAxes", separablePassesInterleaveAxes},
        {"boxLadderFollowsTheThresholds", boxLadderFollowsTheThresholds},
        {"boxDownsampleGeometry", boxDownsampleGeometry},
        {"prefilteredLadderRunsPerAxis", prefilteredLadderRunsPerAxis},
        {"bandsFollowTheBoundsRectangle", bandsFollowTheBoundsRectangle},
        {"edgeModesShapeThePasses", edgeModesShapeThePasses},
        {"destinationShapeWritesTheLastPass", destinationShapeWritesTheLastPass},
        {"upsamplePolicy", upsamplePolicy},
        {"colorMatrixPlacement", colorMatrixPlacement},
        {"linearBlurConversions", linearBlurConversions},
        {"passQuadsAndBands", passQuadsAndBands},
        {"oversizedLevelsAreSkipped", oversizedLevelsAreSkipped},
        {"renderFormFragmentsAndArguments", renderFormFragmentsAndArguments},
        {"fieldBlurUsesExpectedPassSequence", fieldBlurUsesExpectedPassSequence},
        {"levelFormatsFollowTheRequest", levelFormatsFollowTheRequest},
        {"intermediateFormatsFollowTheAlphaRequest", intermediateFormatsFollowTheAlphaRequest},
    });
}
