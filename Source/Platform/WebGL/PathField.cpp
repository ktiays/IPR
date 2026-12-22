//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/PathField.h"
#include "Rendering/HalfPrecision.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ipr::webgl {

namespace {

constexpr uint32_t kTileSize = 16;
constexpr uint32_t kMaxPixelEdges = 8;
constexpr float kInfinity = 0x1.fffffep+127f;

struct Float2 {
    float x = 0;
    float y = 0;
};

struct Float4 {
    float x = 0;
    float y = 0;
    float z = 0;
    float w = 0;
};

float clampUnit(float value) {
    return std::clamp(value, 0.0f, 1.0f);
}

Float4 segmentBox(const path::PathSegment &s) {
    return {
        std::min(s.a.x, s.b.x),
        std::min(s.a.y, s.b.y),
        std::max(s.a.x, s.b.x),
        std::max(s.a.y, s.b.y),
    };
}

Float2 xRange(const path::PathSegment &s, float yLo, float yHi) {
    const float ay = s.a.y;
    const float by = s.b.y;
    const float minY = std::min(ay, by);
    const float maxY = std::max(ay, by);
    const float lo = std::max(minY, yLo);
    const float hi = std::min(maxY, yHi);
    if (hi < lo || (hi == lo && ay != by && (lo == maxY || hi == minY) && hi != maxY)) {
        return {kInfinity, -kInfinity};
    }
    if (ay == by) {
        if (ay >= yLo && ay < yHi) {
            return {std::min(s.a.x, s.b.x), std::max(s.a.x, s.b.x)};
        }
        return {kInfinity, -kInfinity};
    }
    if (hi <= lo) {
        return {kInfinity, -kInfinity};
    }
    const float m = (s.b.x - s.a.x) / (by - ay);
    const float x0 = s.a.x + (lo - ay) * m;
    const float x1 = s.a.x + (hi - ay) * m;
    return {std::min(x0, x1), std::max(x0, x1)};
}

float edgeAreaIn(const path::PathSegment &segment, Float2 pixelOrigin, float rangeLoIn, float rangeHiIn) {
    const float ax = segment.a.x - pixelOrigin.x;
    const float ay = segment.a.y - pixelOrigin.y;
    const float bx = segment.b.x - pixelOrigin.x;
    const float by = segment.b.y - pixelOrigin.y;
    const float rangeLo = rangeLoIn - pixelOrigin.y;
    const float rangeHi = rangeHiIn - pixelOrigin.y;
    if (ay == by) {
        return 0.0f;
    }
    const float sign = by > ay ? 1.0f : -1.0f;
    const float yLo = std::max(std::max(std::min(ay, by), 0.0f), rangeLo);
    const float yHi = std::min(std::min(std::max(ay, by), 1.0f), rangeHi);
    if (yHi <= yLo) {
        return 0.0f;
    }
    const float m = (bx - ax) / (by - ay);
    const float c = ax - m * ay;
    float ys[4] = {yLo, yLo, yHi, yHi};
    if (m != 0.0f) {
        const float y0 = -c / m;
        const float y1 = (1.0f - c) / m;
        ys[1] = std::clamp(std::min(y0, y1), yLo, yHi);
        ys[2] = std::clamp(std::max(y0, y1), yLo, yHi);
    }
    float result = 0.0f;
    for (int k = 0; k < 3; ++k) {
        const float ya = ys[k];
        const float yb = ys[k + 1];
        if (yb <= ya) {
            continue;
        }
        const float ym = 0.5f * (ya + yb);
        const float xm = clampUnit(m * ym + c);
        result += xm * (yb - ya);
    }
    return sign * result;
}

float edgeArea(const path::PathSegment &s, Float2 pixelOrigin) {
    return edgeAreaIn(s, pixelOrigin, -kInfinity, kInfinity);
}

float pairArea(const path::PathSegment &eIn, const path::PathSegment &fIn, Float2 pixelOrigin) {
    const float eax = eIn.a.x - pixelOrigin.x;
    const float eay = eIn.a.y - pixelOrigin.y;
    const float ebx = eIn.b.x - pixelOrigin.x;
    const float eby = eIn.b.y - pixelOrigin.y;
    const float fax = fIn.a.x - pixelOrigin.x;
    const float fay = fIn.a.y - pixelOrigin.y;
    const float fbx = fIn.b.x - pixelOrigin.x;
    const float fby = fIn.b.y - pixelOrigin.y;
    if (eay == eby || fay == fby) {
        return 0.0f;
    }
    const float yLo = std::max(std::max(std::min(eay, eby), std::min(fay, fby)), 0.0f);
    const float yHi = std::min(std::min(std::max(eay, eby), std::max(fay, fby)), 1.0f);
    if (yHi <= yLo) {
        return 0.0f;
    }
    const float sign = (eby > eay ? 1.0f : -1.0f) * (fby > fay ? 1.0f : -1.0f);
    const float me = (ebx - eax) / (eby - eay);
    const float ce = eax - me * eay;
    const float mf = (fbx - fax) / (fby - fay);
    const float cf = fax - mf * fay;
    float ys[7];
    ys[0] = yLo;
    ys[6] = yHi;
    ys[1] = (me != mf) ? std::clamp((cf - ce) / (me - mf), yLo, yHi) : yLo;
    ys[2] = (me != 0.0f) ? std::clamp(-ce / me, yLo, yHi) : yLo;
    ys[3] = (me != 0.0f) ? std::clamp((1.0f - ce) / me, yLo, yHi) : yLo;
    ys[4] = (mf != 0.0f) ? std::clamp(-cf / mf, yLo, yHi) : yLo;
    ys[5] = (mf != 0.0f) ? std::clamp((1.0f - cf) / mf, yLo, yHi) : yLo;
    constexpr std::array<std::pair<int, int>, 9> kPairs = {{
        {1, 2},
        {4, 5},
        {3, 5},
        {3, 4},
        {1, 4},
        {1, 3},
        {2, 5},
        {2, 4},
        {2, 3},
    }};
    for (const auto [i, j] : kPairs) {
        if (ys[i] > ys[j]) {
            std::swap(ys[i], ys[j]);
        }
    }
    float result = 0.0f;
    for (int k = 0; k < 6; ++k) {
        const float ya = ys[k];
        const float yb = ys[k + 1];
        if (yb <= ya) {
            continue;
        }
        const float ym = 0.5f * (ya + yb);
        const float g = clampUnit(std::min(me * ym + ce, mf * ym + cf));
        result += g * (yb - ya);
    }
    return sign * result;
}

float pairAreaClassified(
    const path::PathSegment &e,
    bool eRight,
    const path::PathSegment &f,
    bool fRight,
    Float2 pixelOrigin
) {
    if (eRight && fRight) {
        if (e.a.y == e.b.y || f.a.y == f.b.y) {
            return 0.0f;
        }
        const float yLo = std::max(std::max(std::min(e.a.y, e.b.y), std::min(f.a.y, f.b.y)), pixelOrigin.y);
        const float yHi = std::min(std::min(std::max(e.a.y, e.b.y), std::max(f.a.y, f.b.y)), pixelOrigin.y + 1.0f);
        const float sign = (e.b.y > e.a.y ? 1.0f : -1.0f) * (f.b.y > f.a.y ? 1.0f : -1.0f);
        return yHi > yLo ? sign * (yHi - yLo) : 0.0f;
    }
    if (eRight) {
        const float sign = e.b.y > e.a.y ? 1.0f : -1.0f;
        return sign * edgeAreaIn(f, pixelOrigin, std::min(e.a.y, e.b.y), std::max(e.a.y, e.b.y));
    }
    if (fRight) {
        const float sign = f.b.y > f.a.y ? 1.0f : -1.0f;
        return sign * edgeAreaIn(e, pixelOrigin, std::min(f.a.y, f.b.y), std::max(f.a.y, f.b.y));
    }
    return pairArea(e, f, pixelOrigin);
}

uint8_t packUnorm8(float value) {
    return static_cast<uint8_t>(std::floor(clampUnit(value) * 255.0f + 0.5f));
}

void writeTexel(TextureFormat format, uint8_t *destination, const std::array<float, 4> &color) {
    if (format == TextureFormat::RGBA8) {
        destination[0] = packUnorm8(color[0]);
        destination[1] = packUnorm8(color[1]);
        destination[2] = packUnorm8(color[2]);
        destination[3] = packUnorm8(color[3]);
        return;
    }
    uint16_t halfTexel[4] = {
        rendering::halfBits(color[0]),
        rendering::halfBits(color[1]),
        rendering::halfBits(color[2]),
        rendering::halfBits(color[3]),
    };
    std::memcpy(destination, halfTexel, sizeof(halfTexel));
}

} // namespace

