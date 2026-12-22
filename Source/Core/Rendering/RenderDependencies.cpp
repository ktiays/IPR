//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RenderDependencies.h"
#include <algorithm>
#include <cstdint>
#include <numeric>

namespace ipr::rendering {

std::vector<size_t> orderCompositeAccesses(std::span<const CompositeAccess> accesses) {
    if (accesses.size() > kMaxCompositeAccesses) {
        return {};
    }
    std::vector<size_t> order(accesses.size());
    std::iota(order.begin(), order.end(), 0);
    std::vector<size_t> levels(accesses.size(), 0);
    for (size_t current = 0; current < accesses.size(); ++current) {
        const auto &next = accesses[current];
        for (size_t previous = 0; previous < current; ++previous) {
            const auto &prior = accesses[previous];
            if (next.barrier || prior.barrier || overlaps(prior.write, next.write) ||
                (next.read && overlaps(prior.write, *next.read)) ||
                (prior.read && overlaps(*prior.read, next.write))) {
                levels[current] = std::max(levels[current], levels[previous] + 1);
            }
        }
    }
    // Small reductions did not repay the loss of material-local execution in dense workloads.
    // Admit stage grouping only when each read level serves at least two captures on average.
    size_t captureCount = 0;
    size_t captureLevels = 0;
    std::vector<bool> seenLevel(accesses.size(), false);
    for (size_t index = 0; index < accesses.size(); ++index) {
        if (accesses[index].read) {
            ++captureCount;
            if (!seenLevel[levels[index]]) {
                seenLevel[levels[index]] = true;
                ++captureLevels;
            }
        }
    }
    if (captureCount < 2 || captureLevels * 2 > captureCount) {
        return {};
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return levels[a] < levels[b];
    });
    if (std::is_sorted(order.begin(), order.end())) {
        return {};
    }
    return order;
}

DependencyOrder orderRenderDependencies(const RenderDependencies &dependencies) {
    DependencyOrder result;
    const size_t count = dependencies.inputs.size();
    result.failed.resize(count, false);
    std::vector<uint8_t> state(count, 0);
    struct Cursor {
        size_t node;
        size_t input;
    };
    std::vector<Cursor> stack;
    for (size_t root = 0; root < count; ++root) {
        if (state[root] != 0) {
            continue;
        }
        state[root] = 1;
        stack.push_back({root, 0});
        while (!stack.empty()) {
            auto &cursor = stack.back();
            const size_t node = cursor.node;
            const auto &inputs = dependencies.inputs[node];
            if (cursor.input < inputs.size()) {
                const size_t input = inputs[cursor.input++];
                if (input >= count) {
                    result.failed[node] = true;
                } else if (state[input] == 0) {
                    state[input] = 1;
                    stack.push_back({input, 0});
                } else if (state[input] == 1) {
                    std::vector<size_t> cycle;
                    const auto begin = std::find_if(stack.begin(), stack.end(), [input](const Cursor &value) {
                        return value.node == input;
                    });
                    for (auto entry = begin; entry != stack.end(); ++entry) {
                        result.failed[entry->node] = true;
                        cycle.push_back(entry->node);
                    }
                    cycle.push_back(input);
                    result.cycles.push_back(std::move(cycle));
                }
            } else {
                state[node] = 2;
                stack.pop_back();
                // Cycle failures may reach completed nodes through cross edges. Propagation
                // below uses reverse dependencies after all cycles have been identified.
                result.executionOrder.push_back(node);
            }
        }
    }
    std::vector<std::vector<size_t>> consumers(count);
    std::vector<size_t> failures;
    for (size_t node = 0; node < count; ++node) {
        if (result.failed[node]) {
            failures.push_back(node);
        }
        for (size_t input : dependencies.inputs[node]) {
            if (input < count) {
                consumers[input].push_back(node);
            }
        }
    }
    for (size_t index = 0; index < failures.size(); ++index) {
        for (size_t consumer : consumers[failures[index]]) {
            if (!result.failed[consumer]) {
                result.failed[consumer] = true;
                failures.push_back(consumer);
            }
        }
    }
    std::erase_if(result.executionOrder, [&](size_t node) { return result.failed[node]; });
    return result;
}

} // namespace ipr::rendering
