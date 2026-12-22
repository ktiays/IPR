//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Enumeration.h"
#include "Support/TestSupport.h"

namespace {

void emptyListNeedsOneQuery() {
    std::vector<int> values{99};
    unsigned calls = 0;
    auto result = ipr::vulkan::enumerate(values, [&](uint32_t *count, int *data) {
        CHECK_EQUAL(data, nullptr);
        ++calls;
        *count = 0;
        return VK_SUCCESS;
    });
    CHECK_EQUAL(result, VK_SUCCESS);
    CHECK_EQUAL(calls, 1u);
    CHECK(values.empty());
}

void growingListRetriesWithoutPartialOutput() {
    std::vector<int> values{99};
    unsigned fills = 0;
    auto result = ipr::vulkan::enumerate(values, [&](uint32_t *count, int *data) {
        CHECK(values.empty());
        if (!data) {
            *count = fills ? 2 : 1;
            return VK_SUCCESS;
        }
        data[0] = 10;
        if (++fills == 1) {
            return VK_INCOMPLETE;
        }
        CHECK_EQUAL(*count, 2u);
        data[1] = 20;
        return VK_SUCCESS;
    });
    CHECK_EQUAL(result, VK_SUCCESS);
    CHECK((values == std::vector<int>{10, 20}));
    CHECK_EQUAL(fills, 2u);
}

void shrinkingListPublishesOnlyWrittenItems() {
    std::vector<int> values;
    auto result = ipr::vulkan::enumerate(values, [](uint32_t *count, int *data) {
        if (!data) {
            *count = 3;
        } else {
            data[0] = 10;
            *count = 1;
        }
        return VK_SUCCESS;
    });
    CHECK_EQUAL(result, VK_SUCCESS);
    CHECK(values == std::vector<int>{10});
}

void driverFailureClearsOutput() {
    for (bool failsCount : {false, true}) {
        std::vector<int> values{99};
        auto result = ipr::vulkan::enumerate(values, [&](uint32_t *count, int *data) {
            if (failsCount || data) {
                return VK_ERROR_DEVICE_LOST;
            }
            *count = 2;
            return VK_SUCCESS;
        });
        CHECK_EQUAL(result, VK_ERROR_DEVICE_LOST);
        CHECK(values.empty());
    }
}

void unstableListHasBoundedRetries() {
    std::vector<int> values{99};
    unsigned calls = 0;
    auto result = ipr::vulkan::enumerate(values, [&](uint32_t *count, int *data) {
        ++calls;
        CHECK_LESS_EQUAL(calls, 16u);
        if (!data) {
            *count = 1;
            return VK_SUCCESS;
        }
        return VK_INCOMPLETE;
    });
    CHECK_EQUAL(result, VK_INCOMPLETE);
    CHECK_EQUAL(calls, 16u);
    CHECK(values.empty());
}

void oversizedReturnedCountCannotPublishDefaultHandles() {
    std::vector<int> values;
    auto result = ipr::vulkan::enumerate(values, [](uint32_t *count, int *data) {
        *count = data ? 2 : 1;
        return VK_SUCCESS;
    });
    CHECK_EQUAL(result, VK_INCOMPLETE);
    CHECK(values.empty());
}

void allocationFailureUsesNativeError() {
    for (bool lengthFailure : {false, true}) {
        std::vector<int> values{99};
        auto result = ipr::vulkan::enumerate(values, [&](uint32_t *, int *) -> VkResult {
            if (lengthFailure) {
                throw std::length_error("Injected allocation capacity failure");
            }
            throw std::bad_alloc();
        });
        CHECK_EQUAL(result, VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK(values.empty());
    }
}

} // namespace

int main() {
    return iprtest::runTests({
        {"Empty lists do not repeat the count query", emptyListNeedsOneQuery},
        {"Growth retries before publishing data", growingListRetriesWithoutPartialOutput},
        {"Shrinkage excludes unwritten entries", shrinkingListPublishesOnlyWrittenItems},
        {"Native failures never publish partial lists", driverFailureClearsOutput},
        {"Unstable enumeration cannot loop forever", unstableListHasBoundedRetries},
        {"Oversized driver counts cannot expose uninitialized handles", oversizedReturnedCountCannotPublishDefaultHandles},
        {"Allocation exceptions become native failures", allocationFailureUsesNativeError},
    });
}
