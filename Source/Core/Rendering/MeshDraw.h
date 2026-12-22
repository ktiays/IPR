//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/Projection.h"
#include "Scene/Layer.h"
#include "Scene/Volume.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr {
class MeshTransform;
}

namespace ipr::rendering {

/// A 4 x 4 row-major transform applied to row vectors (point (x, y, z, w) maps to component
/// c = sum_r m[4r + c] * p[r]), equivalently column-major storage for column vectors.
using MeshMatrix = std::array<double, 16>;

MeshMatrix identityMeshMatrix();

/// `a` then `b`: the point is mapped by `a` first.
MeshMatrix concatMeshMatrices(const MeshMatrix &a, const MeshMatrix &b);

/// A translation and a scale on the three axes.
MeshMatrix meshTranslation(double x, double y, double z);

MeshMatrix meshScale(double x, double y, double z);

/// The mapping of a layer's space into its superlayer's, in three dimensions: the anchor to the origin,
/// the geometry transform, then the position (`projection` keeps the same order in two dimensions).
MeshMatrix layerToSuperlayer(const Transform3D &transform, Point anchor, Point position);

/// The rect a volume covers through `matrix`: its eight corners mapped and divided by w. Empty for the null
/// volume, unbounded when a corner is at or behind the eye (w ≤ 1e-6, the threshold `visibleBounds` uses)
/// or the volume is not finite.
ProjectionBounds meshVolumeBounds(const Volume &volume, const MeshMatrix &matrix);

ProjectionBounds meshedLayerFrame(
    const MeshTransform &mesh,
    const Rect &layerBounds,
    bool clipsToBounds,
    ProjectionBounds box,
    const MeshMatrix &toSuperlayer
);

/// The layer's valid mesh, null when it has none or it is invalid.
std::shared_ptr<const MeshTransform> drawnMeshTransform(const Layer &layer);

bool clipsToBoundsInOwnSpace(const Layer &layer);

/// One vertex of a mesh draw: a homogeneous position the draw's matrix maps to clip space, and a texture
/// coordinate in the source's normalized space.
struct MeshDrawVertex {
    std::array<float, 4> position{};
    std::array<float, 2> texcoord{};

    bool operator==(const MeshDrawVertex &) const = default;
};

/// The map from a mesh's `from` points to the source's texture coordinates: per axis
/// `from × scale + offset`, in single precision.
struct MeshTextureMapping {
    std::array<float, 2> scale{1, 1};
    std::array<float, 2> offset{0, 0};
    /// The orientation of the `from` points before the scale and offset, for a draw whose texture
    /// transform is the layer's rect mapped into the source: a quarter turn (u, v) → (1 − v, u), then u flipped (1 − u), then v.
    bool quarterTurn = false;
    bool flipsU = false;
    bool flipsV = false;
};

MeshTextureMapping meshTextureMappingFromRect(
    const Rect &rect,
    const MeshMatrix &layerToSource,
    float scale,
    Point surfaceOrigin,
    Size allocatedSize
);

bool meshMatrixIsRectilinear(const MeshMatrix &matrix);

/// Whether a backdrop layer draws its mesh directly from its backdrop capture instead of through an
/// offscreen group: requires a backdrop layer with a rectilinear transform into its target, an
/// edge-replicating mesh, zero corner radii, and sole membership in its backdrop group.
bool drawsMeshThroughBackdrop(const Layer &layer, const MeshMatrix &layerToTarget, size_t groupMembers);

/// The triangles of a mesh draw and the matrix that maps their positions into clip space.
struct MeshDrawGeometry {
    /// Six vertices per face, the quad's triangles (0, 1, 2) and (2, 3, 0), in draw order.
    std::vector<MeshDrawVertex> vertices;
    /// Column-major, applied to column vectors: clip = matrix · position.
    std::array<float, 16> matrix{};
    /// Whether the faces were drawn as a flat mesh or sorted by depth.
    bool flat = true;
};

/// The quad of one face of a flat subdivided mesh: the `to` points with w = 1 when the face is a parallelogram
/// within 1e-6, otherwise each corner scaled by its projective weight so that the texture coordinates
/// interpolate as the homography of the face.
std::array<std::array<float, 4>, 4> flatMeshFaceQuad(const std::array<std::array<float, 3>, 4> &to);

std::array<float, 4> meshApplyToPoint4(const std::array<float, 16> &matrix, const std::array<float, 4> &point);

std::optional<MeshDrawGeometry> meshDrawGeometry(
    const MeshTransform &mesh,
    const Rect &layerBounds,
    const MeshMatrix &layerToTarget,
    const MeshMatrix &targetToClip,
    const MeshTextureMapping &texture
);

/// Clip-space projection for a `width` x `height` pixel target: maps x and y to [-1, 1] with y up,
/// zeroes z, and keeps w so mesh depth never triggers depth clipping.
MeshMatrix meshClipSpace(double width, double height);

} // namespace ipr::rendering
