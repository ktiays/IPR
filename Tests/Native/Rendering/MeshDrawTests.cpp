//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/MeshDraw.h"
#include "Rendering/SceneComposition.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/BackdropLayer.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/MeshTransform.h"
#include "Support/TestSupport.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <random>
#include <vector>

using namespace ipr;
using namespace ipr::rendering;

namespace {

/// Expected quad vertex positions for a single 2-D face.
std::array<std::array<float, 4>, 4> expectedPositions(const std::array<std::array<float, 3>, 4> &to) {
    const float dx = (to[0][0] + to[2][0]) - (to[1][0] + to[3][0]);
    const float dy = (to[0][1] + to[2][1]) - (to[1][1] + to[3][1]);
    if (static_cast<double>(std::fabs(dx)) < 1e-6 && static_cast<double>(std::fabs(dy)) < 1e-6) {
        std::array<std::array<float, 4>, 4> out;
        for (int k = 0; k < 4; k++) {
            out[k] = {to[k][0], to[k][1], to[k][2], 1.0f};
        }
        return out;
    }
    const float x1 = to[1][0];
    const float y1 = to[1][1];
    const float x2 = to[2][0];
    const float y2 = to[2][1];
    const float x3 = to[3][0];
    const float y3 = to[3][1];
    const float e1x = x3 - x2;
    const float e1y = y1 - y2;
    const float e2x = x1 - x2;
    const float e2y = y3 - y2;
    const float reciprocal = 1.0f / (e2y * e2x - e1y * e1x);
    const float a = (e2y * dx - e1x * dy) * reciprocal;
    const float b = (e2x * dy - e1y * dx) * reciprocal;
    const float w1 = a + 1.0f;
    const float w3 = b + 1.0f;
    const float w2 = w1 + b;
    return {{
        {to[0][0], to[0][1], to[0][2], 1.0f},
        {x1 * w1, y1 * w1, to[1][2] * w1, w1},
        {x2 * w2, y2 * w2, to[2][2] * w2, w2},
        {x3 * w3, y3 * w3, to[3][2] * w3, w3},
    }};
}

std::shared_ptr<const MeshTransform> gridMesh(
    int columns,
    int rows,
    float (*fx)(float, float),
    float (*fy)(float, float),
    float (*fz)(float, float),
    MeshDepthNormalization normalization = MeshDepthNormalization::None,
    int32_t steps = -1,
    bool replicatesEdges = false
) {
    std::vector<MeshVertex> vertices;
    for (int r = 0; r <= rows; ++r) {
        for (int c = 0; c <= columns; ++c) {
            const float u = (float)c / (float)columns;
            const float v = (float)r / (float)rows;
            vertices.push_back({{u, v}, {fx(u, v), fy(u, v), fz(u, v)}});
        }
    }
    std::vector<MeshFace> faces;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < columns; ++c) {
            const uint32_t a = (uint32_t)(r * (columns + 1) + c);
            faces.push_back({{a, a + 1, a + 1 + (uint32_t)columns + 1, a + (uint32_t)columns + 1}, {0, 0, 0, 0}});
        }
    }
    return MeshTransform::create(std::move(vertices), faces, normalization, steps, replicatesEdges);
}

MeshMatrix matrixOf(const Transform3D &transform) {
    return transform.values();
}

Transform3D transformOf(const MeshMatrix &matrix) {
    return Transform3D::fromValues(matrix);
}

/// Z-axis rotation matrix in row-vector form.
Transform3D rotationZ(double radians) {
    return Transform3D::rotation(radians, 0, 0, 1);
}

Transform3D scaling(double x, double y, double z) {
    return transformOf(meshScale(x, y, z));
}

/// A reflection of y, followed by a quarter turn by −π / 2 about z.
Transform3D flipQuarterTurn() {
    return transformOf(concatMeshMatrices(meshScale(1, -1, 1), matrixOf(rotationZ(-3.14159265358979 / 2))));
}

float sameX(float u, float) {
    return u;
}

float sameY(float, float v) {
    return v;
}

float flat(float, float) {
    return 0;
}

float bulge(float u, float v) {
    return 0.5f * std::sin(3.14159265f * u) * std::sin(3.14159265f * v);
}

float grownX(float u, float) {
    return -0.25f + 1.5f * u;
}

float grownY(float, float v) {
    return -0.25f + 1.5f * v;
}

float rampZ(float u, float) {
    return 4.0f * u;
}

