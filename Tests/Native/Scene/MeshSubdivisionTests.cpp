//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/MeshTransform.h"
#include "Support/MeshTransformSamples.h"
#include "Support/TestSupport.h"

#include <cmath>
#include <memory>

using ipr::MeshDepthNormalization;
using ipr::MeshTransform;
using iprtest::mesh::Sample;
using iprtest::mesh::subdivisionSample;

namespace {

std::shared_ptr<const MeshTransform> makeMesh(const Sample &sample, MeshDepthNormalization normalization) {
    std::vector<ipr::MeshVertex> vertices;
    for (const auto &values : sample.vertices) {
        vertices.push_back({{values[0], values[1]}, {values[2], values[3], values[4]}});
    }
    std::vector<ipr::MeshFace> faces;
    for (size_t index = 0; index < sample.faces.size(); index++) {
        ipr::MeshFace face;
        face.indices = sample.faces[index];
        for (size_t corner = 0; corner < 4; corner++) {
            face.weights[corner] = sample.weights[4 * index + corner];
        }
        faces.push_back(face);
    }
    return MeshTransform::create(std::move(vertices), faces, normalization);
}

// Grids with and without a face that shares one vertex, levels 1-3, depth normalization `Width`;
// verifies Catmull-Clark topology counts, convex-hull containment, validity, and caching.
void subdivision() {
    struct Expected {
        uint32_t columns;
        uint32_t rows;
        bool cornerFace;
        int32_t level;
        uint32_t edgeCount;
        size_t vertexCount;
    };
    const Expected expected[] = {
        {1, 1, false, 1, 12, 9},
        {1, 1, false, 2, 40, 25},
        {1, 1, false, 3, 144, 81},
        {2, 1, false, 1, 22, 15},
        {2, 1, false, 2, 76, 45},
        {2, 1, false, 3, 280, 153},
        {3, 2, false, 1, 58, 35},
        {3, 2, false, 2, 212, 117},
        {3, 2, false, 3, 808, 425},
        {4, 3, true, 1, 122, 71},
        {4, 3, true, 2, 452, 245},
        {4, 3, true, 3, 1736, 905},
        {2, 2, true, 1, 52, 33},
        {2, 2, true, 2, 184, 105},
        {2, 2, true, 3, 688, 369},
    };
    for (const Expected &grid : expected) {
        const auto mesh = makeMesh(
            subdivisionSample(grid.columns, grid.rows, grid.columns * 31 + grid.rows + grid.level, grid.cornerFace),
            MeshDepthNormalization::Width
        );
        const auto result = mesh->subdividedMesh(grid.level);
        CHECK(result != nullptr && result != mesh);
        CHECK_EQUAL(result->subdivisionLevel(), grid.level);
        CHECK_EQUAL(result->distinctEdgeCount(), grid.edgeCount);
        CHECK_EQUAL(result->vertices().size(), grid.vertexCount);
        const size_t expectedFaces = mesh->faces().size() * (size_t(1) << (2 * grid.level));
        CHECK_EQUAL(result->faces().size(), expectedFaces);
        CHECK(result->isValid());
        // Subdivided vertices lie within the source mesh's convex hull bounds.
        const ipr::Volume sourceVol = mesh->toVolume();
        const ipr::Volume subVol = result->toVolume();
        for (int axis = 0; axis < 3; ++axis) {
            CHECK(subVol.minimum[axis] >= sourceVol.minimum[axis] - 1e-4);
            CHECK(subVol.maximum[axis] <= sourceVol.maximum[axis] + 1e-4);
        }
        for (const auto &vertex : result->vertices()) {
            CHECK(std::isfinite(vertex.from[0]) && std::isfinite(vertex.from[1]));
            CHECK(std::isfinite(vertex.to[0]) && std::isfinite(vertex.to[1]) && std::isfinite(vertex.to[2]));
        }
        // The source caches the result.
        CHECK(mesh->subdividedMesh(grid.level) == result);
    }
}

// Subdividing an already-subdivided mesh advances it to the requested target level and matches
// subdividing directly from the base mesh to that level.
void subdivisionOfSubdivided() {
    const auto mesh = makeMesh(subdivisionSample(2, 2, 5, false), MeshDepthNormalization::Width);
    const auto once = mesh->subdividedMesh(1);
    const auto result = once->subdividedMesh(3);
    const auto direct = mesh->subdividedMesh(3);
    CHECK(result != nullptr && direct != nullptr);
    CHECK_EQUAL(result->subdivisionLevel(), 3);
    CHECK_EQUAL(result->vertices().size(), direct->vertices().size());
    CHECK_EQUAL(result->faces().size(), direct->faces().size());
    CHECK_EQUAL(result->distinctEdgeCount(), direct->distinctEdgeCount());
    for (size_t index = 0; index < result->vertices().size(); ++index) {
        const auto &a = result->vertices()[index];
        const auto &b = direct->vertices()[index];
        CHECK_NEAR(a.to[0], b.to[0], 1e-5f);
        CHECK_NEAR(a.to[1], b.to[1], 1e-5f);
        CHECK_NEAR(a.to[2], b.to[2], 1e-5f);
    }
}

void shortcuts() {
    const auto mesh = makeMesh(subdivisionSample(2, 2, 7, false), MeshDepthNormalization::Absolute);
    CHECK(mesh->subdividedMesh(0) == mesh);
    Sample bad = subdivisionSample(2, 2, 7, false);
    bad.faces[0][2] = 1000;
    CHECK(makeMesh(bad, MeshDepthNormalization::Absolute)->subdividedMesh(2) == nullptr);
    Sample sharp = subdivisionSample(2, 2, 7, false);
    for (float &weight : sharp.weights) {
        weight = 2.0f;
    }
    const auto creased = makeMesh(sharp, MeshDepthNormalization::Absolute);
    CHECK(creased->subdividedMesh(2) == creased);
    CHECK(creased->smallestEdgeWeight() == 2.0f);
    CHECK(MeshTransform::create({}, {})->smallestEdgeWeight() == INFINITY);
}

void degenerateEdge() {
    Sample sample = subdivisionSample(1, 1, 3, false);
    sample.faces[0] = {0, 1, 1, 3};
    const auto result = makeMesh(sample, MeshDepthNormalization::Width)->subdividedMesh(1);
    CHECK(result != nullptr);
    CHECK(result->subdivisionLevel() == 1);
}

// Verifies scale and translation across all seven depth normalization modes.
void vertexTransform() {
    const ipr::Rect rect(10, -20, 100, 50);
    struct ExpectedTransform {
        MeshDepthNormalization mode;
        std::array<float, 3> scale;
        std::array<float, 3> translation;
    };
    const ExpectedTransform cases[] = {
        {MeshDepthNormalization::None, {100.0f, 50.0f, 0.5f}, {10.0f, -20.0f, 0.0f}},
        {MeshDepthNormalization::Width, {100.0f, 50.0f, 50.0f}, {10.0f, -20.0f, 0.0f}},
        {MeshDepthNormalization::Height, {100.0f, 50.0f, 25.0f}, {10.0f, -20.0f, 0.0f}},
        {MeshDepthNormalization::Min, {100.0f, 50.0f, 25.0f}, {10.0f, -20.0f, 0.0f}},
        {MeshDepthNormalization::Max, {100.0f, 50.0f, 50.0f}, {10.0f, -20.0f, 0.0f}},
        {MeshDepthNormalization::Average, {100.0f, 50.0f, 37.5f}, {10.0f, -20.0f, 0.0f}},
        {MeshDepthNormalization::Absolute, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f}},
    };
    for (const auto &expected : cases) {
        const auto mesh = MeshTransform::create({}, {}, expected.mode);
        const auto transform = mesh->vertexTransform(rect);
        for (size_t axis = 0; axis < 3; ++axis) {
            CHECK_NEAR(transform.scale[axis], expected.scale[axis], 1e-5f);
            CHECK_NEAR(transform.translation[axis], expected.translation[axis], 1e-5f);
        }
    }
    // Degenerate, negative, and NaN bounds must execute without crashing.
    const double edgeRects[][4] = {
        {0, 0, 0, 10},
        {5, 5, -10, 10},
        {0, 0, __builtin_nan(""), 1},
        {1, 2, 3, __builtin_nan("")},
        {0.1, 0.2, 1e40, 3e-41},
    };
    for (uint32_t mode = 0; mode < 7; mode++) {
        const auto mesh = MeshTransform::create({}, {}, static_cast<MeshDepthNormalization>(mode));
        for (const auto &values : edgeRects) {
            (void)mesh->vertexTransform(ipr::Rect(values[0], values[1], values[2], values[3]));
        }
    }
}

} // namespace

int main() {
    return iprtest::runTests({
        {"subdivision", subdivision},
        {"subdivisionOfSubdivided", subdivisionOfSubdivided},
        {"shortcuts", shortcuts},
        {"degenerateEdge", degenerateEdge},
        {"vertexTransform", vertexTransform},
    });
}
