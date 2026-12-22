//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/ResourceBudget.h"
#include <algorithm>
#include <cstdlib>
#include <vector>

namespace ipr::rendering {

const char *resourceCategoryName(ResourceCategory category) {
    switch (category) {
        case ResourceCategory::Atlas:
            return "atlas";
        case ResourceCategory::Pool:
            return "pool";
        case ResourceCategory::FrameTarget:
            return "frameTarget";
        case ResourceCategory::Raster:
            return "raster";
        case ResourceCategory::Backdrop:
            return "backdrop";
        case ResourceCategory::DecodedImages:
            return "decodedImages";
        case ResourceCategory::Retired:
            return "retired";
        case ResourceCategory::Shadow:
            return "shadow";
    }
    return "unknown";
}

void ResourceBudget::setEvict(ResourceCategory category, Evict evict) {
    evict_[static_cast<size_t>(category)] = std::move(evict);
}

void ResourceBudget::setReportedBytes(ResourceCategory category, uint64_t bytes) {
    reported_[static_cast<size_t>(category)] = bytes;
}

uint64_t ResourceBudget::bytes(ResourceCategory category) const {
    const size_t index = static_cast<size_t>(category);
    const uint64_t own = category == ResourceCategory::Retired ? retiredBytes_ : entryBytes_[index];
    return reported_[index] + own;
}

uint64_t ResourceBudget::residentBytes() const {
    uint64_t total = 0;
    for (size_t index = 0; index < resourceCategoryCount; ++index) {
        total += bytes(static_cast<ResourceCategory>(index));
    }
    return total;
}

double ResourceBudget::valuePerByte(const Entry &entry) const {
    const double age = static_cast<double>(frame_ - std::min(frame_, entry.lastUsedFrame));
    return entry.cost * static_cast<double>(1 + entry.reuses) /
           static_cast<double>(std::max<uint64_t>(entry.bytes, 1)) / (1 + age);
}

bool ResourceBudget::inFlight(const Entry &entry) const {
    return entry.lastSubmission > completedSubmission_;
}

void ResourceBudget::remove(std::unordered_map<EntryID, Entry>::iterator found, bool evicted) {
    const EntryID id = found->first;
    const Entry entry = found->second;
    entries_.erase(found);
    entryBytes_[static_cast<size_t>(entry.category)] -= entry.bytes;
    if (inFlight(entry)) {
        retiredBytes_ += entry.bytes;
        // Submissions complete in order: inserting in place keeps the queue sorted.
        const auto position = std::find_if(retired_.begin(), retired_.end(), [&](const Retired &other) {
            return other.submission > entry.lastSubmission;
        });
        retired_.insert(position, Retired{entry.lastSubmission, entry.bytes});
    }
    if (evicted) {
        statistics_.evictions += 1;
        statistics_.evictedBytes += entry.bytes;
        if (const auto &evict = evict_[static_cast<size_t>(entry.category)]) {
            evict(id);
        }
    }
}

ResourceBudget::EntryID ResourceBudget::admit(ResourceCategory category, uint64_t bytes, double cost) {
    if (totalBytes_ && bytes > totalBytes_) {
        statistics_.rejections += 1;
        return 0;
    }
    const uint64_t resident = residentBytes();
    if (totalBytes_ && resident + bytes > totalBytes_) {
        const uint64_t needed = resident + bytes - totalBytes_;
        const double value = cost / static_cast<double>(std::max<uint64_t>(bytes, 1));
        std::vector<std::pair<uint64_t, EntryID>> candidates;
        uint64_t reclaimable = 0;
        for (const auto &[id, entry] : entries_) {
            if (entry.lastUsedFrame == frame_ || inFlight(entry) || valuePerByte(entry) >= value) {
                continue;
            }
            candidates.push_back({entry.lastUsedFrame, id});
            reclaimable += entry.bytes;
        }
        if (reclaimable < needed) {
            statistics_.rejections += 1;
            return 0;
        }
        std::sort(candidates.begin(), candidates.end());
        uint64_t freed = 0;
        for (const auto &[lastUsed, id] : candidates) {
            if (freed >= needed) {
                break;
            }
            const auto found = entries_.find(id);
            freed += found->second.bytes;
            remove(found, true);
        }
    }
    const EntryID id = nextID_++;
    entries_.emplace(id, Entry{category, bytes, cost, 0, frame_, 0});
    entryBytes_[static_cast<size_t>(category)] += bytes;
    statistics_.admissions += 1;
    return id;
}

void ResourceBudget::use(EntryID id) {
    const auto found = entries_.find(id);
    if (found == entries_.end() || found->second.lastUsedFrame == frame_) {
        return;
    }
    found->second.lastUsedFrame = frame_;
    found->second.reuses += 1;
}

void ResourceBudget::release(EntryID id) {
    const auto found = entries_.find(id);
    if (found != entries_.end()) {
        remove(found, false);
    }
}

void ResourceBudget::endFrame(uint64_t submission) {
    if (submission) {
        for (auto &[id, entry] : entries_) {
            if (entry.lastUsedFrame == frame_) {
                entry.lastSubmission = std::max(entry.lastSubmission, submission);
            }
        }
    }
    if (totalBytes_) {
        // Entries in flight retire rather than free, but they free once their submission
        // completes; the projection counts them as gone so the loop evicts only what it must.
        uint64_t projected = residentBytes();
        if (projected > totalBytes_) {
            std::vector<std::pair<uint64_t, EntryID>> candidates;
            for (const auto &[id, entry] : entries_) {
                if (entry.lastUsedFrame != frame_) {
                    candidates.push_back({entry.lastUsedFrame, id});
                }
            }
            std::sort(candidates.begin(), candidates.end());
            for (const auto &[lastUsed, id] : candidates) {
                if (projected <= totalBytes_) {
                    break;
                }
                const auto found = entries_.find(id);
                projected -= found->second.bytes;
                remove(found, true);
            }
        }
    }
    frame_ += 1;
}

void ResourceBudget::completeSubmission(uint64_t submission) {
    completedSubmission_ = std::max(completedSubmission_, submission);
    while (!retired_.empty() && retired_.front().submission <= completedSubmission_) {
        retiredBytes_ -= retired_.front().bytes;
        retired_.pop_front();
    }
}

void ResourceBudget::evictAll() {
    while (!entries_.empty()) {
        remove(entries_.begin(), true);
    }
}

uint64_t defaultResourceBudgetBytes(uint64_t physicalMemory) {
    if (const char *override = std::getenv("IPR_RESOURCE_BUDGET_MB")) {
        return static_cast<uint64_t>(std::max(0.0, std::atof(override)) * 1e6);
    }
    constexpr uint64_t megabyte = 1024 * 1024;
    return std::clamp<uint64_t>(physicalMemory / 16, 256 * megabyte, 1024 * megabyte);
}

} // namespace ipr::rendering