bool supportsPathFieldFormat(TextureFormat format) {
    return format == TextureFormat::RGBA8 || format == TextureFormat::RGBA16Float;
}

bool rasterizePathField(
    std::span<const path::PathSegment> segments,
    const PathFieldParameters &parameters,
    TextureFormat format,
    std::vector<uint8_t> &bytes
) {
    if (!supportsPathFieldFormat(format) || parameters.width == 0 || parameters.height == 0) {
        return false;
    }
    const uint32_t texelBytes = bytesPerTexel(format);
    const size_t totalBytes = static_cast<size_t>(parameters.width) * parameters.height * texelBytes;
    bytes.assign(totalBytes, 0);
    if (segments.empty()) {
        return true;
    }

    const uint32_t tilesX = (parameters.width + kTileSize - 1) / kTileSize;
    const uint32_t tilesY = (parameters.height + kTileSize - 1) / kTileSize;
    const float originX = parameters.origin[0];
    const float originY = parameters.origin[1];
    const float tileSpan = static_cast<float>(kTileSize);

    // Pre-bin segments into 16-row horizontal tile bands in segment order so each tile checks only
    // segments overlapping its row band (`box.y < tileRect.w && box.w > tileRect.y`).
    std::vector<std::vector<uint32_t>> bandSegments(tilesY);
    const float rasterMaxY = originY + static_cast<float>(tilesY * kTileSize);
    for (uint32_t index = 0; index < segments.size(); ++index) {
        const Float4 box = segmentBox(segments[index]);
        if (!(box.y < rasterMaxY && box.w > originY)) {
            continue;
        }
        const int32_t firstBand = std::max<int32_t>(
            0,
            static_cast<int32_t>(std::floor((box.y - originY) / tileSpan))
        );
        const int32_t lastBand = std::min<int32_t>(
            static_cast<int32_t>(tilesY) - 1,
            static_cast<int32_t>(std::ceil((box.w - originY) / tileSpan)) - 1
        );
        for (int32_t band = firstBand; band <= lastBand; ++band) {
            const float bandMinY = originY + static_cast<float>(band * static_cast<int32_t>(kTileSize));
            const float bandMaxY = bandMinY + tileSpan;
            if (box.y < bandMaxY && box.w > bandMinY) {
                bandSegments[static_cast<size_t>(band)].push_back(index);
            }
        }
    }

    std::vector<uint32_t> tileList;
    tileList.reserve(64);

    for (uint32_t ty = 0; ty < tilesY; ++ty) {
        const auto &candidates = bandSegments[ty];
        if (candidates.empty()) {
            continue;
        }
        const float tileMinY = originY + static_cast<float>(ty * kTileSize);
        const float tileMaxY = tileMinY + tileSpan;
        const uint32_t pixelEndY = std::min(parameters.height, (ty + 1) * kTileSize);

        for (uint32_t tx = 0; tx < tilesX; ++tx) {
            const float tileMinX = originX + static_cast<float>(tx * kTileSize);
            const float tileMaxX = tileMinX + tileSpan;

            tileList.clear();
            int backdropFillWinding = 0;
            int backdropStrokeWinding = 0;

            for (const uint32_t segIndex : candidates) {
                const path::PathSegment &s = segments[segIndex];
                const Float2 xr = xRange(s, tileMinY, tileMaxY);
                if (xr.y < tileMinX) {
                    continue;
                }
                const Float4 box = segmentBox(s);
                const bool touchesX = xr.x < tileMaxX;
                const bool vertexInBand = (box.y > tileMinY && box.y < tileMaxY) || (box.w > tileMinY && box.w < tileMaxY);
                if (touchesX || vertexInBand) {
                    tileList.push_back(segIndex);
                    continue;
                }
                const int crossing = s.b.y > s.a.y ? 1 : -1;
                if (s.set == static_cast<uint32_t>(path::FieldSet::Fill)) {
                    backdropFillWinding += crossing;
                } else if (s.set == static_cast<uint32_t>(path::FieldSet::Stroke)) {
                    backdropStrokeWinding += crossing;
                }
            }

            if (tileList.empty() && backdropFillWinding == 0 && backdropStrokeWinding == 0) {
                continue;
            }

            const uint32_t pixelEndX = std::min(parameters.width, (tx + 1) * kTileSize);
            for (uint32_t py = ty * kTileSize; py < pixelEndY; ++py) {
                const float pixelMinY = originY + static_cast<float>(py);
                const float pixelMaxY = pixelMinY + 1.0f;
                uint8_t *rowOut = bytes.data() + static_cast<size_t>(py) * parameters.width * texelBytes;

                for (uint32_t px = tx * kTileSize; px < pixelEndX; ++px) {
                    const float pixelMinX = originX + static_cast<float>(px);
                    const float pixelMaxX = pixelMinX + 1.0f;
                    const Float2 pixelOrigin{pixelMinX, pixelMinY};

                    float sumFill = 0.0f;
                    float sumStroke = 0.0f;
                    int spanFill = 0;
                    int spanStroke = 0;
                    uint32_t fillEdges[kMaxPixelEdges];
                    uint32_t strokeEdges[kMaxPixelEdges];
                    uint32_t fillCount = 0;
                    uint32_t strokeCount = 0;
                    bool listed = true;

                    for (const uint32_t i : tileList) {
                        const path::PathSegment &s = segments[i];
                        const Float2 xr = xRange(s, pixelMinY, pixelMaxY);
                        if (xr.y < pixelMinX || s.a.y == s.b.y) {
                            continue;
                        }
                        const bool spansRow = std::min(s.a.y, s.b.y) <= pixelMinY && std::max(s.a.y, s.b.y) >= pixelMaxY;
                        const bool right = xr.x >= pixelMaxX;
                        const int crossing = s.b.y > s.a.y ? 1 : -1;
                        if (right && spansRow) {
                            if (s.set == static_cast<uint32_t>(path::FieldSet::Fill)) {
                                spanFill += crossing;
                            } else if (s.set == static_cast<uint32_t>(path::FieldSet::Stroke)) {
                                spanStroke += crossing;
                            }
                            continue;
                        }
                        const float area = edgeArea(s, pixelOrigin);
                        const uint32_t tag = right ? 0x80000000u : 0u;
                        if (s.set == static_cast<uint32_t>(path::FieldSet::Fill)) {
                            sumFill += area;
                            if (fillCount < kMaxPixelEdges) {
                                fillEdges[fillCount++] = i | tag;
                            } else {
                                listed = false;
                            }
                        } else if (s.set == static_cast<uint32_t>(path::FieldSet::Stroke)) {
                            sumStroke += area;
                            if (strokeCount < kMaxPixelEdges) {
                                strokeEdges[strokeCount++] = i | tag;
                            } else {
                                listed = false;
                            }
                        }
                    }

                    const float wF = static_cast<float>(backdropFillWinding + spanFill);
                    const float wS = static_cast<float>(backdropStrokeWinding + spanStroke);
                    const float areaFill = clampUnit(wF + sumFill);
                    const float areaStroke = clampUnit(wS + sumStroke);
                    if (areaFill <= 0.0f && areaStroke <= 0.0f) {
                        continue;
                    }

                    float areaBoth = 0.0f;
                    if (areaFill > 0.0f && areaStroke > 0.0f) {
                        float pairs = 0.0f;
                        if (listed) {
                            for (uint32_t a = 0; a < fillCount; ++a) {
                                const path::PathSegment &e = segments[fillEdges[a] & 0x7FFFFFFFu];
                                const bool eRight = (fillEdges[a] & 0x80000000u) != 0u;
                                for (uint32_t b = 0; b < strokeCount; ++b) {
                                    const path::PathSegment &f = segments[strokeEdges[b] & 0x7FFFFFFFu];
                                    const bool fRight = (strokeEdges[b] & 0x80000000u) != 0u;
                                    pairs += pairAreaClassified(e, eRight, f, fRight, pixelOrigin);
                                }
                            }
                        } else {
                            for (const uint32_t ia : tileList) {
                                const path::PathSegment &e = segments[ia];
                                if (e.set != static_cast<uint32_t>(path::FieldSet::Fill) || e.a.y == e.b.y) {
                                    continue;
                                }
                                const Float2 xe = xRange(e, pixelMinY, pixelMaxY);
                                const bool eSpans = std::min(e.a.y, e.b.y) <= pixelMinY && std::max(e.a.y, e.b.y) >= pixelMaxY;
                                const bool eRight = xe.x >= pixelMaxX;
                                if (xe.y < pixelMinX || (eRight && eSpans)) {
                                    continue;
                                }
                                for (const uint32_t ib : tileList) {
                                    const path::PathSegment &f = segments[ib];
                                    if (f.set != static_cast<uint32_t>(path::FieldSet::Stroke) || f.a.y == f.b.y) {
                                        continue;
                                    }
                                    const Float2 xf = xRange(f, pixelMinY, pixelMaxY);
                                    const bool fSpans = std::min(f.a.y, f.b.y) <= pixelMinY && std::max(f.a.y, f.b.y) >= pixelMaxY;
                                    const bool fRight = xf.x >= pixelMaxX;
                                    if (xf.y < pixelMinX || (fRight && fSpans)) {
                                        continue;
                                    }
                                    pairs += pairAreaClassified(e, eRight, f, fRight, pixelOrigin);
                                }
                            }
                        }
                        areaBoth = std::clamp(wF * wS + wS * sumFill + wF * sumStroke + pairs, 0.0f, std::min(areaFill, areaStroke));
                    }

                    const float fillFactor = areaFill - parameters.strokeColor[3] * areaBoth;
                    const std::array<float, 4> color = {
                        parameters.strokeColor[0] * areaStroke + parameters.fillColor[0] * fillFactor,
                        parameters.strokeColor[1] * areaStroke + parameters.fillColor[1] * fillFactor,
                        parameters.strokeColor[2] * areaStroke + parameters.fillColor[2] * fillFactor,
                        parameters.strokeColor[3] * areaStroke + parameters.fillColor[3] * fillFactor,
                    };
                    writeTexel(format, rowOut + static_cast<size_t>(px) * texelBytes, color);
                }
            }
        }
    }
    return true;
}

bool PathFieldRasterizer::record(
    FrameEncoder &encoder,
    std::span<const path::PathSegment> segments,
    const PathFieldParameters &parameters,
    const rendering::SurfaceRef &target,
    uint32_t x,
    uint32_t y
) {
    const Texture *destination = texture(target);
    if (!destination) {
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!rasterizePathField(segments, parameters, destination->format(), bytes)) {
        return false;
    }
    const uint32_t width = parameters.width;
    const uint32_t height = parameters.height;
    encoder.appendNativeBlit({}, {target}, [target, x, y, width, height, bytes = std::move(bytes)](StateCache &) {
        if (Texture *slot = texture(target)) {
            slot->upload(0, x, y, width, height, bytes.data());
        }
    });
    return true;
}

} // namespace ipr::webgl
