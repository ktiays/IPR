//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <vulkan/vulkan.h>
#include <new>
#include <stdexcept>
#include <vector>

namespace ipr::vulkan {

/// Queries a Vulkan count/data list without publishing partial results. The list may change
/// between queries; bounded retries allow the caller to recover instead of blocking forever.
/// Returned handles are borrowed, as for the underlying enumeration command.
template <typename T, typename Query>
VkResult enumerate(std::vector<T> &values, Query query) {
    values.clear();
    constexpr unsigned kMaximumAttempts = 8;
    try {
        std::vector<T> candidates;
        for (unsigned attempt = 0; attempt < kMaximumAttempts; ++attempt) {
            uint32_t count = 0;
            VkResult result = query(&count, static_cast<T *>(nullptr));
            if (result == VK_INCOMPLETE) {
                continue;
            }
            if (result != VK_SUCCESS) {
                return result;
            }
            if (!count) {
                return VK_SUCCESS;
            }
            candidates.resize(count);
            result = query(&count, candidates.data());
            if (result == VK_INCOMPLETE || (result == VK_SUCCESS && count > candidates.size())) {
                continue;
            }
            if (result != VK_SUCCESS) {
                return result;
            }
            candidates.resize(count);
            values.swap(candidates);
            return VK_SUCCESS;
        }
    } catch (const std::bad_alloc &) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    } catch (const std::length_error &) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return VK_INCOMPLETE;
}

} // namespace ipr::vulkan