float keystoneX(float u, float v) {
    return 0.5f + (u - 0.5f) * (1.0f - 0.4f * v);
}

/// A 2 × 2 grid that replicates its edges, its middle vertex moved.
std::shared_ptr<const MeshTransform> replicatingMesh() {
    return gridMesh(2, 2, [](float u, float v) { return u + 0.1f * u * (1 - u) * v; }, sameY, flat, MeshDepthNormalization::None, -1, true);
}

/// Over random quads, projective faces compute the homography of the unit square so that the midpoint
/// of diagonal 0-2 in homogeneous space lands on the intersection of the quad diagonals.
void faceQuadsPreserveProjectiveHomography() {
    std::mt19937 random(7);
    // Multiples of 1/64: a parallelogram's sums are exact in float.
    std::uniform_int_distribution<int> steps(-384, 384);
    const auto jitter = [&](std::mt19937 &generator) {
        return (float)steps(generator) / 64.0f;
    };
    for (int index = 0; index < 500; ++index) {
        const bool parallelogram = index % 5 == 0;
        std::array<std::array<float, 3>, 4> to = {{
            {3.0f + jitter(random), -7.0f + jitter(random), jitter(random)},
            {43.0f + jitter(random), -7.0f + jitter(random), jitter(random)},
            {43.0f + jitter(random), 23.0f + jitter(random), jitter(random)},
            {3.0f + jitter(random), 23.0f + jitter(random), jitter(random)},
        }};
        if (parallelogram) {
            to[2][0] = to[1][0] + to[3][0] - to[0][0];
            to[2][1] = to[1][1] + to[3][1] - to[0][1];
        }
        const auto quad = flatMeshFaceQuad(to);
        const auto expected = expectedPositions(to);
        for (size_t corner = 0; corner < 4; ++corner) {
            for (size_t axis = 0; axis < 4; ++axis) {
                CHECK_NEAR(quad[corner][axis], expected[corner][axis], 1e-4f);
            }
            CHECK(std::fabs(quad[corner][0] / quad[corner][3] - to[corner][0]) < 1e-3);
            CHECK(std::fabs(quad[corner][1] / quad[corner][3] - to[corner][1]) < 1e-3);
        }
        if (parallelogram) {
            CHECK(quad[1][3] == 1.0f && quad[2][3] == 1.0f && quad[3][3] == 1.0f);
            continue;
        }
        // The diagonals' intersection p0 + t (p2 − p0) = p1 + s (p3 − p1).
        const double ax = to[2][0] - to[0][0];
        const double ay = to[2][1] - to[0][1];
        const double bx = to[3][0] - to[1][0];
        const double by = to[3][1] - to[1][1];
        const double cx = to[1][0] - to[0][0];
        const double cy = to[1][1] - to[0][1];
        const double denominator = ax * by - ay * bx;
        if (std::fabs(denominator) < 1e-3) {
            continue;
        }
        const double t = (cx * by - cy * bx) / denominator;
        const double ix = to[0][0] + t * ax;
        const double iy = to[0][1] + t * ay;
        const double w = 0.5 * (quad[0][3] + quad[2][3]);
        const double mx = 0.5 * (quad[0][0] + quad[2][0]) / w;
        const double my = 0.5 * (quad[0][1] + quad[2][1]) / w;
        CHECK(std::fabs(mx - ix) < 1e-2 && std::fabs(my - iy) < 1e-2);
    }
}

void pointsMapByMatrix() {
    std::array<float, 16> matrix{};
    for (size_t index = 0; index < 16; ++index) {
        matrix[index] = 0.1f * (float)index - 0.7f;
    }
    const std::array<float, 4> point{1.5f, -2.25f, 0.375f, 1.0f};
    const auto mapped = meshApplyToPoint4(matrix, point);
    for (size_t column = 0; column < 4; ++column) {
        const float value = matrix[column] * point[0] + matrix[4 + column] * point[1] +
            matrix[8 + column] * point[2] + matrix[12 + column] * point[3];
        CHECK_NEAR(mapped[column], value, 1e-6f);
    }
}

