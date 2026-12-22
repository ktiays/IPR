//
//  Created by ktiays on 2026/1/26.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#if defined(__METAL_VERSION__)

#define IPR_SHADER_ATTRIBUTE(n) [[ attribute(n) ]]
#define IPR_SHADER_POSITION [[ position ]]
#define IPR_SHADER_FLAT [[ flat ]]
#define IPR_SHADER_THREAD thread
#define IPR_SHADER_CEIL(x) metal::ceil(x)
#define IPR_SHADER_EXP(x) metal::exp(x)

#else

#include <math.h>
#include <simd/simd.h>
#include <stdint.h>

#define IPR_SHADER_ATTRIBUTE(n)
#define IPR_SHADER_POSITION
#define IPR_SHADER_FLAT
#define IPR_SHADER_THREAD
#define IPR_SHADER_CEIL(x) ceil(x)
#define IPR_SHADER_EXP(x) exp(x)

#endif

/// Types shared by the shaders and the host code that binds them. Entry points stay at global
/// scope in the `.metal` files; their names are listed once for the host in
/// `ipr::metal::shaderFunction` (Metal/ShaderResources.h).
namespace ipr {
namespace shader {

#if defined(__METAL_VERSION__)
typedef float2 Float2;
typedef float4 Float4;
/// Scalar of code compiled for both the host and the GPU: the GPU has no double.
typedef float Scalar;
#else
typedef simd_float2 Float2;
typedef simd_float4 Float4;
typedef double Scalar;
#endif

/// An input's texels mapped onto the output: its atlas rect and initialized sample rect,
/// normalized for sampling, and the frame they cover in output pixels.
struct InputRegion {
    Float4 atlasRect;
    Float4 sampleRect;
    Float2 frameMin;
    Float2 frameMax;
};

struct SDFFieldInput {
    Float4 atlasRectPx;
    Float4 sampleRectPx;
    Float2 frameMin;
    Float2 frameMax;
    Float4 elementMatrix;
    Float2 elementOffset;
    Float2 halfSize;
    Float4 radii;
    Float4 gradientMatrix;
    Float2 blend;
    float ovalization;
    int32_t perCorner;
    int32_t inlined;
    /// Zero when the reader has no field: every texel reads (0, 0, 0, 0).
    int32_t present;
    int32_t padding[2];
};

/// One element drawn into a field surface: radii by quadrant of the centered point ((+x, +y), (−x, +y), (+x,
/// −y), (−x, −y)), negative for a continuous curve; the small-size blend toward a circular corner per axis; the
/// gradient matrix s·T⁻¹ that turns the element's gradient into the SDF layer's orientation; the union's
/// smoothness.
struct SDFElementUniforms {
    Float4 radii;
    Float4 gradientMatrix;
    Float2 halfSize;
    Float2 blend;
    /// The field surface's size in pixels.
    Float2 targetSize;
    float ovalization;
    float smoothness;
    int32_t perCorner;
    /// Nonzero for nine-part edge or center cells evaluated with the box distance function.
    int32_t box;
    int32_t padding[2];
};

/// A vertex of an element's quad: its position in the field surface's pixels and the element's
/// centered point × s there.
struct SDFElementVertex {
    Float2 position;
    Float2 coordinate;
};

/// The glass displacement effect: height,
/// curvature, the SDF layer's `effectOffset` and maskOffset; the cosine and sine of the angle.
struct SDFGlassDisplacementUniforms {
    SDFFieldInput field;
    Float4 parameters;
    Float2 rotation;
    Float2 padding;
};

/// One draw of the key-fill highlight effect:
/// two lights, each (height, cosine of its spread, bias, direction), the curvature, the
/// `effectOffset`, whether distances are divided by the gradient's length, and the two colours.
struct SDFKeyFillHighlightUniforms {
    SDFFieldInput field;
    Float4 first;
    Float4 second;
    Float2 firstDirection;
    Float2 secondDirection;
    Float4 firstColor;
    Float4 secondColor;
    float curvature;
    float effectOffset;
    int32_t normalizesDistance;
    float padding;
};

/// Key-fill highlight with its diffuse lobes combined in one draw for opposite key and fill
/// directions: the key, fill, diffuse key, and diffuse fill lobes, each (height, cosine of
/// its spread, bias).
struct SDFDiffuseKeyFillHighlightUniforms {
    SDFFieldInput field;
    Float4 key;
    Float4 fill;
    Float4 diffuseKey;
    Float4 diffuseFill;
    Float4 keyColor;
    Float4 fillColor;
    Float2 keyDirection;
    float curvature;
    float effectOffset;
    int32_t normalizesDistance;
    int32_t padding[3];
};

/// The visualization effect: contour frequency
/// 0.1 per point and the `effectOffset`.
struct SDFVisualizationUniforms {
    SDFFieldInput field;
    float frequency;
    float effectOffset;
    Float2 padding;
};

struct DisplacementMapUniforms {
    InputRegion input;
    Float4 mapAtlasRect;
    Float4 mapSampleRect;
    Float2 mapFrameMin;
    Float2 mapFrameMax;
    /// The displacement of a unit map vector in pixels along each axis: the amount in layer
    /// points times the render scale and the context mapping's scale on that axis.
    Float2 amount;
    int32_t hasMap;
};

struct VertexIn {
    Float2 position IPR_SHADER_ATTRIBUTE(0);
    Float2 texCoord IPR_SHADER_ATTRIBUTE(1);
};

/// Per-instance data for the main compositing pass. All rects are (minX, minY, maxX, maxY).
struct RoundedClipData {
    Float4 bounds; // center relative to entry in local points, half size in clip points
    Float4 radii; // top-left, bottom-left, bottom-right, top-right
    Float4 blendX;
    Float4 blendY;
    /// A corner mask's regions (minX, minY, maxX, maxY in clip points about the center;
    /// ipr::rendering::RoundedClip::maskRegions), where the clip covers everything: their count in
    /// `maskRegionInfo`.
    Float4 maskRegions[4];
    uint32_t continuous;
    uint32_t maskRegionInfo;
    Float2 scale; // clip points per local point (ipr::rendering::RoundedClip::scale)
};

struct InstanceData {
    /// Normalised UV rect mapped onto the whole quad (may be clip-cropped). For a solid fill, its
    /// premultiplied color instead.
    Float4 atlasRect;
    /// Normalised UV rect of the initialised source region; sampling is clamped to its texel centres.
    Float4 sampleRect;
    /// NDC rect of the whole quad (left, top, right, bottom).
    Float4 positionRect;
    /// The part of the quad this instance rasterizes (ipr::rendering::CompositeInstance::piece).
    Float4 pieceRect;
    /// The whole quad's origin in target pixels and the reciprocal of its pixel size: fragments
    /// map their position through it, never through the piece they belong to.
    Float4 pixelMap;
    /// Distances in points from the quad's left, top, right, and bottom edges inward to the
    /// content edges antialiased by coverage; negative for an edge drawn without coverage antialiasing.
    Float4 edgeCoverage;
    /// The draw color's red, green and blue over its alpha (`opacity`): the color is
    /// (tint × opacity, opacity) (one for a plain opacity).
    Float4 tint;
    Float2 localSize;
    float opacity;
    uint32_t clipOffset;
    uint32_t clipCount;
};

struct VertexOut {
    Float4 position IPR_SHADER_POSITION;
    Float4 atlasRect IPR_SHADER_FLAT;
    Float4 sampleRect IPR_SHADER_FLAT;
    Float4 pixelMap IPR_SHADER_FLAT;
    Float4 edgeCoverage IPR_SHADER_FLAT;
    Float4 tint IPR_SHADER_FLAT;
    Float2 localSize IPR_SHADER_FLAT;
    float opacity IPR_SHADER_FLAT;
    uint32_t clipOffset IPR_SHADER_FLAT;
    uint32_t clipCount IPR_SHADER_FLAT;
};

/// Vertex of the shared full-screen triangle strip used by filter passes.
struct FullScreenVertex {
    Float2 position;
    Float2 texCoord;
};

/// A rectangle of a staging texture written with one value (`atlasRegionFillKernel`): a uniform
/// fill's raster, or zero where no raster lies.
struct AtlasRegionFill {
    uint32_t originX;
    uint32_t originY;
    uint32_t width;
    uint32_t height;
    /// The texel value, premultiplied.
    Float4 color;
};

/// One polygon edge of a prepared path, in raster pixels relative to the raster origin. `set`
/// tags the polygon set the edge belongs to (see PathFieldSet).
struct PathSegment {
    Float2 a;
    Float2 b;
    uint32_t set;
    uint32_t padding;
};

enum PathFieldSet {
    /// The union of fill and stroke regions (not read by the kernel).
    PathFieldSetUnion = 0,
    /// The fill region (coverage mode).
    PathFieldSetFill = 1,
    /// The stroke region (coverage mode).
    PathFieldSetStroke = 2,
};

enum PathFieldMode {
    /// Exact pixel-area coverage of fill and stroke, composited stroke over fill, premultiplied.
    PathFieldModeCoverage = 1,
};

/// Parameters of the path field kernel. The kernel runs one 16 x 16 threadgroup per tile and
/// bins segments per tile before evaluating pixels.
struct PathFieldParams {
    uint32_t width;
    uint32_t height;
    uint32_t segmentCount;
    uint32_t mode;
    /// The path pixel written at texel `outputOrigin`: a region of a larger raster is evaluated in
    /// place.
    float originX;
    float originY;
    /// The texel the raster's first pixel is written to: a raster is written into a region of the
    /// frame's atlas staging texture.
    uint32_t outputOriginX;
    uint32_t outputOriginY;
    /// Premultiplied colors (coverage mode).
    Float4 fillColor;
    Float4 strokeColor;
};

enum PathFieldLimits {
    /// Tile size of the path field kernel, in pixels.
    PathFieldTileSize = 16,
    /// Capacity of each per-tile candidate list in threadgroup memory. Overflow falls back to a
    /// full scan for that tile (correct, slower).
    /// Kept at the size two lists had in a 16 KiB budget with 32 bytes of tile state.
    PathFieldCandidateCapacity = (16 * 1024 - 32) / (2 * 4),
    /// Per-set edge lists a pixel keeps for the intersection integral; beyond that the same exact
    /// sum runs over the tile list directly.
    PathFieldMaxPixelEdges = 8,
};

struct GlassDrawUniforms {
    /// The inline element (SDF shape) or the field surface's region (texture shape).
    SDFFieldInput field;
    /// Backdrop source normalized coordinate = pixel * xy + zw.
    Float4 sourceMap;
    Float4 sourceTextureMap;
    /// Valid normalized texel bounds (min, max) for clamping source reads.
    Float4 sourceClamp;
    /// Shape texture normalized coordinate = pixel * xy + zw, and its valid texel clamp bounds.
    Float4 shapeMap;
    Float4 shapeClamp;
    /// The texture path's quad in target pixels (min, max).
    Float4 quad;
    /// Inline SDF nine-part geometry in centered element space: main rectangle half-extent, inner grid
    /// lines of the nine-part split, outer shadow/ring quad, and whether per-corner radii are active.
    Float2 partHalfExtent;
    Float2 partInner;
    Float4 outerRect;
    int32_t perCorner;
    int32_t nineParts;
    int32_t drawsCenter;
    int32_t outerParts;
    float edrScale;
    int32_t padding[3];
};

#if defined(__METAL_VERSION__)
typedef int2 BlurSourceInt2;
#else
typedef simd_int2 BlurSourceInt2;
#endif

/// IPR's preparation of a blur's source (`ipr::metal::prepareBlurSource`, BlurSource.metal): target texel `p`
/// is the source's texel `targetOrigin + p`, whose centre is the target's pixel `targetOrigin + p - anchor +
/// 0.5`, read from the input through `input`. Texels at or beyond `targetSize`, and those whose position falls
/// outside the input, are transparent.
struct BlurSourceCopyUniforms {
    InputRegion input;
    BlurSourceInt2 anchor;
    BlurSourceInt2 targetOrigin;
    BlurSourceInt2 targetSize;
};

/// One vertex of a blur's render pass: its position in the target surface's units and its texture coordinate in
/// the read surface's texels.
struct BlurPassVertex {
    Float2 position;
    Float2 texcoord;
};

struct BlurKeptSourceVertex {
    Float2 position;
    Float2 texcoord;
    Float2 sourceTexcoord;
};

/// The vertex transforms of the punch-out draw: the target's projection and both surfaces' inverse
/// allocations.
struct BlurKeptSourceVertexUniforms {
    Float4 projection;
    Float2 textureScale;
    Float2 sourceTextureScale;
};

/// The inverted shadow's upsample: the draw colour and the upsample's quad (x0, y0, x1, y1) in the
/// destination's texels, outside which the colour is drawn alone.
struct BlurSurroundUniforms {
    Float4 color;
    Float4 quad;
};

struct BlurPassVertexUniforms {
    Float4 projection;
    Float2 textureScale;
    Float2 padding;
};

/// Fragment uniforms for render-form blur passes: offsets in normalised texture coordinates,
/// per-tap weights, divide flag, EDR scale, pair count, and center-tap indicator.
struct BlurRenderFragmentUniforms {
    Float2 offset[8];
    Float4 weight[2];
    float divide;
    float edrScale;
    int32_t pairCount;
    int32_t hasCenter;
};

struct BlurPassFragmentUniforms {
    Float2 offset[4];
    Float4 weight;
    float divide;
    float edrScale;
    Float2 padding;
};

/// One vertex of a backdrop capture's copy draw: its
/// position in buffer texels and its texture coordinate in source texels.
struct BackdropCopyVertex {
    Float2 position;
    Float2 texcoord;
};

/// Copy draw uniforms: buffer and source texture sizes (converting positions to clip space and
/// texcoords to normalized coordinates) plus 4-tap and 16-tap downsample offsets and weights.
struct BackdropCopyUniforms {
    Float2 targetSize;
    Float2 sourceSize;
    Float4 offsets[4];
    float weights[4];
};

/// The compute form of a backdrop capture's copy: the dispatch's header, followed by its copy records: the union's
/// origin in destination texels, the record count and whether the destination is cleared outside
/// the records (its clear-pending bit).
struct BackdropComputeHeader {
    uint32_t originX;
    uint32_t originY;
    uint32_t quadCount;
    uint32_t clears;
};

/// One record (`BackdropQuadParams`, 48 bytes): destination texel `p` reads source pixel
/// `src + delta · p`; the one-sample copy clamps it to `clamp` (minX, minY, maxX, maxY); the record
/// writes the texels in `region` (x0, y0, x1, y1, far edges exclusive).
struct BackdropQuadParams {
    Float2 src;
    Float2 delta;
    Float4 clamp;
    uint32_t region[4];
};

/// Downsample tap parameters: offsets in source pixels, four-tap weights, and mode
/// (1: four taps, 2: sixteen taps).
struct BackdropDownsampleParams {
    Float2 offsets[4];
    Float4 weights;
    uint32_t mode;
    uint32_t padding[3];
};

struct VariableBlurCopyUniforms {
    InputRegion input;
    Float2 origin;
    uint32_t width;
    uint32_t height;
};

struct VariableBlurMirrorCopyUniforms {
    InputRegion input;
    Float2 origin;
    Float2 clampMin;
    Float2 clampMax;
    uint32_t width;
    uint32_t height;
    int32_t skipsBaseLevel;
};

struct VariableBlurDownsampleUniforms {
    Float2 texel;
    uint32_t width;
    uint32_t height;
};

/// Variable blur draw uniforms. Drawable pixel `p` reads the chain at
/// `(p + chainOrigin) / chainSize`. Its blur radius is `maxBlur` (1.6 times the radius in pixels)
/// times the mask's alpha at the pixel (one without a mask, zero outside the mask frame); the level
/// of detail is `max(0, log2(r < 2 ? r / 2 + 1 : r))`, read with four samples on the diagonals at
/// that level, `lod * tap` apart. With `normalizesEdges` the colour is divided by the blurred
/// coverage. With `drawsFill` the fill, the chain read the same way at `fillRadius` with two
/// samples, blends over the blur on straight colours: darken and lighten together, then normal,
/// each opacity weighted by the fill mask's alpha. With `fade` the result is scaled by
/// `saturate(25 r - 0.5)`. Outside the input's frame the output is transparent.
struct VariableBlurUniforms {
    Float4 maskAtlasRect;
    Float4 maskSampleRect;
    Float2 maskFrameMin;
    Float2 maskFrameMax;
    Float4 fillMaskAtlasRect;
    Float4 fillMaskSampleRect;
    Float2 fillMaskFrameMin;
    Float2 fillMaskFrameMax;
    Float2 inputFrameMin;
    Float2 inputFrameMax;
    Float2 chainOrigin;
    Float2 chainSize;
    Float2 tap;
    Float2 drawableSize;
    float maxBlur;
    float fillRadius;
    float darkenOpacity;
    float lightenOpacity;
    float normalOpacity;
    int32_t hasMask;
    int32_t hasFillMask;
    int32_t drawsFill;
    int32_t normalizesEdges;
    int32_t fade;
};

struct ColorMatrixDrawUniforms {
    Float4 columns[5];
    uint32_t operation;
};

/// A gradient layer's fill (`ipr::rendering::GradientDraw`): coordinate function values, the
/// function (`GradientCoordinateFunction`: 0 axial, 1 radial, 2 conic), and the dither noise scale
/// (noise amplitude times destination precision step, rounded to binary16; zero disables dither).
struct GradientDrawUniforms {
    Float4 coordinates;
    uint32_t function;
    float noiseScale;
};

/// A layer's mask where its entry is composited (`ipr::rendering::LayerMaskDraw`): the entry's texture
/// coordinates to the mask's (`uv * transform.xy + transform.zw`), the mask's drawn texels (min, max) and
/// whether the mask's complement applies.
struct LayerMaskUniforms {
    Float4 transform;
    Float4 sampleRect;
    uint32_t inverts;
};

/// Uniforms of a color-matrix node drawn into a surface or in place: output pixel `p` reads the
/// input at raster pixel `p`, mapped through the input's frame and atlas rect and clamped to its
/// sample rect (transparent outside the frame), or the destination at `p`; `color` is the draw color
/// the operation's result is multiplied by.
struct ColorMatrixUniforms {
    InputRegion input;
    Float4 columns[5];
    Float4 color;
    uint32_t operation;
};

/// Input mapping and scalar parameters for opacity-pair compensation.
struct OpacityPairUniforms {
    InputRegion input;
    float amount;
    float transparentAmount;
};

struct ChromaticAberrationUniforms {
    InputRegion input;
    /// The input surface's bounds in the pass's pixels (minX, minY, maxX, maxY).
    Float4 bounds;
    /// The node's domain of definition in the pass's pixels (minX, minY, maxX, maxY), drawn by pixel centre.
    Float4 domain;
    Float2 redOffset;
    Float2 greenOffset;
    Float2 blueOffset;
    int32_t extendsEdges;
    int32_t padding;
};

/// Uniforms of the luminance curve map pass.
struct LuminanceCurveMapUniforms {
    InputRegion input;
    Float4 coefficients;
    float amount;
    float padding[3];
};

/// Uniforms of the luminance color map pass.
struct LuminanceColorMapUniforms {
    InputRegion input;
    Float4 addColor;
    float amount;
    float overlayOpacity;
    uint32_t hasColorMap;
    uint32_t padding;
};

/// Uniforms of the vibrant color matrix pass: the input mapping of the color matrix pass, the
/// same matrix rows, the straight-color limit (zero for none) with the hue-preserving switch, and
/// the coverage's region when `hasCoverage` is set (a coverage frame of zero size covers nothing).
struct VibrantColorMatrixUniforms {
    InputRegion input;
    Float4 coverageAtlasRect;
    Float4 coverageSampleRect;
    Float2 coverageFrameMin;
    Float2 coverageFrameMax;
    Float4 red;
    Float4 green;
    Float4 blue;
    Float4 alpha;
    Float4 bias;
    float clampLimit;
    int32_t preservesHue;
    int32_t hasCoverage;
    int32_t padding;
};

/// Uniforms of the alpha threshold pass: output pixel `p` samples the input's alpha at its four
/// corners, raster positions `p` and `p + 1`, mapped through the input's frame and atlas rect and
/// clamped to `inputSampleRect`; a pixel outside the input frame produces nothing. `color` is the
/// premultiplied output color and `amount` the threshold.
struct AlphaThresholdUniforms {
    InputRegion input;
    Float4 color;
    float amount;
    float padding[3];
};

/// Uniforms of the alpha smooth threshold pass: output pixel `p` reads the input's alpha at raster
/// pixel `p` like the color matrix pass (transparent outside the frame), maps it to `t =
/// saturate((alpha - start) * inverseRange)` (an `inverseRange` of zero paints nothing) and scales
/// the premultiplied `color` by the gain of `t` with `amount` in [0, 1].
struct AlphaSmoothThresholdUniforms {
    InputRegion input;
    Float4 color;
    float start;
    float inverseRange;
    float amount;
    float padding;
};

/// Inverse homography maps destination pixel centres to source-frame point coordinates.
struct ProjectionUniforms {
    uint32_t roundedClipCount;
    Float4 inverseX;
    Float4 inverseY;
    Float4 inverseW;
    Float4 sourceFrame;
    Float4 atlasRect;
    Float4 sampleRect;
    Float4 clipRect;
    Float2 drawableSize;
};

/// A mesh draw (`rendering::MeshDraw`): the clip-space matrix as four columns, the source's coordinate
/// clamp (min u, min v, max u, max v) and up to four half-planes a · x + b · y + c ≥ 0 in target pixels.
struct MeshUniforms {
    Float4 matrix[4];
    Float4 textureClamp;
    Float4 clipPlanes[4];
    uint32_t clipPlaneCount;
};

/// A vertex of a mesh draw (`rendering::MeshDrawVertex`).
struct MeshVertex {
    Float4 position;
    Float2 texcoord;
};

/// One region of a corner mask: the saved copy's texel for a target
/// texel is the target texel plus `savedOffset`, for saving and restoring alike.
struct CornerMaskUniforms {
#if defined(__METAL_VERSION__)
    int2 savedOffset;
#else
    simd_int2 savedOffset;
#endif
};

/// Uniforms of `backdropAverageLumaKernel` and `backdropSumLumaKernel`:
/// `origin` and exclusive `bounds` in source texels, `iterations` per thread in the second pass and `threadGroupCount`.
struct BackdropLumaUniforms {
    uint32_t originX;
    uint32_t originY;
    uint32_t boundsX;
    uint32_t boundsY;
    uint32_t iterations;
    uint32_t threadGroupCount;
};

#if defined(__METAL_VERSION__)

/// Output of the shared full-screen vertex function `fullScreenVertex` (Shaders.metal).
struct FullScreenVertexOut {
    float4 position [[position]];
    float2 texCoord;
};

/// Clamps a UV to the texel-centre range of `sampleRect` so that linear filtering never reads
/// texels outside the initialised source region. If the region is narrower than a texel the
/// clamp collapses to that texel's centre.
static inline float2 clampUVToSampleRect(float2 uv, float4 sampleRect, float2 textureSize) {
    float2 halfTexel = 0.5 / textureSize;
    float2 lo = sampleRect.xy + halfTexel;
    float2 hi = sampleRect.zw - halfTexel;
    return metal::clamp(uv, metal::min(lo, hi), metal::max(lo, hi));
}

/// An output pixel position in the input's frame: [0, 1) inside it.
static inline float2 inputLocal(InputRegion input, float2 position) {
    return (position - input.frameMin) / (input.frameMax - input.frameMin);
}

/// The texture coordinate of a frame-local position, clamped to the input's initialized texels.
static inline float2 inputUV(InputRegion input, float2 local, float2 textureSize) {
    return clampUVToSampleRect(metal::mix(input.atlasRect.xy, input.atlasRect.zw, local), input.sampleRect, textureSize);
}

/// The input's color at an output pixel position; transparent outside its frame. The sample is
/// taken for every pixel, so derivatives stay uniform.
static inline float4 sampleInput(metal::texture2d<float> texture, metal::sampler textureSampler, InputRegion input, float2 position) {
    float2 local = inputLocal(input, position);
    float2 size = float2(texture.get_width(), texture.get_height());
    float4 color = texture.sample(textureSampler, inputUV(input, metal::clamp(local, 0.0, 1.0), size));
    return metal::all(local >= 0.0) && metal::all(local < 1.0) ? color : float4(0.0);
}

#endif

} // namespace shader
} // namespace ipr
