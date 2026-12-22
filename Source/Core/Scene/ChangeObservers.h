//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

namespace ipr {

// Owner-keyed callbacks. Used on the scene's owning thread. Delivery visits the entries present
// when it starts; an entry removed during delivery is skipped, and an entry added during delivery
// is first delivered next time. Entries are compacted only when no delivery is in progress, so
// observers may add or remove observers from inside a callback. Observers do not own their
// subscriber.
template<typename... Arguments>
class ChangeObservers {
public:
    void set(const void *owner, std::function<void(Arguments...)> callback) {
        remove(owner);
        if (callback) {
            entries_.push_back(std::make_shared<Entry>(Entry{owner, std::move(callback), true}));
            ++activeCount_;
        }
    }
    void remove(const void *owner) {
        for (auto &entry : entries_) {
            if (entry->owner == owner && entry->active) {
                entry->active = false;
                --activeCount_;
            }
        }
        compactIfIdle();
    }
    bool empty() const { return activeCount_ == 0; }
    void notify(Arguments... arguments) const {
        if (activeCount_ == 0) {
            return;
        }
        ++notifying_;
        const size_t count = entries_.size();
        for (size_t index = 0; index < count; ++index) {
            // Hold the entry: a callback may reallocate the vector by adding observers.
            const std::shared_ptr<Entry> entry = entries_[index];
            if (entry->active) {
                entry->callback(arguments...);
            }
        }
        --notifying_;
        compactIfIdle();
    }
private:
    struct Entry {
        const void *owner;
        std::function<void(Arguments...)> callback;
        bool active;
    };
    void compactIfIdle() const {
        if (notifying_ == 0 && activeCount_ != entries_.size()) {
            std::erase_if(entries_, [](const auto &entry) { return !entry->active; });
        }
    }
    mutable std::vector<std::shared_ptr<Entry>> entries_;
    mutable unsigned notifying_ = 0;
    size_t activeCount_ = 0;
};

} // namespace ipr