/// A flat mesh draws its subdivided faces in order through one matrix; a mesh with depth maps its points on
/// the CPU and draws its faces back to front.
void geometryTakesTheFlatOrTheDepthPath() {
    const Rect bounds{0, 0, 64, 64};
    const MeshMatrix toTarget = meshTranslation(16, 16, 0);
    const MeshMatrix clip = meshClipSpace(96, 96);
    MeshTextureMapping texture;
    texture.scale = {0.5f, 0.5f};
    texture.offset = {0.25f, 0.125f};

    const auto flatMesh = gridMesh(2, 2, keystoneX, sameY, flat, MeshDepthNormalization::None, 1);
    const auto flatGeometry = meshDrawGeometry(*flatMesh, bounds, toTarget, clip, texture);
    CHECK(flatGeometry && flatGeometry->flat);
    // One step of four faces: sixteen faces of two triangles each.
    CHECK(flatGeometry->vertices.size() == 16 * 6);
    // The matrix maps the mesh's (0, 0) to the layer's origin at (16, 16) of a 96-pixel target: clip
    // (−2/3, 2/3).
    const auto &m = flatGeometry->matrix;
    CHECK(std::fabs(m[12] - (-1.0f + 2.0f * 16 / 96)) < 1e-6 && std::fabs(m[13] - (1.0f - 2.0f * 16 / 96)) < 1e-6);
    CHECK(m[2] == 0 && m[6] == 0 && m[10] == 0 && m[14] == 0);
    for (const auto &vertex : flatGeometry->vertices) {
        CHECK(vertex.texcoord[0] >= 0.25f && vertex.texcoord[0] <= 0.75f);
        CHECK(vertex.texcoord[1] >= 0.125f && vertex.texcoord[1] <= 0.625f);
    }
    // Each quad is two triangles over its corners (0, 1, 2) and (2, 3, 0).
    for (size_t face = 0; face < 16; ++face) {
        const auto *quad = &flatGeometry->vertices[face * 6];
        CHECK(quad[2] == quad[3] && quad[0] == quad[5]);
    }

    const auto depthMesh = gridMesh(4, 4, sameX, sameY, bulge, MeshDepthNormalization::Width, 0);
    const auto depthGeometry = meshDrawGeometry(*depthMesh, bounds, toTarget, clip, texture);
    CHECK(depthGeometry && !depthGeometry->flat && depthGeometry->vertices.size() == 16 * 6);
    // The positions are in the target's pixels; the matrix is the clip space alone.
    const auto clipSpace = meshClipSpace(96, 96);
    for (size_t index = 0; index < 16; ++index) {
        CHECK(depthGeometry->matrix[index] == (float)clipSpace[index]);
    }
    // Back to front: the mean depth of each drawn face never falls.
    float previous = -INFINITY;
    for (size_t face = 0; face < 16; ++face) {
        const auto *quad = &depthGeometry->vertices[face * 6];
        const float depth = ((quad[1].position[2] + quad[0].position[2]) + (quad[2].position[2] + quad[4].position[2])) * 0.25f;
        CHECK(depth >= previous);
        previous = depth;
    }
    // Width normalization scales z by half the width: the middle vertex is lifted 0.5 × 32 points.
    float highest = -INFINITY;
    for (const auto &vertex : depthGeometry->vertices) {
        highest = std::max(highest, vertex.position[2]);
    }
    CHECK(std::fabs(highest - 16.0f) < 1e-4);
}

/// A meshed layer covers its mesh's frame through its transform, clipped by its bounds when it clips to
/// them; nothing for a box it does not overlap; unbounded when a corner is behind the eye.
void framesFollowTheMesh() {
    const auto grown = gridMesh(1, 1, grownX, grownY, flat);
    const Rect bounds{0, 0, 40, 40};
    const MeshMatrix place = meshTranslation(20, 20, 0);
    const auto frame = meshedLayerFrame(*grown, bounds, false, {ProjectionBoundsKind::Finite, bounds}, place);
    CHECK(frame.kind == ProjectionBoundsKind::Finite && frame.rect == Rect(10, 10, 60, 60));
    const auto clipped = meshedLayerFrame(*grown, bounds, true, {ProjectionBoundsKind::Finite, bounds}, place);
    CHECK(clipped.kind == ProjectionBoundsKind::Finite && clipped.rect == Rect(20, 20, 40, 40));
    const auto outside = meshedLayerFrame(*grown, bounds, false, {ProjectionBoundsKind::Finite, {100, 100, 5, 5}}, place);
    CHECK(outside.kind == ProjectionBoundsKind::Empty);
    CHECK(meshedLayerFrame(*grown, bounds, false, {}, place).kind == ProjectionBoundsKind::Empty);

    const auto lifted = gridMesh(1, 1, sameX, sameY, rampZ, MeshDepthNormalization::Width);
    MeshMatrix perspective = identityMeshMatrix();
    perspective[11] = -1.0 / 50;
    const auto behind = meshedLayerFrame(*lifted, bounds, false, {ProjectionBoundsKind::Finite, bounds}, perspective);
    CHECK(behind.kind == ProjectionBoundsKind::Unbounded);
    CHECK(meshVolumeBounds(Volume::null(), place).kind == ProjectionBoundsKind::Empty);
}

