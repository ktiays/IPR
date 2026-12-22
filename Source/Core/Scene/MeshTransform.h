//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include "Scene/Volume.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace ipr {

enum class MeshDepthNormalization : uint8_t {
    Absolute = 0,
    None = 1,
    Width = 2,
    Height = 3,
    Min = 4,
    Max = 5,
    Average = 6,
};

/// Source texture coordinates and the corresponding destination position.
struct MeshVertex {
    std::array<float, 2> from{};
    std::array<float, 3> to{};

    bool operator==(const MeshVertex &) const = default;
};

/// A face of a mesh transform as a client gives it: four vertex indices and the crease
/// weight of each of its edges. The weight of `weights[k]` belongs to the edge from vertex `k − 1` (mod 4)
/// to vertex `k`.
struct MeshFace {
    std::array<uint32_t, 4> indices{};
    std::array<float, 4> weights{};
};

struct MeshEdge {
    /// The edge point subdivision made for this edge; zero otherwise.
    uint32_t vertex = 0;
    /// The crease weight. Pairing raises the lower weight of two paired edges to the higher.
    float weight = 0;
    /// The matching edge of the neighbouring face, or −1 for an edge on the mesh's boundary. Zero until the
    /// edges are paired.
    int32_t pair = 0;
};

/// A quad mesh with per-edge crease weights and optional subdivision.
class MeshTransform : public std::enable_shared_from_this<MeshTransform> {
    struct Passkey {
        explicit Passkey() = default;
    };

    public:
    static std::shared_ptr<const MeshTransform> create(
        std::vector<MeshVertex> vertices,
        const std::vector<MeshFace> &faces,
        MeshDepthNormalization depthNormalization = MeshDepthNormalization::None,
        int32_t subdivisionSteps = -1,
        bool replicatesEdges = false,
        bool preallocatesBounds = false
    );

    MeshTransform(Passkey, size_t vertexCount, size_t faceCount, int32_t subdivisionSteps);

    MeshTransform(Passkey, const MeshTransform &other);

    MeshTransform(const MeshTransform &) = delete;
    MeshTransform &operator=(const MeshTransform &) = delete;

    const std::vector<MeshVertex> &vertices() const {
        return vertices_;
    }

    /// The four vertex indices of each face.
    const std::vector<std::array<uint32_t, 4>> &faces() const {
        return faces_;
    }

    const std::vector<MeshEdge> &edges() const;

    MeshDepthNormalization depthNormalization() const {
        return depthNormalization_;
    }

    /// The subdivision level the client asked for; negative for the renderer's default.
    int32_t subdivisionSteps() const {
        return subdivisionSteps_;
    }

    /// The level the renderer subdivides the mesh to: `subdivisionSteps` when it is not below zero, else 3.
    int32_t renderedSubdivisionSteps() const {
        return subdivisionSteps_ > -1 ? subdivisionSteps_ : 3;
    }

    /// The number of times this mesh was subdivided from the client's.
    int32_t subdivisionLevel() const {
        return subdivisionLevel_;
    }

    bool replicatesEdges() const {
        return replicatesEdges_;
    }

    bool preallocatesBounds() const {
        return preallocatesBounds_;
    }

    /// Checks face indices and topology before using the mesh in a draw.
    bool isValid() const;

    uint32_t distinctEdgeCount() const;

    float smallestEdgeWeight() const;

    /// Bounds of the mesh in source coordinates.
    Rect fromBounds() const;

    /// Bounds of the mesh in destination coordinates.
    Volume toVolume() const;

    /// Source bounds mapped into the supplied layer rectangle.
    Rect bounds(const Rect &rect) const;

    /// Destination volume after applying the layer rectangle and depth normalization.
    Volume frame(const Rect &rect) const;

    Rect applyRect(const Rect &clip, const Rect &layerBounds) const;

    Volume applyVolume(const Rect &clip, const Rect &layerBounds) const;

    Rect unapplyRect(const Rect &clip, const Rect &layerBounds) const;

    /// The scale and translation that map the stored coordinates into a layer's bounds.
    struct VertexTransform {
        std::array<float, 3> scale{};
        std::array<float, 3> translation{};
    };

    VertexTransform vertexTransform(const Rect &rect) const;

    /// Returns the mesh at the requested subdivision level.
    std::shared_ptr<const MeshTransform> subdividedMesh(int32_t level) const;

    /// Exchanges the source and destination coordinates in the mesh plane.
    std::shared_ptr<const MeshTransform> inverseMesh() const;

    double distanceTo(const MeshTransform &other) const;

    static std::shared_ptr<const MeshTransform> mix(
        const std::shared_ptr<const MeshTransform> &from,
        const std::shared_ptr<const MeshTransform> &to,
        double t,
        const Rect &rect
    );

    static std::shared_ptr<const MeshTransform> evaluateInterpolation(
        const std::shared_ptr<const MeshTransform> &from,
        const std::shared_ptr<const MeshTransform> &to,
        double t,
        const Rect &rect
    );

    private:
    void ensurePairedLocked() const;
    void ensureExtentsLocked() const;
    void ensureSmallestWeightLocked() const;
    bool computeValidityLocked() const;
    void extent(Rect &bounds, Volume &volume) const;

    mutable std::mutex mutex_;
    std::vector<MeshVertex> vertices_;
    std::vector<std::array<uint32_t, 4>> faces_;
    mutable std::vector<MeshEdge> edges_;
    MeshDepthNormalization depthNormalization_ = MeshDepthNormalization::Absolute;
    int32_t subdivisionSteps_ = 0;
    int32_t subdivisionLevel_ = 0;
    bool replicatesEdges_ = false;
    bool preallocatesBounds_ = false;
    mutable std::optional<bool> valid_;
    mutable bool paired_ = false;
    mutable std::optional<float> smallestWeight_;
    mutable bool extentsComputed_ = false;
    mutable uint32_t edgeCount_ = 0;
    mutable Rect bounds_;
    mutable Volume volume_;
    mutable std::shared_ptr<const MeshTransform> subdivided_;
};

} // namespace ipr
