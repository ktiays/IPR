//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/MeshTransform.h"

#include "Diagnostics/Diagnostics.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <utility>

namespace ipr {

namespace {

Rect infiniteRect() {
    return Rect(-DBL_MAX / 2, -DBL_MAX / 2, DBL_MAX, DBL_MAX);
}

Rect mapBounds(const Rect &stored, MeshDepthNormalization normalization, const Rect &rect) {
    if (normalization == MeshDepthNormalization::Absolute) {
        return stored;
    }
    return Rect(
        rect.origin.x + rect.size.width * stored.origin.x,
        rect.origin.y + rect.size.height * stored.origin.y,
        rect.size.width * stored.size.width,
        rect.size.height * stored.size.height
    );
}

double depthScale(MeshDepthNormalization normalization, const Rect &rect) {
    switch (normalization) {
        case MeshDepthNormalization::Width:
            return 0.5 * rect.size.width;
        case MeshDepthNormalization::Height:
            return 0.5 * rect.size.height;
        case MeshDepthNormalization::Min:
            return 0.5 * std::min(rect.size.width, rect.size.height);
        case MeshDepthNormalization::Max:
            return 0.5 * std::max(rect.size.width, rect.size.height);
        case MeshDepthNormalization::Average:
            return 0.25 * (rect.size.width + rect.size.height);
        case MeshDepthNormalization::None:
        case MeshDepthNormalization::Absolute:
            return 0.5;
    }
    return 0.5;
}

Volume mapFrame(const Volume &stored, MeshDepthNormalization normalization, const Rect &rect) {
    if (normalization == MeshDepthNormalization::Absolute) {
        return stored;
    }
    Volume volume = stored;
    volume.minimum[0] = rect.origin.x + volume.minimum[0] * rect.size.width;
    volume.minimum[1] = rect.origin.y + volume.minimum[1] * rect.size.height;
    volume.maximum[0] = rect.origin.x + volume.maximum[0] * rect.size.width;
    volume.maximum[1] = rect.origin.y + volume.maximum[1] * rect.size.height;
    const double scale = depthScale(normalization, rect);
    volume.minimum[2] *= scale;
    volume.maximum[2] *= scale;
    return volume;
}

Rect volumeToRect2D(const Volume &volume) {
    const double width = volume.maximum[0] - volume.minimum[0];
    const double height = volume.maximum[1] - volume.minimum[1];
    if (!(std::min(width, height) > 0.0)) {
        return Rect();
    }
    if (std::max(width, height) < DBL_MAX) {
        return Rect(volume.minimum[0], volume.minimum[1], width, height);
    }
    return infiniteRect();
}

bool overlaps(const Rect &clip, const Rect &mesh) {
    if (clip.size.width <= 0.0 || clip.size.height <= 0.0) {
        return false;
    }
    if (mesh.size.width <= 0.0 || mesh.size.height <= 0.0) {
        return false;
    }
    const double left = std::fmax(clip.origin.x, mesh.origin.x);
    const double bottom = std::fmax(clip.origin.y, mesh.origin.y);
    const double right = std::fmin(clip.origin.x + clip.size.width, mesh.origin.x + mesh.size.width);
    const double top = std::fmin(clip.origin.y + clip.size.height, mesh.origin.y + mesh.size.height);
    return right > left && top > bottom;
}

struct VertexAccumulator {
    std::array<float, 2> from{};
    std::array<float, 3> to{};
    int32_t valence = 0;
    int32_t sharpValence = 0;
    float neighborWeight = 0.0f;
};

void addScaled(VertexAccumulator &dst, const MeshVertex &src, float weight) {
    dst.from[0] += src.from[0] * weight;
    dst.from[1] += src.from[1] * weight;
    dst.to[0] += src.to[0] * weight;
    dst.to[1] += src.to[1] * weight;
    dst.to[2] += src.to[2] * weight;
}

/// Performs one Catmull-Clark subdivision step with semi-sharp crease weights (DeRose-Kass-Truong).
/// Each face splits into four child quads; outer child edges decrement their parent's crease weight
/// by 1 and interior child edges carry weight 0.
void subdivideOnce(
    std::vector<MeshVertex> &vertices,
    std::vector<std::array<uint32_t, 4>> &faces,
    std::vector<MeshEdge> &edges,
    uint32_t &distinctEdgeCount
) {
    const size_t oldVertexCount = vertices.size();
    const size_t oldFaceCount = faces.size();
    vertices.resize(oldVertexCount + oldFaceCount + distinctEdgeCount);
    size_t nextVertex = oldVertexCount;

    // 1. Face points: centroid of each quad's four vertices.
    for (size_t face = 0; face < oldFaceCount; ++face) {
        const auto &indices = faces[face];
        float from[2] = {0.0f, 0.0f};
        float to[3] = {0.0f, 0.0f, 0.0f};
        for (size_t corner = 0; corner < 4; ++corner) {
            IPR_ASSERT(indices[corner] < oldVertexCount, "face vertex index out of range");
            const MeshVertex &v = vertices[indices[corner]];
            from[0] += v.from[0];
            from[1] += v.from[1];
            to[0] += v.to[0];
            to[1] += v.to[1];
            to[2] += v.to[2];
        }
        MeshVertex &facePoint = vertices[nextVertex++];
        facePoint.from = {from[0] * 0.25f, from[1] * 0.25f};
        facePoint.to = {to[0] * 0.25f, to[1] * 0.25f, to[2] * 0.25f};
    }

    // 2. Edge points: midpoint for boundary or sharp creases (weight > 0.5),
    //    average of endpoints and adjacent face points for smooth interior edges.
    std::vector<VertexAccumulator> accum(oldVertexCount);
    for (size_t face = 0; face < oldFaceCount; ++face) {
        const auto &indices = faces[face];
        for (size_t corner = 0; corner < 4; ++corner) {
            const size_t edgeIndex = 4 * face + corner;
            MeshEdge &edge = edges[edgeIndex];
            const int32_t pair = edge.pair;
            if (pair >= 0 && static_cast<size_t>(pair) < edgeIndex) {
                continue;
            }
            const uint32_t v0 = indices[(corner + 3) % 4];
            const uint32_t v1 = indices[corner];
            const bool sharp = pair < 0 || edge.weight > 0.5f;

            accum[v0].valence++;
            accum[v1].valence++;
            const uint32_t edgePointIndex = static_cast<uint32_t>(nextVertex++);
            edge.vertex = edgePointIndex;
            if (pair >= 0) {
                edges[static_cast<size_t>(pair)].vertex = edgePointIndex;
            }

            MeshVertex &edgePoint = vertices[edgePointIndex];
            const MeshVertex &a = vertices[v0];
            const MeshVertex &b = vertices[v1];
            if (sharp) {
                accum[v0].sharpValence++;
                accum[v1].sharpValence++;
                edgePoint.from = {0.5f * (a.from[0] + b.from[0]), 0.5f * (a.from[1] + b.from[1])};
                edgePoint.to = {
                    0.5f * (a.to[0] + b.to[0]),
                    0.5f * (a.to[1] + b.to[1]),
                    0.5f * (a.to[2] + b.to[2]),
                };
            } else {
                const MeshVertex &fp0 = vertices[oldVertexCount + face];
                const MeshVertex &fp1 = vertices[oldVertexCount + static_cast<size_t>(pair / 4)];
                edgePoint.from = {
                    0.25f * (a.from[0] + b.from[0] + fp0.from[0] + fp1.from[0]),
                    0.25f * (a.from[1] + b.from[1] + fp0.from[1] + fp1.from[1]),
                };
                edgePoint.to = {
                    0.25f * (a.to[0] + b.to[0] + fp0.to[0] + fp1.to[0]),
                    0.25f * (a.to[1] + b.to[1] + fp0.to[1] + fp1.to[1]),
                    0.25f * (a.to[2] + b.to[2] + fp0.to[2] + fp1.to[2]),
                };
            }
        }
    }

    // 3. Control vertex weights: corners stay fixed, crease vertices blend 3/4 self + 1/8 each
    //    sharp neighbor, and smooth/dart vertices of valence n blend (n-2)/n self + 1/n^2 of each
    //    incident neighbor and adjacent face point.
    for (size_t index = 0; index < oldVertexCount; ++index) {
        VertexAccumulator &dst = accum[index];
        const MeshVertex &v = vertices[index];
        if (dst.valence <= 2) {
            dst.sharpValence = 3;
            dst.from = v.from;
            dst.to = v.to;
            dst.neighborWeight = 0.0f;
        } else if (dst.sharpValence < 2) {
            const float n = static_cast<float>(dst.valence);
            const float selfWeight = (n - 2.0f) / n;
            dst.from = {v.from[0] * selfWeight, v.from[1] * selfWeight};
            dst.to = {v.to[0] * selfWeight, v.to[1] * selfWeight, v.to[2] * selfWeight};
            dst.neighborWeight = 1.0f / (n * n);
        } else if (dst.sharpValence == 2) {
            dst.from = {v.from[0] * 0.75f, v.from[1] * 0.75f};
            dst.to = {v.to[0] * 0.75f, v.to[1] * 0.75f, v.to[2] * 0.75f};
            dst.neighborWeight = 0.125f;
        } else {
            dst.from = v.from;
            dst.to = v.to;
            dst.neighborWeight = 0.0f;
        }
    }

    // Accumulate face-point and edge-neighbor contributions.
    for (size_t face = 0; face < oldFaceCount; ++face) {
        const auto &indices = faces[face];
        const MeshVertex &facePoint = vertices[oldVertexCount + face];
        for (size_t corner = 0; corner < 4; ++corner) {
            VertexAccumulator &dst = accum[indices[corner]];
            if (dst.sharpValence <= 1) {
                addScaled(dst, facePoint, dst.neighborWeight);
            }
        }
    }
    for (size_t face = 0; face < oldFaceCount; ++face) {
        const auto &indices = faces[face];
        for (size_t corner = 0; corner < 4; ++corner) {
            const size_t edgeIndex = 4 * face + corner;
            const MeshEdge &edge = edges[edgeIndex];
            const int32_t pair = edge.pair;
            if (pair >= 0 && static_cast<size_t>(pair) < edgeIndex) {
                continue;
            }
            const bool sharp = pair < 0 || edge.weight > 0.5f;
            const uint32_t v0 = indices[(corner + 3) % 4];
            const uint32_t v1 = indices[corner];
            const uint32_t endpoints[2] = {v0, v1};
            for (size_t side = 0; side < 2; ++side) {
                VertexAccumulator &dst = accum[endpoints[side]];
                const uint32_t other = endpoints[1 - side];
                if (dst.sharpValence <= 1 || (dst.sharpValence == 2 && sharp)) {
                    addScaled(dst, vertices[other], dst.neighborWeight);
                }
                if (v0 == v1) {
                    break;
                }
            }
        }
    }

    for (size_t index = 0; index < oldVertexCount; ++index) {
        vertices[index].from = accum[index].from;
        vertices[index].to = accum[index].to;
    }

    // 4. Split each parent quad into four child quads and update half-edge pairing.
    std::vector<std::array<uint32_t, 4>> childFaces(4 * oldFaceCount);
    std::vector<MeshEdge> childEdges(16 * oldFaceCount);
    uint32_t childEdgeCount = static_cast<uint32_t>(oldFaceCount) * 12;

    for (size_t face = 0; face < oldFaceCount; ++face) {
        const uint32_t facePointIndex = static_cast<uint32_t>(oldVertexCount + face);
        const int32_t faceEdgeBase = static_cast<int32_t>(16 * face);
        const auto &parentFace = faces[face];

        for (size_t corner = 0; corner < 4; ++corner) {
            const size_t ownEdgeIndex = 4 * face + corner;
            const size_t nextCorner = (corner + 1) % 4;
            const MeshEdge &ownEdge = edges[ownEdgeIndex];
            const MeshEdge &nextEdge = edges[4 * face + nextCorner];

            childFaces[ownEdgeIndex] = {parentFace[corner], nextEdge.vertex, facePointIndex, ownEdge.vertex};

            const size_t childEdgeBase = 16 * face + 4 * corner;
            MeshEdge &e0 = childEdges[childEdgeBase + 0];
            MeshEdge &e1 = childEdges[childEdgeBase + 1];
            MeshEdge &e2 = childEdges[childEdgeBase + 2];
            MeshEdge &e3 = childEdges[childEdgeBase + 3];

            e0.weight = ownEdge.weight - 1.0f;
            e1.weight = nextEdge.weight - 1.0f;
            e2.weight = 0.0f;
            e3.weight = 0.0f;

            if (ownEdge.pair < 0) {
                e0.pair = -1;
            } else {
                const int32_t pairFace = ownEdge.pair / 4;
                const int32_t pairCorner = ownEdge.pair % 4;
                const int32_t mapped = 16 * pairFace + 4 * ((pairCorner + 3) % 4) + 1;
                e0.pair = mapped;
                if (childEdgeBase < static_cast<size_t>(mapped)) {
                    childEdgeCount--;
                }
            }

            if (nextEdge.pair < 0) {
                e1.pair = -1;
            } else {
                const int32_t pairFace = nextEdge.pair / 4;
                const int32_t pairCorner = nextEdge.pair % 4;
                const int32_t mapped = 16 * pairFace + 4 * pairCorner;
                e1.pair = mapped;
                if ((childEdgeBase + 1) < static_cast<size_t>(mapped)) {
                    childEdgeCount--;
                }
            }

            e2.pair = faceEdgeBase + static_cast<int32_t>(4 * ((corner + 1) % 4) + 3);
            e3.pair = faceEdgeBase + static_cast<int32_t>(4 * ((corner + 3) % 4) + 2);
        }
    }

    faces = std::move(childFaces);
    edges = std::move(childEdges);
    distinctEdgeCount = childEdgeCount;
}

} // namespace

std::shared_ptr<const MeshTransform> MeshTransform::create(
    std::vector<MeshVertex> vertices,
    const std::vector<MeshFace> &faces,
    MeshDepthNormalization depthNormalization,
    int32_t subdivisionSteps,
    bool replicatesEdges,
    bool preallocatesBounds
) {
    auto mesh = std::make_shared<MeshTransform>(Passkey{}, size_t{0}, faces.size(), subdivisionSteps);
    mesh->vertices_ = std::move(vertices);
    for (size_t index = 0; index < faces.size(); ++index) {
        mesh->faces_[index] = faces[index].indices;
        for (size_t corner = 0; corner < 4; ++corner) {
            mesh->edges_[4 * index + corner].weight = faces[index].weights[corner];
        }
    }
    mesh->depthNormalization_ = depthNormalization;
    mesh->replicatesEdges_ = replicatesEdges;
    mesh->preallocatesBounds_ = preallocatesBounds;
    return mesh;
}

MeshTransform::MeshTransform(Passkey, size_t vertexCount, size_t faceCount, int32_t subdivisionSteps)
    : vertices_(vertexCount), faces_(faceCount), edges_(4 * faceCount), subdivisionSteps_(subdivisionSteps) {}

MeshTransform::MeshTransform(Passkey, const MeshTransform &other) {
    std::lock_guard lock(other.mutex_);
    vertices_ = other.vertices_;
    faces_ = other.faces_;
    edges_ = other.edges_;
    depthNormalization_ = other.depthNormalization_;
    subdivisionSteps_ = other.subdivisionSteps_;
    subdivisionLevel_ = other.subdivisionLevel_;
    replicatesEdges_ = other.replicatesEdges_;
    preallocatesBounds_ = other.preallocatesBounds_;
    valid_ = other.valid_;
    paired_ = other.paired_;
    smallestWeight_ = other.smallestWeight_;
    extentsComputed_ = other.extentsComputed_;
    edgeCount_ = other.edgeCount_;
    bounds_ = other.bounds_;
    volume_ = other.volume_;
}

const std::vector<MeshEdge> &MeshTransform::edges() const {
    // Once paired the edges never change again, so the reference stays valid for readers on any thread.
    std::lock_guard lock(mutex_);
    ensurePairedLocked();
    return edges_;
}

bool MeshTransform::isValid() const {
    std::lock_guard lock(mutex_);
    return computeValidityLocked();
}

bool MeshTransform::computeValidityLocked() const {
    if (valid_.has_value()) {
        return *valid_;
    }
    valid_ = false;
    if (edges_.size() != 4 * faces_.size()) {
        IPR_REPORT_MISUSE(
            "MeshTransform",
            static_cast<const void *>(this),
            "mesh edge count does not match four edges per face"
        );
        return false;
    }
    for (const auto &face : faces_) {
        for (const uint32_t index : face) {
            if (index >= vertices_.size()) {
                IPR_REPORT_MISUSE(
                    "MeshTransform",
                    static_cast<const void *>(this),
                    "mesh face references an out-of-range vertex index"
                );
                return false;
            }
        }
    }
    ensurePairedLocked();
    const int32_t totalHalfEdges = static_cast<int32_t>(edges_.size());
    for (const MeshEdge &edge : edges_) {
        if (edge.pair >= totalHalfEdges) {
            IPR_REPORT_MISUSE(
                "MeshTransform",
                static_cast<const void *>(this),
                "mesh edge pairing produced an out-of-range neighbor index"
            );
            return false;
        }
    }
    valid_ = true;
    return true;
}

void MeshTransform::ensureExtentsLocked() const {
    if (extentsComputed_) {
        return;
    }
    if (vertices_.empty()) {
        bounds_ = Rect();
        volume_ = Volume::null();
    } else {
        float fromMin[2] = {INFINITY, INFINITY};
        float fromMax[2] = {-INFINITY, -INFINITY};
        float toMin[3] = {INFINITY, INFINITY, INFINITY};
        float toMax[3] = {-INFINITY, -INFINITY, -INFINITY};
        for (const MeshVertex &vertex : vertices_) {
            for (size_t axis = 0; axis < 2; ++axis) {
                fromMin[axis] = std::fmin(fromMin[axis], vertex.from[axis]);
                fromMax[axis] = std::fmax(fromMax[axis], vertex.from[axis]);
            }
            for (size_t axis = 0; axis < 3; ++axis) {
                toMin[axis] = std::fmin(toMin[axis], vertex.to[axis]);
                toMax[axis] = std::fmax(toMax[axis], vertex.to[axis]);
            }
        }
        for (size_t axis = 0; axis < 3; ++axis) {
            volume_.minimum[axis] = toMin[axis];
            volume_.maximum[axis] = toMax[axis];
        }
        bounds_.origin.x = fromMin[0];
        bounds_.origin.y = fromMin[1];
        bounds_.size.width = fromMax[0] - fromMin[0];
        bounds_.size.height = fromMax[1] - fromMin[1];
    }
    extentsComputed_ = true;
}

void MeshTransform::ensureSmallestWeightLocked() const {
    if (smallestWeight_.has_value()) {
        return;
    }
    float minimum = INFINITY;
    for (const MeshEdge &edge : edges_) {
        if (edge.weight < minimum) {
            minimum = edge.weight;
        }
    }
    smallestWeight_ = minimum;
}

void MeshTransform::ensurePairedLocked() const {
    if (paired_ || edges_.size() != 4 * faces_.size()) {
        return;
    }
    // Map each undirected vertex pair (smaller index first) to its first seen half-edge.
    std::map<std::pair<uint32_t, uint32_t>, int32_t> openEdges;
    edgeCount_ = 0;
    for (size_t face = 0; face < faces_.size(); ++face) {
        const auto &indices = faces_[face];
        for (size_t corner = 0; corner < 4; ++corner) {
            const uint32_t a = indices[(corner + 3) % 4];
            const uint32_t b = indices[corner];
            const std::pair<uint32_t, uint32_t> key =
                a < b ? std::pair<uint32_t, uint32_t>(a, b) : std::pair<uint32_t, uint32_t>(b, a);
            const int32_t halfEdge = static_cast<int32_t>(4 * face + corner);
            const auto found = openEdges.find(key);
            if (found == openEdges.end()) {
                openEdges.emplace(key, halfEdge);
                edges_[static_cast<size_t>(halfEdge)].pair = -1;
                edgeCount_++;
            } else {
                // Pair both half-edges and harmonize their crease weight to the sharper of the two.
                const int32_t twin = found->second;
                edges_[static_cast<size_t>(halfEdge)].pair = twin;
                edges_[static_cast<size_t>(twin)].pair = halfEdge;
                const float harmonized = std::max(
                    edges_[static_cast<size_t>(halfEdge)].weight,
                    edges_[static_cast<size_t>(twin)].weight
                );
                edges_[static_cast<size_t>(halfEdge)].weight = harmonized;
                edges_[static_cast<size_t>(twin)].weight = harmonized;
                openEdges.erase(found);
            }
        }
    }
    smallestWeight_.reset();
    paired_ = true;
}

uint32_t MeshTransform::distinctEdgeCount() const {
    std::lock_guard lock(mutex_);
    ensurePairedLocked();
    return edgeCount_;
}

float MeshTransform::smallestEdgeWeight() const {
    std::lock_guard lock(mutex_);
    ensureSmallestWeightLocked();
    return *smallestWeight_;
}

void MeshTransform::extent(Rect &bounds, Volume &volume) const {
    std::lock_guard lock(mutex_);
    ensureExtentsLocked();
    bounds = bounds_;
    volume = volume_;
}

Rect MeshTransform::fromBounds() const {
    Rect bounds;
    Volume volume;
    extent(bounds, volume);
    return bounds;
}

Volume MeshTransform::toVolume() const {
    Rect bounds;
    Volume volume;
    extent(bounds, volume);
    return volume;
}

Rect MeshTransform::bounds(const Rect &rect) const {
    Rect stored;
    Volume volume;
    extent(stored, volume);
    return mapBounds(stored, depthNormalization_, rect);
}

Volume MeshTransform::frame(const Rect &rect) const {
    Rect stored;
    Volume volume;
    extent(stored, volume);
    return mapFrame(volume, depthNormalization_, rect);
}

Rect MeshTransform::applyRect(const Rect &clip, const Rect &layerBounds) const {
    Rect stored;
    Volume storedVolume;
    extent(stored, storedVolume);
    const Rect mesh = mapBounds(stored, depthNormalization_, layerBounds);
    if (!overlaps(clip, mesh)) {
        return Rect();
    }
    return volumeToRect2D(mapFrame(storedVolume, depthNormalization_, layerBounds));
}

Volume MeshTransform::applyVolume(const Rect &clip, const Rect &layerBounds) const {
    Rect stored;
    Volume storedVolume;
    extent(stored, storedVolume);
    const Rect mesh = mapBounds(stored, depthNormalization_, layerBounds);
    if (!overlaps(clip, mesh)) {
        return Volume::null();
    }
    return mapFrame(storedVolume, depthNormalization_, layerBounds);
}

Rect MeshTransform::unapplyRect(const Rect &clip, const Rect &layerBounds) const {
    Rect stored;
    Volume storedVolume;
    extent(stored, storedVolume);
    const Rect mesh = volumeToRect2D(mapFrame(storedVolume, depthNormalization_, layerBounds));
    if (!overlaps(clip, mesh)) {
        return Rect();
    }
    return mapBounds(stored, depthNormalization_, layerBounds);
}

MeshTransform::VertexTransform MeshTransform::vertexTransform(const Rect &rect) const {
    VertexTransform result;
    if (depthNormalization_ == MeshDepthNormalization::Absolute) {
        result.scale = {1.0f, 1.0f, 1.0f};
        result.translation = {0.0f, 0.0f, 0.0f};
        return result;
    }
    result.scale[0] = static_cast<float>(rect.size.width);
    result.scale[1] = static_cast<float>(rect.size.height);
    result.scale[2] = static_cast<float>(depthScale(depthNormalization_, rect));
    result.translation[0] = static_cast<float>(rect.origin.x);
    result.translation[1] = static_cast<float>(rect.origin.y);
    result.translation[2] = 0.0f;
    return result;
}

std::shared_ptr<const MeshTransform> MeshTransform::inverseMesh() const {
    auto inverse = std::make_shared<MeshTransform>(Passkey{}, *this);
    for (MeshVertex &vertex : inverse->vertices_) {
        std::swap(vertex.from[0], vertex.to[0]);
        std::swap(vertex.from[1], vertex.to[1]);
    }
    inverse->extentsComputed_ = false;
    return inverse;
}

double MeshTransform::distanceTo(const MeshTransform &other) const {
    const size_t count = std::min(vertices_.size(), other.vertices_.size());
    double maxSquaredDistance = 0.0;
    for (size_t index = 0; index < count; ++index) {
        const MeshVertex &a = vertices_[index];
        const MeshVertex &b = other.vertices_[index];
        const float dx = b.to[0] - a.to[0];
        const float dy = b.to[1] - a.to[1];
        const float dz = b.to[2] - a.to[2];
        const double squared = static_cast<double>(dx * dx + dy * dy + dz * dz);
        if (squared > maxSquaredDistance) {
            maxSquaredDistance = squared;
        }
    }
    return std::sqrt(maxSquaredDistance);
}

std::shared_ptr<const MeshTransform> MeshTransform::mix(
    const std::shared_ptr<const MeshTransform> &from,
    const std::shared_ptr<const MeshTransform> &to,
    double t,
    const Rect &rect
) {
    if (!from || !to) {
        return nullptr;
    }
    if (std::fabs(t) < 0.00001) {
        return from;
    }
    if (std::fabs(t - 1.0) < 0.00001) {
        return to;
    }
    return evaluateInterpolation(from, to, t, rect);
}

std::shared_ptr<const MeshTransform> MeshTransform::evaluateInterpolation(
    const std::shared_ptr<const MeshTransform> &from,
    const std::shared_ptr<const MeshTransform> &to,
    double t,
    const Rect &rect
) {
    if (!from || !from->isValid() || !to || !to->isValid()) {
        return nullptr;
    }
    if (from->vertices_.size() != to->vertices_.size() || from->faces_.size() != to->faces_.size()) {
        return to;
    }
    auto result = std::make_shared<MeshTransform>(
        Passkey{}, to->vertices_.size(), to->faces_.size(), to->subdivisionSteps_
    );
    result->replicatesEdges_ = to->replicatesEdges_;
    result->preallocatesBounds_ = to->preallocatesBounds_;
    result->depthNormalization_ = MeshDepthNormalization::Absolute;
    result->faces_ = to->faces_;
    {
        std::lock_guard lock(to->mutex_);
        to->ensurePairedLocked();
        result->edges_ = to->edges_;
        result->edgeCount_ = to->edgeCount_;
        result->paired_ = to->paired_;
        result->smallestWeight_ = to->smallestWeight_;
        result->valid_ = to->valid_;
    }

    const VertexTransform fromTransform = from->vertexTransform(rect);
    const MeshDepthNormalization normalization = to->depthNormalization_;
    const VertexTransform toTransform = to->vertexTransform(rect);
    std::vector<MeshVertex> &vertices = result->vertices_;
    for (size_t index = 0; index < vertices.size(); ++index) {
        const MeshVertex &a = from->vertices_[index];
        const MeshVertex &b = to->vertices_[index];
        MeshVertex &out = vertices[index];
        for (size_t axis = 0; axis < 2; ++axis) {
            const float start = a.from[axis] * fromTransform.scale[axis] + fromTransform.translation[axis];
            const float end = b.from[axis] * toTransform.scale[axis] + toTransform.translation[axis];
            out.from[axis] = static_cast<float>(static_cast<double>(start) + static_cast<double>(end - start) * t);
        }
        for (size_t axis = 0; axis < 3; ++axis) {
            const float start = a.to[axis] * fromTransform.scale[axis] + fromTransform.translation[axis];
            const float end = b.to[axis] * toTransform.scale[axis] + toTransform.translation[axis];
            out.to[axis] = static_cast<float>(static_cast<double>(start) + static_cast<double>(end - start) * t);
        }
    }
    if (normalization != MeshDepthNormalization::Absolute) {
        if (!vertices.empty()) {
            const float inverseX = 1.0f / toTransform.scale[0];
            const float inverseY = 1.0f / toTransform.scale[1];
            const float inverseZ = 1.0f / toTransform.scale[2];
            for (MeshVertex &vertex : vertices) {
                vertex.from[0] = (vertex.from[0] - toTransform.translation[0]) * inverseX;
                vertex.from[1] = (vertex.from[1] - toTransform.translation[1]) * inverseY;
                vertex.to[0] = (vertex.to[0] - toTransform.translation[0]) * inverseX;
                vertex.to[1] = (vertex.to[1] - toTransform.translation[1]) * inverseY;
                vertex.to[2] = (vertex.to[2] - toTransform.translation[2]) * inverseZ;
            }
        }
        result->depthNormalization_ = normalization;
    }
    result->extentsComputed_ = false;
    return result;
}

std::shared_ptr<const MeshTransform> MeshTransform::subdividedMesh(int32_t level) const {
    {
        std::lock_guard lock(mutex_);
        if (!computeValidityLocked()) {
            return nullptr;
        }
        if (level <= subdivisionLevel_) {
            return shared_from_this();
        }
        if (subdivided_ && subdivided_->subdivisionLevel_ == level) {
            return subdivided_;
        }
        if (subdivisionLevel_ == 0) {
            ensureSmallestWeightLocked();
            if (*smallestWeight_ >= static_cast<float>(level)) {
                return shared_from_this();
            }
        }
        ensurePairedLocked();
    }

    auto mesh = std::make_shared<MeshTransform>(Passkey{}, *this);
    while (mesh->subdivisionLevel_ < level) {
        subdivideOnce(mesh->vertices_, mesh->faces_, mesh->edges_, mesh->edgeCount_);
        mesh->subdivisionLevel_++;
    }
    mesh->extentsComputed_ = false;
    mesh->smallestWeight_.reset();
    mesh->paired_ = true;
    mesh->valid_ = true;

    std::lock_guard lock(mutex_);
    subdivided_ = mesh;
    return mesh;
}

} // namespace ipr