/// A meshed node is drawn as a group through its mesh: it rasters offscreen for the mesh unless another
/// reason comes first, is never mapped, and keeps its ancestors from being mapped.
void meshesRouteTheirLayerAsAGroup() {
    SceneNode root;
    SceneNode container;
    container.parent = 0;
    container.transformClass = TransformClass::Rectilinear;
    SceneNode meshed;
    meshed.parent = 1;
    meshed.hasContent = true;
    meshed.meshed = true;
    const auto composition = buildSceneComposition({root, container, meshed}, {});
    const auto &node = composition.nodes[2];
    CHECK(node.meshed && node.projected && !node.mapped && node.route == RenderRoute::Offscreen);
    CHECK(!node.deferredProjection);
    CHECK(offscreenReason(meshed, node) == ipr::RenderPassReason::mesh);
    CHECK(!composition.nodes[1].mapped && composition.nodes[1].projected);

    meshed.hasFilters = true;
    const auto filtered = buildSceneComposition({root, container, meshed}, {});
    CHECK(offscreenReason(meshed, filtered.nodes[2]) == ipr::RenderPassReason::filter);
}

/// The snapshot marks a layer with a valid mesh, and its superlayer's extent holds the mesh's frame.
void snapshotsHoldTheMeshedFrame() {
    auto root = std::make_shared<Layer>();
    root->setBounds({0, 0, 100, 100});
    auto meshed = std::make_shared<Layer>();
    meshed->setFrame({20, 20, 40, 40});
    meshed->setMeshTransform(gridMesh(1, 1, grownX, sameY, flat));
    root->addSublayer(meshed);
    SceneSnapshot snapshot;
    snapshot.beginFrame();
    Rect rootBox;
    snapshot.prepareLayers(
        root,
        [&](const auto &layer) {
            return layer == meshed ? ProjectionBounds{ProjectionBoundsKind::Finite, {0, 0, 40, 40}} : ProjectionBounds{};
        },
        [&](const auto &layer, const SceneSnapshot::LayerGeometryResult &geometry) {
            if (layer == root) {
                rootBox = geometry.boundingBox.rect;
            }
        }
    );
    snapshot.updateComposition();
    CHECK(snapshot.nodes()[1].meshed && snapshot.composition().nodes[1].meshed);
    // The mesh grows the layer by a quarter of its width on each side: (10, 20, 60, 40).
    CHECK(rootBox == Rect(10, 20, 60, 40));
    const auto frame = snapshot.meshedFrame(1);
    CHECK(frame && frame->rect == Rect(10, 20, 60, 40));
    CHECK(!snapshot.meshedFrame(0));
}

void rectilinearityMatchesAxisAlignment() {
    CHECK(meshMatrixIsRectilinear(identityMeshMatrix()));
    CHECK(meshMatrixIsRectilinear(matrixOf(flipQuarterTurn())));
    CHECK(meshMatrixIsRectilinear(meshScale(-2, 3, 1)));
    CHECK(!meshMatrixIsRectilinear(matrixOf(rotationZ(0.3))));
    MeshMatrix perspective = identityMeshMatrix();
    perspective[7] = 0.01;
    CHECK(!meshMatrixIsRectilinear(perspective));
    MeshMatrix weighted = identityMeshMatrix();
    weighted[15] = 2;
    CHECK(!meshMatrixIsRectilinear(weighted));
    // Within 1e-6 of zero counts as zero.
    MeshMatrix residue = matrixOf(rotationZ(-3.14159265358979 / 2));
    residue[0] = 5e-7;
    CHECK(meshMatrixIsRectilinear(residue));
}

