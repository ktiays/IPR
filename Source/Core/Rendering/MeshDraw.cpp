//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/MeshDraw.h"

#include "Rendering/RectGeometry.h"
#include "Scene/BackdropLayer.h"
#include "Scene/MeshTransform.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numeric>

namespace ipr::rendering {

namespace {

/// Threshold for parallelogram flatness tests.
constexpr double kMeshEpsilon = 1e-6;

/// The eye threshold of `visibleBounds`.
constexpr double kEyeThreshold = 1e-6;

} // namespace

MeshMatrix identityMeshMatrix() {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

MeshMatrix concatMeshMatrices(const MeshMatrix &a, const MeshMatrix &b) {
    MeshMatrix result{};
    for (size_t row = 0; row < 4; ++row) {
        for (size_t column = 0; column < 4; ++column) {
            double value = 0;
            for (size_t k = 0; k < 4; ++k) {
                value += a[4 * row + k] * b[4 * k + column];
            }
            result[4 * row + column] = value;
        }
    }
    return result;
}

MeshMatrix meshTranslation(double x, double y, double z) {
    MeshMatrix result = identityMeshMatrix();
    result[12] = x;
    result[13] = y;
    result[14] = z;
    return result;
}

MeshMatrix meshScale(double x, double y, double z) {
    MeshMatrix result = identityMeshMatrix();
    result[0] = x;
    result[5] = y;
    result[10] = z;
    return result;
}

MeshMatrix layerToSuperlayer(const Transform3D &transform, Point anchor, Point position) {
    const MeshMatrix geometry = transform.values();
    return concatMeshMatrices(
        concatMeshMatrices(meshTranslation(-anchor.x, -anchor.y, 0), geometry),
        meshTranslation(position.x, position.y, 0)
    );
}

ProjectionBounds meshVolumeBounds(const Volume &volume, const MeshMatrix &matrix) {
    for (size_t axis = 0; axis < 3; ++axis) {
        if (!(volume.minimum[axis] <= volume.maximum[axis])) {
            return {};
        }
        if (!std::isfinite(volume.minimum[axis]) || !std::isfinite(volume.maximum[axis]) ||
            volume.maximum[axis] - volume.minimum[axis] >= DBL_MAX) {
            return {ProjectionBoundsKind::Unbounded, {}};
        }
    }
    double x0 = INFINITY;
    double y0 = INFINITY;
    double x1 = -INFINITY;
    double y1 = -INFINITY;
    for (size_t corner = 0; corner < 8; ++corner) {
        const double point[4] = {
            (corner & 1) ? volume.maximum[0] : volume.minimum[0],
            (corner & 2) ? volume.maximum[1] : volume.minimum[1],
            (corner & 4) ? volume.maximum[2] : volume.minimum[2],
            1,
        };
        double mapped[4];
        for (size_t column = 0; column < 4; ++column) {
            mapped[column] = matrix[column] * point[0] + matrix[4 + column] * point[1] + matrix[8 + column] * point[2] +
                             matrix[12 + column] * point[3];
        }
        if (!(mapped[3] > kEyeThreshold)) {
            return {ProjectionBoundsKind::Unbounded, {}};
        }
        const double x = mapped[0] / mapped[3];
        const double y = mapped[1] / mapped[3];
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }
    if (!(x1 - x0 < DBL_MAX) || !(y1 - y0 < DBL_MAX)) {
        return {ProjectionBoundsKind::Unbounded, {}};
    }
    return {ProjectionBoundsKind::Finite, {x0, y0, x1 - x0, y1 - y0}};
}

ProjectionBounds meshedLayerFrame(
    const MeshTransform &mesh,
    const Rect &layerBounds,
    bool clipsToBounds,
    ProjectionBounds box,
    const MeshMatrix &toSuperlayer
) {
    if (box.kind == ProjectionBoundsKind::Empty) {
        return {};
    }
    const Rect clip = box.kind == ProjectionBoundsKind::Unbounded ? Rect(-DBL_MAX / 2, -DBL_MAX / 2, DBL_MAX, DBL_MAX)
                                                                   : box.rect;
    ProjectionBounds frame = meshVolumeBounds(mesh.applyVolume(clip, layerBounds), toSuperlayer);
    if (!clipsToBounds || frame.kind == ProjectionBoundsKind::Empty) {
        return frame;
    }
    const Volume bounds{
        {layerBounds.origin.x, layerBounds.origin.y, 0},
        {layerBounds.origin.x + layerBounds.size.width, layerBounds.origin.y + layerBounds.size.height, 0},
    };
    const ProjectionBounds clipped = meshVolumeBounds(bounds, toSuperlayer);
    if (clipped.kind == ProjectionBoundsKind::Empty) {
        return {};
    }
    if (clipped.kind == ProjectionBoundsKind::Unbounded) {
        return frame;
    }
    if (frame.kind == ProjectionBoundsKind::Unbounded) {
        return clipped;
    }
    const double x0 = std::max(frame.rect.origin.x, clipped.rect.origin.x);
    const double y0 = std::max(frame.rect.origin.y, clipped.rect.origin.y);
    const double x1 = std::min(frame.rect.origin.x + frame.rect.size.width, clipped.rect.origin.x + clipped.rect.size.width);
    const double y1 = std::min(frame.rect.origin.y + frame.rect.size.height, clipped.rect.origin.y + clipped.rect.size.height);
    if (!(x1 > x0) || !(y1 > y0)) {
        return {};
    }
    return {ProjectionBoundsKind::Finite, {x0, y0, x1 - x0, y1 - y0}};
}

std::shared_ptr<const MeshTransform> drawnMeshTransform(const Layer &layer) {
    const auto &mesh = layer.meshTransform();
    if (!mesh || !mesh->isValid()) {
        return nullptr;
    }
    return mesh;
}

bool clipsToBoundsInOwnSpace(const Layer &layer) {
    return layer.clipToBounds() && (layer.hasRoundedCorners() || !drawnMeshTransform(layer));
}

std::array<std::array<float, 4>, 4> flatMeshFaceQuad(const std::array<std::array<float, 3>, 4> &to) {
    // If the quad is an affine parallelogram, no projective weighting is required.
    const float dx = (to[0][0] + to[2][0]) - (to[1][0] + to[3][0]);
    const float dy = (to[0][1] + to[2][1]) - (to[1][1] + to[3][1]);
    if (static_cast<double>(std::fabs(dx)) < kMeshEpsilon && static_cast<double>(std::fabs(dy)) < kMeshEpsilon) {
        return {{
            {to[0][0], to[0][1], to[0][2], 1.0f},
            {to[1][0], to[1][1], to[1][2], 1.0f},
            {to[2][0], to[2][1], to[2][2], 1.0f},
            {to[3][0], to[3][1], to[3][2], 1.0f},
        }};
    }
    // Solve the unit-square-to-quad homography weights for corners 1, 2, and 3 relative to corner 0 (w = 1).
    const float v1x = to[1][0] - to[2][0];
    const float v1y = to[1][1] - to[2][1];
    const float v2x = to[3][0] - to[2][0];
    const float v2y = to[3][1] - to[2][1];
    const float reciprocal = 1.0f / (v1x * v2y - v1y * v2x);
    const float g = (dx * v2y - dy * v2x) * reciprocal;
    const float h = (v1x * dy - v1y * dx) * reciprocal;
    const float w1 = 1.0f + g;
    const float w3 = 1.0f + h;
    const float w2 = w1 + h;
    return {{
        {to[0][0], to[0][1], to[0][2], 1.0f},
        {to[1][0] * w1, to[1][1] * w1, to[1][2] * w1, w1},
        {to[2][0] * w2, to[2][1] * w2, to[2][2] * w2, w2},
        {to[3][0] * w3, to[3][1] * w3, to[3][2] * w3, w3},
    }};
}

std::array<float, 4> meshApplyToPoint4(const std::array<float, 16> &matrix, const std::array<float, 4> &point) {
    std::array<float, 4> result{};
    for (size_t column = 0; column < 4; ++column) {
        result[column] = matrix[column] * point[0] + matrix[4 + column] * point[1] +
            matrix[8 + column] * point[2] + matrix[12 + column] * point[3];
    }
    return result;
}

MeshTextureMapping meshTextureMappingFromRect(
    const Rect &rect,
    const MeshMatrix &layerToSource,
    float scale,
    Point surfaceOrigin,
    Size allocatedSize
) {
    const Rect standard = standardized(rect);
    const double corners[4][2] = {
        {standard.origin.x, standard.origin.y},
        {standard.origin.x + standard.size.width, standard.origin.y},
        {standard.origin.x + standard.size.width, standard.origin.y + standard.size.height},
        {standard.origin.x, standard.origin.y + standard.size.height},
    };
    double x0 = INFINITY;
    double y0 = INFINITY;
    double x1 = -INFINITY;
    double y1 = -INFINITY;
    const auto &m = layerToSource;
    for (const auto &corner : corners) {
        const double w = m[3] * corner[0] + m[7] * corner[1] + m[15];
        const double x = (m[0] * corner[0] + m[4] * corner[1] + m[12]) / w;
        const double y = (m[1] * corner[0] + m[5] * corner[1] + m[13]) / w;
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }
    double mappedX = x0;
    double mappedY = y0;
    double mappedWidth = x1 - x0;
    double mappedHeight = y1 - y0;
    if (scale != 1.0f) {
        const double factor = scale;
        if (mappedWidth < DBL_MAX) {
            mappedX = mappedX * factor;
            mappedWidth = mappedWidth * factor;
        }
        if (mappedHeight < DBL_MAX) {
            mappedY = mappedY * factor;
            mappedHeight = mappedHeight * factor;
        }
    }
    MeshTextureMapping mapping;
    mapping.scale = {(float)(mappedWidth / allocatedSize.width), (float)(mappedHeight / allocatedSize.height)};
    mapping.offset = {(float)((mappedX - surfaceOrigin.x) / allocatedSize.width),
        (float)((mappedY - surfaceOrigin.y) / allocatedSize.height)};
    // Determine axis swap and flips from the linear terms of `layerToSource`.
    if (!(std::fabs(m[1]) < kMeshEpsilon) || !(std::fabs(m[4]) < kMeshEpsilon)) {
        mapping.quarterTurn = true;
        mapping.flipsU = m[4] > 0.0;
        mapping.flipsV = m[1] < 0.0;
    } else {
        mapping.flipsU = m[0] < 0.0;
        mapping.flipsV = m[5] < 0.0;
    }
    return mapping;
}

bool meshMatrixIsRectilinear(const MeshMatrix &matrix) {
    const auto &m = matrix;
    if (!(std::fabs(m[3]) < kMeshEpsilon) || !(std::fabs(m[7]) < kMeshEpsilon) ||
        !(std::fabs(m[15] - 1.0) < kMeshEpsilon)) {
        return false;
    }
    if (std::fabs(m[1]) < kMeshEpsilon && std::fabs(m[4]) < kMeshEpsilon) {
        return true;
    }
    return std::fabs(m[0]) < kMeshEpsilon && std::fabs(m[5]) < kMeshEpsilon;
}

bool drawsMeshThroughBackdrop(const Layer &layer, const MeshMatrix &layerToTarget, size_t groupMembers) {
    if (!dynamic_cast<const BackdropLayer *>(&layer) || !meshMatrixIsRectilinear(layerToTarget)) {
        return false;
    }
    const auto mesh = drawnMeshTransform(layer);
    if (!mesh || !mesh->replicatesEdges()) {
        return false;
    }
    if (layer.hasRoundedCorners()) {
        return false;
    }
    return groupMembers == 1;
}

MeshMatrix meshClipSpace(double width, double height) {
    MeshMatrix result{};
    result[0] = 2 / width;
    result[5] = -2 / height;
    result[12] = -1;
    result[13] = 1;
    result[15] = 1;
    return result;
}

namespace {

std::array<float, 16> narrowed(const MeshMatrix &matrix) {
    std::array<float, 16> result{};
    for (size_t index = 0; index < 16; ++index) {
        result[index] = static_cast<float>(matrix[index]);
    }
    return result;
}

/// Maps a vertex's normalized source coordinates into texture coordinates.
std::array<float, 2> meshTexcoord(const MeshVertex &vertex, const MeshTextureMapping &texture) {
    float u = vertex.from[0];
    float v = vertex.from[1];
    if (texture.quarterTurn) {
        const float rotated = 1.0f - v;
        v = u;
        u = rotated;
    }
    if (texture.flipsU) {
        u = 1.0f - u;
    }
    if (texture.flipsV) {
        v = 1.0f - v;
    }
    return {
        u * texture.scale[0] + texture.offset[0],
        v * texture.scale[1] + texture.offset[1],
    };
}

void appendQuad(
    std::vector<MeshDrawVertex> &vertices,
    const std::array<std::array<float, 4>, 4> &positions,
    const std::array<std::array<float, 2>, 4> &texcoords
) {
    for (const size_t corner : {0, 1, 2, 2, 3, 0}) {
        vertices.push_back({positions[corner], texcoords[corner]});
    }
}

} // namespace

std::optional<MeshDrawGeometry> meshDrawGeometry(
    const MeshTransform &mesh,
    const Rect &layerBounds,
    const MeshMatrix &layerToTarget,
    const MeshMatrix &targetToClip,
    const MeshTextureMapping &texture
) {
    const auto subdivided = mesh.subdividedMesh(mesh.renderedSubdivisionSteps());
    if (!subdivided) {
        return std::nullopt;
    }
    const auto &vertices = subdivided->vertices();
    const auto &faces = subdivided->faces();
    for (const auto &face : faces) {
        for (const uint32_t index : face) {
            // Guard against out-of-range face vertex indices.
            if (index >= vertices.size()) {
                return std::nullopt;
            }
        }
    }
    const MeshTransform::VertexTransform vertexTransform = subdivided->vertexTransform(layerBounds);
    const MeshMatrix meshToLayer = concatMeshMatrices(
        meshScale(vertexTransform.scale[0], vertexTransform.scale[1], vertexTransform.scale[2]),
        meshTranslation(vertexTransform.translation[0], vertexTransform.translation[1], vertexTransform.translation[2])
    );
    MeshDrawGeometry geometry;
    const Volume volume = subdivided->toVolume();
    geometry.vertices.reserve(faces.size() * 6);
    if (volume.minimum[2] == volume.maximum[2]) {
        // Flat 2D mesh path: concatenate mesh-to-layer, layer-to-target, and clip projection; emit one quad per face.
        geometry.flat = true;
        geometry.matrix = narrowed(concatMeshMatrices(concatMeshMatrices(meshToLayer, layerToTarget), targetToClip));
        for (const auto &face : faces) {
            std::array<std::array<float, 3>, 4> to;
            std::array<std::array<float, 2>, 4> texcoords;
            for (size_t corner = 0; corner < 4; ++corner) {
                const MeshVertex &vertex = vertices[face[corner]];
                to[corner] = vertex.to;
                texcoords[corner] = meshTexcoord(vertex, texture);
            }
            appendQuad(geometry.vertices, flatMeshFaceQuad(to), texcoords);
        }
        return geometry;
    }
    geometry.flat = false;
    geometry.matrix = narrowed(targetToClip);
    const std::array<float, 16> toTarget = narrowed(concatMeshMatrices(meshToLayer, layerToTarget));
    std::vector<std::array<float, 4>> positions(vertices.size());
    for (size_t index = 0; index < vertices.size(); ++index) {
        const auto &to = vertices[index].to;
        positions[index] = meshApplyToPoint4(toTarget, {to[0], to[1], to[2], 1.0f});
    }
    std::vector<std::pair<float, size_t>> order(faces.size());
    for (size_t index = 0; index < faces.size(); ++index) {
        const auto &face = faces[index];
        const float depth = 0.25f * (
            positions[face[0]][2] + positions[face[1]][2] +
            positions[face[2]][2] + positions[face[3]][2]
        );
        order[index] = {depth, index};
    }
    std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
        return a.first < b.first;
    });
    for (const auto &[depth, index] : order) {
        (void)depth;
        const auto &face = faces[index];
        std::array<std::array<float, 4>, 4> quad;
        std::array<std::array<float, 2>, 4> texcoords;
        for (size_t corner = 0; corner < 4; ++corner) {
            quad[corner] = positions[face[corner]];
            texcoords[corner] = meshTexcoord(vertices[face[corner]], texture);
        }
        appendQuad(geometry.vertices, quad, texcoords);
    }
    return geometry;
}

} // namespace ipr::rendering
