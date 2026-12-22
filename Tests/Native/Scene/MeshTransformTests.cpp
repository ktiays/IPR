//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/Layer.h"
#include "Scene/MeshTransform.h"
#include "Support/MeshTransformSamples.h"
#include "Support/TestSupport.h"

#include <cmath>
#include <memory>

using ipr::MeshDepthNormalization;
using ipr::MeshTransform;
using iprtest::mesh::Sample;
using iprtest::mesh::transformSample;

namespace {

std::shared_ptr<const MeshTransform> makeMesh(
    const Sample &sample,
    MeshDepthNormalization normalization,
    int32_t steps = -1,
    bool replicatesEdges = true,
    bool preallocatesBounds = false
) {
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
    return MeshTransform::create(std::move(vertices), faces, normalization, steps, replicatesEdges, preallocatesBounds);
}

MeshDepthNormalization normalizationOf(uint32_t value) {
    return static_cast<MeshDepthNormalization>(value);
}

ipr::Rect rectOf(const std::array<double, 4> &values) {
    return ipr::Rect(values[0], values[1], values[2], values[3]);
}

bool meshVerticesMatch(const MeshTransform &a, const MeshTransform &b, float tolerance = 1e-6f) {
    if (a.vertices().size() != b.vertices().size() || a.faces().size() != b.faces().size() ||
        a.edges().size() != b.edges().size()) {
        return false;
    }
    for (size_t index = 0; index < a.vertices().size(); ++index) {
        const auto &va = a.vertices()[index];
        const auto &vb = b.vertices()[index];
        if (std::fabs(va.from[0] - vb.from[0]) > tolerance || std::fabs(va.from[1] - vb.from[1]) > tolerance ||
            std::fabs(va.to[0] - vb.to[0]) > tolerance || std::fabs(va.to[1] - vb.to[1]) > tolerance ||
            std::fabs(va.to[2] - vb.to[2]) > tolerance) {
            return false;
        }
    }
    return true;
}

void recomputation() {
    struct Grid {
        uint32_t columns;
        uint32_t rows;
    };
    const Grid grids[] = {
        {1, 1},
        {1, 3},
        {2, 1},
        {2, 3},
        {4, 1},
        {4, 3},
    };
    for (const Grid &grid : grids) {
        const auto mesh = makeMesh(
            transformSample(grid.columns, grid.rows, grid.columns * 10 + grid.rows), MeshDepthNormalization::Absolute
        );
        CHECK(mesh->isValid());
        const size_t expectedVertices = static_cast<size_t>(grid.columns + 1) * (grid.rows + 1);
        const size_t expectedFaces = static_cast<size_t>(grid.columns) * grid.rows;
        CHECK_EQUAL(mesh->vertices().size(), expectedVertices);
        CHECK_EQUAL(mesh->faces().size(), expectedFaces);
        CHECK_EQUAL(mesh->edges().size(), expectedFaces * 4);
        CHECK(mesh->smallestEdgeWeight() >= 0.0f && mesh->smallestEdgeWeight() <= 0.75f);
        CHECK(mesh->fromBounds().size.width > 0.0 && mesh->fromBounds().size.height > 0.0);
        const auto inverse = mesh->inverseMesh();
        CHECK(inverse != nullptr && inverse->isValid());
        CHECK_EQUAL(inverse->vertices().size(), expectedVertices);
        CHECK_EQUAL(inverse->faces().size(), expectedFaces);
        for (size_t index = 0; index < expectedVertices; ++index) {
            const auto &forward = mesh->vertices()[index];
            const auto &backward = inverse->vertices()[index];
            CHECK_NEAR(backward.from[0], forward.to[0], 1e-6f);
            CHECK_NEAR(backward.from[1], forward.to[1], 1e-6f);
            CHECK_NEAR(backward.to[0], forward.from[0], 1e-6f);
            CHECK_NEAR(backward.to[1], forward.from[1], 1e-6f);
            CHECK_NEAR(backward.to[2], forward.to[2], 1e-6f);
        }
    }
}

void validation() {
    const auto invalid = makeMesh(transformSample(3, 2, 1, true), MeshDepthNormalization::Absolute);
    CHECK_FALSE(invalid->isValid());
    CHECK_FALSE(invalid->isValid());
    const auto valid = makeMesh(transformSample(3, 2, 1), MeshDepthNormalization::Absolute);
    CHECK(valid->isValid());
    CHECK(valid->isValid());
}

void geometry() {
    const ipr::Rect standard(10, -20, 100, 50);
    for (uint32_t normalization = 0; normalization < 7; normalization++) {
        const auto mode = normalizationOf(normalization);
        const auto mesh = makeMesh(transformSample(3, 2, 100 + normalization), mode);
        const ipr::Rect outBounds = mesh->bounds(standard);
        const ipr::Volume outFrame = mesh->frame(standard);
        CHECK(outBounds.size.width > 0.0 && outBounds.size.height > 0.0);
        CHECK(outFrame.minimum[0] < outFrame.maximum[0]);
        CHECK(outFrame.minimum[1] < outFrame.maximum[1]);
        CHECK(outFrame.minimum[2] <= outFrame.maximum[2]);
        // A clip overlapping the mapped source bounds maps to the mesh's transformed 2D frame.
        const ipr::Rect overlappingClip(
            outBounds.origin.x + outBounds.size.width * 0.25,
            outBounds.origin.y + outBounds.size.height * 0.25,
            outBounds.size.width * 0.5,
            outBounds.size.height * 0.5
        );
        const ipr::Rect applied = mesh->applyRect(overlappingClip, standard);
        CHECK_NEAR(applied.origin.x, outFrame.minimum[0], 1e-4);
        CHECK_NEAR(applied.origin.y, outFrame.minimum[1], 1e-4);
        CHECK_NEAR(applied.size.width, outFrame.maximum[0] - outFrame.minimum[0], 1e-4);
        CHECK_NEAR(applied.size.height, outFrame.maximum[1] - outFrame.minimum[1], 1e-4);
        // A disjoint clip yields an empty rect and null volume.
        const ipr::Rect disjoint(outBounds.origin.x + outBounds.size.width + 100.0, outBounds.origin.y, 10.0, 10.0);
        CHECK(mesh->applyRect(disjoint, standard) == ipr::Rect());
        CHECK(mesh->applyVolume(disjoint, standard) == ipr::Volume::null());
        // Every standard or degenerate rect executes without crashing.
        for (const auto &layerValues : iprtest::mesh::geometryRects()) {
            const ipr::Rect layerBounds = rectOf(layerValues);
            (void)mesh->bounds(layerBounds);
            (void)mesh->frame(layerBounds);
            for (const auto &clipValues : iprtest::mesh::geometryRects()) {
                const ipr::Rect clip = rectOf(clipValues);
                (void)mesh->applyRect(clip, layerBounds);
                (void)mesh->applyVolume(clip, layerBounds);
            }
        }
    }
    const auto empty = MeshTransform::create({}, {});
    CHECK(empty->fromBounds() == ipr::Rect());
    CHECK(empty->toVolume() == ipr::Volume::null());
}

void unapply() {
    const ipr::Rect standard(10, -20, 100, 50);
    for (uint32_t normalization = 0; normalization < 7; normalization++) {
        const auto mesh = makeMesh(transformSample(3, 2, 300 + normalization), normalizationOf(normalization));
        const ipr::Rect outBounds = mesh->bounds(standard);
        const ipr::Rect clip(
            outBounds.origin.x + outBounds.size.width * 0.25,
            outBounds.origin.y + outBounds.size.height * 0.25,
            outBounds.size.width * 0.5,
            outBounds.size.height * 0.5
        );
        const ipr::Rect forward = mesh->applyRect(clip, standard);
        const ipr::Rect back = mesh->unapplyRect(forward, standard);
        CHECK_NEAR(back.origin.x, outBounds.origin.x, 1e-4);
        CHECK_NEAR(back.origin.y, outBounds.origin.y, 1e-4);
        CHECK_NEAR(back.size.width, outBounds.size.width, 1e-4);
        CHECK_NEAR(back.size.height, outBounds.size.height, 1e-4);
        const ipr::Rect disjoint(forward.origin.x + forward.size.width + 100.0, forward.origin.y, 10.0, 10.0);
        CHECK(mesh->unapplyRect(disjoint, standard) == ipr::Rect());
        for (const auto &layerValues : iprtest::mesh::geometryRects()) {
            for (const auto &clipValues : iprtest::mesh::geometryRects()) {
                (void)mesh->unapplyRect(rectOf(clipValues), rectOf(layerValues));
            }
        }
    }
}

void distance() {
    for (uint64_t seed = 1; seed < 6; seed++) {
        const auto first = makeMesh(transformSample(3, 2, seed), MeshDepthNormalization::Absolute);
        const auto second =
            makeMesh(transformSample(seed == 3 ? 4 : 3, 2, seed + 40), MeshDepthNormalization::Absolute);
        const double d12 = first->distanceTo(*second);
        const double d21 = second->distanceTo(*first);
        CHECK(std::isfinite(d12) && d12 > 0.0);
        CHECK_NEAR(d12, d21, 1e-12);
        CHECK_NEAR(first->distanceTo(*first), 0.0, 1e-12);
    }
    CHECK(MeshTransform::create({}, {})->distanceTo(*MeshTransform::create({}, {})) == 0.0);
}

void evaluation() {
    const ipr::Rect rects[] = {ipr::Rect(0, 0, 100, 50), ipr::Rect(-20, 30, 64, 200)};
    for (uint32_t normalization = 0; normalization < 7; normalization++) {
        const auto from = makeMesh(transformSample(3, 2, 10 * normalization + 2), normalizationOf(normalization));
        const auto to = makeMesh(transformSample(3, 2, 10 * normalization + 3), normalizationOf((normalization + 1) % 7));
        for (const ipr::Rect &rect : rects) {
            const auto at0 = MeshTransform::evaluateInterpolation(from, to, 0.0, rect);
            const auto atHalf = MeshTransform::evaluateInterpolation(from, to, 0.5, rect);
            const auto at1 = MeshTransform::evaluateInterpolation(from, to, 1.0, rect);
            const auto atExtra = MeshTransform::evaluateInterpolation(from, to, 1.4, rect);
            CHECK(at0 != nullptr && atHalf != nullptr && at1 != nullptr && atExtra != nullptr);
            CHECK(at0->isValid() && atHalf->isValid() && at1->isValid() && atExtra->isValid());
            CHECK(at0->depthNormalization() == to->depthNormalization());
            CHECK(meshVerticesMatch(*at1, *to, 1e-5f));
            // Linear midpoint between t = 0 and t = 1 matches t = 0.5 across all vertices.
            for (size_t index = 0; index < atHalf->vertices().size(); ++index) {
                const auto &v0 = at0->vertices()[index];
                const auto &vm = atHalf->vertices()[index];
                const auto &v1 = at1->vertices()[index];
                CHECK_NEAR(vm.from[0], 0.5f * (v0.from[0] + v1.from[0]), 1e-5f);
                CHECK_NEAR(vm.from[1], 0.5f * (v0.from[1] + v1.from[1]), 1e-5f);
                CHECK_NEAR(vm.to[0], 0.5f * (v0.to[0] + v1.to[0]), 1e-5f);
                CHECK_NEAR(vm.to[1], 0.5f * (v0.to[1] + v1.to[1]), 1e-5f);
                CHECK_NEAR(vm.to[2], 0.5f * (v0.to[2] + v1.to[2]), 1e-5f);
            }
        }
    }
    const auto small = makeMesh(transformSample(1, 2, 1), MeshDepthNormalization::Absolute);
    const auto large = makeMesh(transformSample(3, 2, 1), MeshDepthNormalization::Absolute);
    const auto invalid = makeMesh(transformSample(3, 2, 1, true), MeshDepthNormalization::Absolute);
    CHECK(MeshTransform::evaluateInterpolation(small, large, 0.5, rects[0]) == large);
    CHECK(MeshTransform::evaluateInterpolation(small, invalid, 0.5, rects[0]) == nullptr);
    CHECK(MeshTransform::evaluateInterpolation(nullptr, large, 0.5, rects[0]) == nullptr);
}

void mixing() {
    const ipr::Rect rect(0, 0, 100, 50);
    const auto from = makeMesh(transformSample(3, 2, 11), MeshDepthNormalization::Width);
    const auto to = makeMesh(transformSample(3, 2, 12), MeshDepthNormalization::Height);
    CHECK(MeshTransform::mix(nullptr, to, 0.5, rect) == nullptr);
    CHECK(MeshTransform::mix(from, nullptr, 0.5, rect) == nullptr);
    CHECK(MeshTransform::mix(from, to, 0.000009, rect) == from);
    CHECK(MeshTransform::mix(from, to, -0.000009, rect) == from);
    CHECK(MeshTransform::mix(from, to, 0.999991, rect) == to);
    const auto mixed = MeshTransform::mix(from, to, 0.25, rect);
    const auto evaluated = MeshTransform::evaluateInterpolation(from, to, 0.25, rect);
    CHECK(mixed != from && mixed != to && mixed != nullptr);
    CHECK(meshVerticesMatch(*mixed, *evaluated, 0.0f));
    CHECK(mixed->depthNormalization() == MeshDepthNormalization::Height);
}

void defaults() {
    const auto mesh = MeshTransform::create({}, {});
    CHECK(mesh->depthNormalization() == MeshDepthNormalization::None);
    CHECK(mesh->subdivisionSteps() == -1);
    CHECK(mesh->renderedSubdivisionSteps() == 3);
    CHECK_FALSE(mesh->replicatesEdges());
    CHECK_FALSE(mesh->preallocatesBounds());
    CHECK(mesh->isValid());
    CHECK(MeshTransform::create({}, {}, MeshDepthNormalization::None, 0)->renderedSubdivisionSteps() == 0);
    CHECK(MeshTransform::create({}, {}, MeshDepthNormalization::None, 5)->renderedSubdivisionSteps() == 5);
}

void layerProperty() {
    const auto layer = std::make_shared<ipr::Layer>();
    CHECK(layer->meshTransform() == nullptr);
    const auto mesh = makeMesh(transformSample(3, 2, 1), MeshDepthNormalization::None);
    const auto counts = layer->changeCounts();
    CHECK(layer->setMeshTransform(mesh));
    CHECK_FALSE(layer->setMeshTransform(mesh));
    CHECK(layer->meshTransform() == mesh);
    const auto composition = static_cast<size_t>(ipr::LayerChange::Composition);
    CHECK(layer->changeCounts()[composition] == counts[composition] + 1);
    const auto copy = layer->makeRenderCopy();
    copy->copyRenderState(*layer);
    CHECK(copy->meshTransform() == mesh);
    const auto target = std::make_shared<ipr::Layer>();
    target->setPropertyMatch(layer, ipr::LayerProperty::MeshTransform);
    CHECK(target->meshTransform() == mesh);
    CHECK(layer->setMeshTransform(nullptr));
    CHECK(target->meshTransform() == nullptr);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"recomputation", recomputation},
        {"validation", validation},
        {"geometry", geometry},
        {"unapply", unapply},
        {"distance", distance},
        {"evaluation", evaluation},
        {"mixing", mixing},
        {"defaults", defaults},
        {"layerProperty", layerProperty},
    });
}
