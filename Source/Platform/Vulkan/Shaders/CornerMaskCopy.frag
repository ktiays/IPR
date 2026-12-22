//
//  Created by ktiays on 2026/12/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput destination;

layout(location = 1) out vec4 outSaved;

void main() {
    outSaved = subpassLoad(destination);
}
