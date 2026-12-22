//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Shapes/PathSegmentCache.h"
#include <cmath>
#include <cstddef>
#include <type_traits>
#include "Metal/Shaders/ShaderTypes.h"

static_assert(std::is_trivially_copyable_v<ipr::path::PathSegment>);
static_assert(std::is_standard_layout_v<ipr::path::PathSegment>);
static_assert(sizeof(ipr::path::PathSegment) == sizeof(ipr::shader::PathSegment));
static_assert(alignof(ipr::path::PathSegment) == alignof(ipr::shader::PathSegment));
static_assert(offsetof(ipr::path::PathSegment, a) == offsetof(ipr::shader::PathSegment, a));
static_assert(offsetof(ipr::path::PathSegment, b) == offsetof(ipr::shader::PathSegment, b));
static_assert(offsetof(ipr::path::PathSegment, set) == offsetof(ipr::shader::PathSegment, set));
static_assert(offsetof(ipr::path::PathSegment, padding) == offsetof(ipr::shader::PathSegment, padding));
static_assert(static_cast<uint32_t>(ipr::path::FieldSet::Union) == ipr::shader::PathFieldSetUnion);
static_assert(static_cast<uint32_t>(ipr::path::FieldSet::Fill) == ipr::shader::PathFieldSetFill);
static_assert(static_cast<uint32_t>(ipr::path::FieldSet::Stroke) == ipr::shader::PathFieldSetStroke);

namespace ipr::metal {

id<MTLBuffer> PathSegmentCache::bufferForEntry(const std::shared_ptr<PathSegmentCacheEntry> &entry, id<MTLDevice> device) {
    if (entry->diagnostic) {
        return nil;
    }
    if (entry->buffer && entry->device == device) {
        return entry->buffer;
    }
    const auto &segments = entry->segments.segments;
    id<MTLBuffer> buffer = [device newBufferWithLength:std::max<size_t>(segments.size(), 1) * sizeof(ipr::shader::PathSegment)
                                             options:MTLResourceStorageModeShared];
    if (!buffer) {
        return nil;
    }
    if (!segments.empty()) {
        memcpy(buffer.contents, segments.data(), segments.size() * sizeof(ipr::shader::PathSegment));
    }
    entry->buffer = buffer;
    entry->device = device;
    ++uploadCount_;
    return buffer;
}


} // namespace ipr::metal