/// Any failed condition routes the mesh through a group surface.
void backdropMeshesFollowTheDecisionRule() {
    const MeshMatrix toTarget = concatMeshMatrices(matrixOf(flipQuarterTurn()), meshScale(3, 3, 1));
    const auto lone = [](const auto &configure) {
        auto layer = std::make_shared<BackdropLayer>();
        layer->setFrame({10, 10, 40, 40});
        layer->setMeshTransform(replicatingMesh());
        configure(*layer);
        return layer;
    };
    const auto none = [](BackdropLayer &) {};
    CHECK(drawsMeshThroughBackdrop(*lone(none), toTarget, 1));
    CHECK(drawsMeshThroughBackdrop(*lone(none), identityMeshMatrix(), 1));
    // Not a backdrop layer.
    auto ordinary = std::make_shared<Layer>();
    ordinary->setMeshTransform(replicatingMesh());
    CHECK(!drawsMeshThroughBackdrop(*ordinary, toTarget, 1));
    // A transform that is not rectilinear.
    CHECK(!drawsMeshThroughBackdrop(*lone(none), matrixOf(rotationZ(0.3)), 1));
    // No mesh, or one that does not replicate its edges.
    CHECK(!drawsMeshThroughBackdrop(*lone([](BackdropLayer &layer) { layer.setMeshTransform(nullptr); }), toTarget, 1));
    CHECK(!drawsMeshThroughBackdrop(
        *lone([](BackdropLayer &layer) { layer.setMeshTransform(gridMesh(2, 2, sameX, sameY, flat)); }),
        toTarget,
        1
    ));
    // A corner radius, or any one of the corner radii, without a clip.
    CHECK(!drawsMeshThroughBackdrop(*lone([](BackdropLayer &layer) { layer.setCornerRadius(8); }), toTarget, 1));
    CHECK(!drawsMeshThroughBackdrop(
        *lone([](BackdropLayer &layer) { layer.setCornerRadii({0, 0, 0.5, 0}); }),
        toTarget,
        1
    ));
    // Another member in the group.
    CHECK(!drawsMeshThroughBackdrop(*lone(none), toTarget, 2));
}

/// Through a reflection and a quarter turn, each vertex of an identity mesh samples the source texel
/// its own position covers (the source is the device's pixels times 0.5 from (6, 4), in a 512 x 256 surface).
void backdropTexcoordsFollowTheTransform() {
    const Rect bounds{0, 0, 40, 30};
    const auto mesh = gridMesh(2, 2, sameX, sameY, flat, MeshDepthNormalization::None, -1, true);
    for (const auto &transform : {flipQuarterTurn(), scaling(-1, 1, 1), rotationZ(3.14159265358979 / 2), Transform3D{}}) {
        const MeshMatrix toDevice = concatMeshMatrices(
            concatMeshMatrices(layerToSuperlayer(transform, {20, 15}, {50, 60}), meshScale(3, 3, 1)),
            meshTranslation(0, 0, 0)
        );
        const MeshTextureMapping texture = meshTextureMappingFromRect(bounds, toDevice, 0.5f, {6, 4}, {512, 256});
        const auto geometry = meshDrawGeometry(*mesh, bounds, toDevice, meshClipSpace(400, 400), texture);
        CHECK(geometry && geometry->flat);
        for (const auto &vertex : geometry->vertices) {
            // The vertex's device pixel, from its clip-space position.
            const auto clip = meshApplyToPoint4(geometry->matrix, vertex.position);
            const double x = (clip[0] / clip[3] + 1) * 200;
            const double y = (1 - clip[1] / clip[3]) * 200;
            CHECK_NEAR(vertex.texcoord[0] * 512.0, x * 0.5 - 6, 1e-3);
            CHECK_NEAR(vertex.texcoord[1] * 256.0, y * 0.5 - 4, 1e-3);
        }
    }
}

