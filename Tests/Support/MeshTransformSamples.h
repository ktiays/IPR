//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace iprtest::mesh {

struct Sample {
    // from x, from y, to x, to y, to z.
    std::vector<std::array<float, 5>> vertices;
    std::vector<std::array<uint32_t, 4>> faces;
    // Four per face, edge `4f + k` ending at the face's vertex `k`.
    std::vector<float> weights;
};

// A grid of `columns × rows` faces with jittered vertices and weights from {0, 0.25, 0.5, 0.75};
// with `badIndex` the first face's third index names a vertex past the end.
inline Sample transformSample(uint32_t columns, uint32_t rows, uint64_t seed, bool badIndex = false) {
    std::mt19937_64 random(seed);
    Sample sample;
    const uint32_t vertexColumns = columns + 1;
    const uint32_t vertexCount = vertexColumns * (rows + 1);
    const uint32_t faceCount = columns * rows;
    for (uint32_t row = 0; row <= rows; row++) {
        for (uint32_t column = 0; column < vertexColumns; column++) {
            const float jitter = static_cast<float>(static_cast<int>(random() % 100) - 50) / 400.0f;
            const float fromX = static_cast<float>(column) / static_cast<float>(columns) + jitter * 0.1f;
            const float fromY = static_cast<float>(row) / static_cast<float>(rows);
            sample.vertices.push_back({fromX, fromY, fromX + jitter, fromY - jitter, jitter * 3});
        }
    }
    for (uint32_t row = 0; row < rows; row++) {
        for (uint32_t column = 0; column < columns; column++) {
            const uint32_t a = row * vertexColumns + column;
            std::array<uint32_t, 4> indices = {a, a + 1, a + 1 + vertexColumns, a + vertexColumns};
            if (badIndex && row == 0 && column == 0) {
                indices[2] = vertexCount + 3;
            }
            sample.faces.push_back(indices);
        }
    }
    for (uint32_t edge = 0; edge < 4 * faceCount; edge++) {
        sample.weights.push_back(static_cast<float>(random() % 4) * 0.25f);
    }
    return sample;
}

// `gridBytes` of MeshSubdivisionTests.mm: a grid of `columns × rows` faces with jittered vertices and
// weights from {0, 0.25, 0.5, 0.75, 1}; with `cornerFace` an extra face that shares one vertex with the grid.
inline Sample subdivisionSample(uint32_t columns, uint32_t rows, uint64_t seed, bool cornerFace) {
    std::mt19937_64 random(seed);
    Sample sample;
    const uint32_t vertexColumns = columns + 1;
    const uint32_t gridVertices = vertexColumns * (rows + 1);
    const uint32_t vertexCount = gridVertices + (cornerFace ? 3 : 0);
    const uint32_t faceCount = columns * rows + (cornerFace ? 1 : 0);
    for (uint32_t vertex = 0; vertex < vertexCount; vertex++) {
        const uint32_t row = vertex / vertexColumns;
        const uint32_t column = vertex % vertexColumns;
        const float jitter = static_cast<float>(static_cast<int>(random() % 100) - 50) / 400.0f;
        const float fromX = static_cast<float>(column) / static_cast<float>(columns) + jitter * 0.1f;
        const float fromY = static_cast<float>(row) / static_cast<float>(rows);
        sample.vertices.push_back({fromX, fromY, fromX + jitter, fromY - jitter * 0.5f, jitter * 7});
    }
    for (uint32_t row = 0; row < rows; row++) {
        for (uint32_t column = 0; column < columns; column++) {
            const uint32_t a = row * vertexColumns + column;
            sample.faces.push_back({a, a + 1, a + 1 + vertexColumns, a + vertexColumns});
        }
    }
    if (cornerFace) {
        sample.faces.push_back({gridVertices - 1, gridVertices, gridVertices + 1, gridVertices + 2});
    }
    for (uint32_t edge = 0; edge < 4 * faceCount; edge++) {
        sample.weights.push_back(static_cast<float>(random() % 5) * 0.25f);
    }
    return sample;
}

// FNV-1a over the bytes the tests append: every float and double by its bit pattern.
class Digest {
    public:
    void bytes(const void *data, size_t count) {
        const auto *bytes = static_cast<const uint8_t *>(data);
        for (size_t index = 0; index < count; index++) {
            value_ ^= bytes[index];
            value_ *= 0x100000001b3ull;
        }
    }

    template <typename T> void value(T value) {
        bytes(&value, sizeof(value));
    }

    uint64_t value() const {
        return value_;
    }

    private:
    uint64_t value_ = 0xcbf29ce484222325ull;
};

inline const std::vector<std::array<double, 4>> &geometryRects() {
    static const std::vector<std::array<double, 4>> rects = {
        {0, 0, 100, 50},
        {10, -20, 30, 70},
        {0, 0, 0, 10},
        {5, 5, -10, 10},
        {0, 0, 1e308, 1e308},
        {0, 0, __builtin_nan(""), 1},
        {200, 200, 5, 5},
    };
    return rects;
}

} // namespace iprtest::mesh
