//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <cstdint>

namespace ipr {

// Same-name value matching only; content, filters and hierarchy are not copied.
enum class LayerProperty : uint32_t {
  None = 0,
  Bounds = 1u << 0,
  Position = 1u << 1,
  AnchorPoint = 1u << 2,
  Transform = 1u << 3,
  Opacity = 1u << 4,
  CornerRadii = 1u << 5,
  CornerCurve = 1u << 6,
  ClipToBounds = 1u << 7,
  CompositesInParent = 1u << 8,
  CompositingMode = 1u << 9,
  IsolatesCompositing = 1u << 10,
  ContentGravity = 1u << 11,
  MinificationFilter = 1u << 12,
  MagnificationFilter = 1u << 13,
  MeshTransform = 1u << 14,
  All = (1u << 15) - 1,
};

constexpr LayerProperty operator|(LayerProperty lhs, LayerProperty rhs) {
  return static_cast<LayerProperty>(static_cast<uint32_t>(lhs) |
                                    static_cast<uint32_t>(rhs));
}

constexpr LayerProperty operator&(LayerProperty lhs, LayerProperty rhs) {
  return static_cast<LayerProperty>(static_cast<uint32_t>(lhs) &
                                    static_cast<uint32_t>(rhs));
}

} // namespace ipr