/// The snapshot routes a lone backdrop with an edge-replicating mesh to its capture's mesh draw, in its
/// context's space, and every disqualified one to the group path.
void snapshotsRouteLoneBackdropMeshes() {
    const auto route = [](const auto &configure) {
        auto root = std::make_shared<Layer>();
        root->setBounds({0, 0, 100, 100});
        auto backdrop = std::make_shared<BackdropLayer>();
        backdrop->setFrame({20, 20, 40, 40});
        backdrop->setGroupName(std::string("Mesh"));
        backdrop->setTransform(flipQuarterTurn());
        backdrop->setMeshTransform(replicatingMesh());
        root->addSublayer(backdrop);
        configure(*root, *backdrop);
        SceneSnapshot snapshot;
        snapshot.beginFrame();
        snapshot.prepareLayers(
            root,
            [](const auto &) {
                return ProjectionBounds{};
            },
            [](const auto &, const SceneSnapshot::LayerGeometryResult &) {}
        );
        snapshot.updateComposition();
        const NodeID node = snapshot.nodeID(backdrop);
        return std::make_pair(snapshot.nodes()[node], snapshot.composition().nodes[node]);
    };
    const auto none = [](Layer &, BackdropLayer &) {};
    {
        const auto [node, composition] = route(none);
        CHECK(node.drawsBackdropMesh && !node.meshed);
        CHECK(composition.route == RenderRoute::Backdrop && !composition.meshed && !composition.projected && !composition.mapped);
    }
    const auto grouped = [&](const auto &configure) {
        const auto [node, composition] = route(configure);
        return !node.drawsBackdropMesh && node.meshed && composition.meshed && composition.projected;
    };
    // Another drawn member of the group.
    CHECK(grouped([](Layer &root, BackdropLayer &) {
        auto other = std::make_shared<BackdropLayer>();
        other->setFrame({0, 0, 10, 10});
        other->setGroupName(std::string("Mesh"));
        root.addSublayer(other);
    }));
    // A member that is not drawn, or one of another group, leaves it alone.
    {
        const auto [node, composition] = route([](Layer &root, BackdropLayer &) {
            auto hidden = std::make_shared<BackdropLayer>();
            hidden->setFrame({0, 0, 10, 10});
            hidden->setGroupName(std::string("Mesh"));
            hidden->setOpacity(0);
            root.addSublayer(hidden);
            auto other = std::make_shared<BackdropLayer>();
            other->setFrame({0, 0, 10, 10});
            other->setGroupName(std::string("Other"));
            root.addSublayer(other);
        });
        CHECK(node.drawsBackdropMesh && !composition.projected);
    }
    CHECK(grouped([](Layer &, BackdropLayer &backdrop) { backdrop.setCornerRadius(4); }));
    CHECK(grouped([](Layer &, BackdropLayer &backdrop) { backdrop.setTransform(rotationZ(0.3)); }));
    CHECK(grouped([](Layer &, BackdropLayer &backdrop) {
        backdrop.setMeshTransform(gridMesh(2, 2, sameX, sameY, flat));
    }));
    // A superlayer's rotation makes the concatenated transform not rectilinear.
    CHECK(grouped([](Layer &root, BackdropLayer &backdrop) {
        auto container = std::make_shared<Layer>();
        container->setFrame({0, 0, 100, 100});
        container->setTransform(rotationZ(0.3));
        root.addSublayer(container);
        container->addSublayer(backdrop.shared_from_this());
    }));
    // IPR builds the backdrop's own draw only: a sublayer sends it to the group path.
    CHECK(grouped([](Layer &, BackdropLayer &backdrop) {
        auto sublayer = std::make_shared<Layer>();
        sublayer->setFrame({0, 0, 4, 4});
        backdrop.addSublayer(sublayer);
    }));
    const auto mask = [](BackdropLayer &backdrop) {
        auto layer = std::make_shared<Layer>();
        layer->setFrame({0, 0, 10, 10});
        layer->setBackgroundColor({0, 0, 0, 1});
        backdrop.setMask(layer);
    };
    {
        const auto [node, composition] = route([&](Layer &, BackdropLayer &backdrop) { mask(backdrop); });
        CHECK(!node.drawsBackdropMesh && !node.meshed && node.hasMask);
        CHECK(composition.route == RenderRoute::Backdrop && !composition.meshed);
    }
    // A translucent one is drawn through its mesh before the mask: IPR takes the group path.
    CHECK(grouped([&](Layer &, BackdropLayer &backdrop) {
        mask(backdrop);
        backdrop.setOpacity(0.5);
    }));
}

} // namespace

int main() {
    return iprtest::runTests({
        {"faceQuadsPreserveProjectiveHomography", faceQuadsPreserveProjectiveHomography},
        {"pointsMapByMatrix", pointsMapByMatrix},
        {"geometryTakesTheFlatOrTheDepthPath", geometryTakesTheFlatOrTheDepthPath},
        {"framesFollowTheMesh", framesFollowTheMesh},
        {"meshesRouteTheirLayerAsAGroup", meshesRouteTheirLayerAsAGroup},
        {"snapshotsHoldTheMeshedFrame", snapshotsHoldTheMeshedFrame},
        {"rectilinearityMatchesAxisAlignment", rectilinearityMatchesAxisAlignment},
        {"backdropMeshesFollowTheDecisionRule", backdropMeshesFollowTheDecisionRule},
        {"backdropTexcoordsFollowTheTransform", backdropTexcoordsFollowTheTransform},
        {"snapshotsRouteLoneBackdropMeshes", snapshotsRouteLoneBackdropMeshes},
    });
}
