//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/AttachmentAccessLog.h"
#include <optional>

namespace ipr::rendering {

const char *attachmentReadName(AttachmentRead read) {
    switch (read) {
        case AttachmentRead::load:
            return "load";
        case AttachmentRead::sample:
            return "sample";
        case AttachmentRead::copy:
            return "copy";
        case AttachmentRead::present:
            return "present";
        case AttachmentRead::retain:
            return "retain";
    }
    return "read";
}

/// Presentation and retention read the texture after every encoder of the frame.
static bool outlivesEncoder(AttachmentRead read) {
    return read == AttachmentRead::present || read == AttachmentRead::retain;
}

/// A read inside the writing encoder is served from the tile; one after that encoder ended (a
/// compute kernel or a blit between passes) needs the stored contents.
static bool readsWithinEncoder(uint32_t writeEncoder, uint32_t readEncoder, bool afterEncoder, AttachmentRead read) {
    return writeEncoder == readEncoder && !afterEncoder && !outlivesEncoder(read);
}

void AttachmentAccessLog::beginEncoder() {
    ++encoders_;
    encoding_ = true;
}

void AttachmentAccessLog::endEncoder() {
    encoding_ = false;
}

uint32_t AttachmentAccessLog::resource(const void *texture) {
    return resources_.try_emplace(texture, static_cast<uint32_t>(resources_.size())).first->second;
}

void AttachmentAccessLog::recordAttachment(const void *texture, bool loads, AttachmentStore store, std::string reason) {
    if (!texture) {
        return;
    }
    events_.push_back({Kind::write, encoders_, resource(texture), loads, store, AttachmentRead::load, std::move(reason)});
}

void AttachmentAccessLog::recordRead(const void *texture, AttachmentRead read) {
    if (!texture) {
        return;
    }
    events_.push_back({Kind::read, encoders_, resource(texture), false, AttachmentStore::store, read, {}, !encoding_});
}

void AttachmentAccessLog::recordPartialWrite(const void *texture) {
    if (!texture) {
        return;
    }
    events_.push_back({Kind::partialWrite, encoders_, resource(texture), false, AttachmentStore::store, AttachmentRead::sample, {}});
}

std::vector<AttachmentAccessLog::Violation> AttachmentAccessLog::violations() const {
    struct Write {
        uint32_t encoder;
        AttachmentStore store;
    };
    std::vector<std::optional<Write>> last(resources_.size());
    std::vector<Violation> found;
    const auto check = [&](const Event &event, AttachmentRead read) {
        const auto &write = last[event.resource];
        if (!write || write->store == AttachmentStore::store ||
            readsWithinEncoder(write->encoder, event.encoder, event.afterEncoder, read)) {
            return;
        }
        found.push_back({write->encoder, event.encoder, event.resource, write->store, read});
    };
    for (const auto &event : events_) {
        switch (event.kind) {
            case Kind::write:
                if (event.loads) {
                    check(event, AttachmentRead::load);
                }
                last[event.resource] = Write{event.encoder, event.store};
                break;
            case Kind::read:
                check(event, event.read);
                break;
            case Kind::partialWrite:
                break;
        }
    }
    return found;
}

std::vector<AttachmentAccessLog::UnreadWrite> AttachmentAccessLog::unreadWrites() const {
    struct Pending {
        uint32_t encoder;
        const std::string *reason;
        bool read;
    };
    std::vector<std::optional<Pending>> pending(resources_.size());
    std::vector<UnreadWrite> found;
    const auto settle = [&](uint32_t resource) {
        auto &write = pending[resource];
        if (write && !write->read) {
            found.push_back({write->encoder, resource, *write->reason});
        }
        write.reset();
    };
    for (const auto &event : events_) {
        auto &write = pending[event.resource];
        switch (event.kind) {
            case Kind::write:
                if (event.loads && write) {
                    write->read = true;
                }
                if (!event.loads || (write && write->encoder != event.encoder)) {
                    settle(event.resource);
                }
                if (event.store == AttachmentStore::store) {
                    pending[event.resource] = Pending{event.encoder, &event.reason, false};
                }
                break;
            case Kind::read:
                if (write && !readsWithinEncoder(write->encoder, event.encoder, event.afterEncoder, event.read)) {
                    write->read = true;
                }
                break;
            case Kind::partialWrite:
                break;
        }
    }
    for (uint32_t resource = 0; resource < pending.size(); ++resource) {
        settle(resource);
    }
    return found;
}

void AttachmentAccessLog::clear() {
    resources_.clear();
    events_.clear();
    encoders_ = 0;
    encoding_ = false;
}

} // namespace ipr::rendering
