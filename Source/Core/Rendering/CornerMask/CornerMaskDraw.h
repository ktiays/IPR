//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::rendering {

/// One vertex of a corner mask draw: its position in destination pixels, its corner
/// coordinate, and its texel coordinate in the packed saved copy. Laid out as the shader's `CornerMaskVertex`
/// (three float pairs).
struct CornerMaskVertex {
    std::array<float, 2> position{};
    std::array<float, 2> coordinate{};
    std::array<float, 2> savedCoordinate{};
};

/// Triangle indices for a corner mask's quads (each quad [a, b, c, d] as [a, b, c, c, d, a]),
/// shared by the draws that use them; the backend's encoding is made once.
struct CornerMaskIndices {
    std::vector<uint16_t> indices;
    /// The backend's encoding, made by `DrawListBackend::encodeCornerMaskIndices`. Core never reads it.
    mutable std::shared_ptr<void> encoded;
};

enum class CornerMaskRestore {
    attachment,
    texture,
    twoDraw,
};

/// A draw of a corner mask: the captures copied into the auxiliary attachment, or finish's restore
/// quads.
struct CornerMaskDraw {
    std::vector<CornerMaskVertex> vertices;
    std::shared_ptr<const CornerMaskIndices> indices;
    /// Destination pixels to clip space: (2 / width, -2 / height, -1, 1).
    std::array<float, 4> projection{};
    /// Restore parameters: corner curve blend, whether the corner uses continuous curvature,
    /// and whether interpolated coordinates are clamped to [-1, 0].
    std::array<float, 2> blend{};
    bool continuous = false;
    bool clampsCoordinates = false;
    CornerMaskRestore restore = CornerMaskRestore::texture;
    /// The packed restore's scissor (x, y, width, height) and the scissor restored after it.
    std::array<uint32_t, 4> scissor{};
    std::array<uint32_t, 4> restoredScissor{};
    /// For the draw records: the quads drawn and the pixels the mask saved.
    uint32_t quadCount = 0;
    uint64_t pixels = 0;
};

/// One capture of the packed copy: its rectangle in the saved surface and the offset from the
/// destination's texels to it.
struct CornerMaskSave {
    std::array<uint32_t, 4> atlas{};
    std::array<int32_t, 2> offset{};
};

/// An identity of a backend's open pass, compared to see whether a list kept the pass it was given.
struct OpenPassIdentity {
    const void *recorder = nullptr;
    uint64_t index = 0;
    uint64_t generation = 0;
    const void *encoder = nullptr;
    bool operator==(const OpenPassIdentity &) const = default;
};

} // namespace ipr::rendering
