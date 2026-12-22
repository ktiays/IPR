//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Shaders/ShaderTypes.h"
#include "Rendering/GlassDraw.h"

namespace ipr::metal {

/// Core's glass draw geometry (`rendering::GlassDrawGeometry`) in the glass fragments' layout.
shader::GlassDrawUniforms glassDrawUniforms(const ipr::rendering::GlassDrawGeometry &geometry);

} // namespace ipr::metal
