//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/AttachmentAccessLog.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;

static const int textures[4] = {};
static const void *const a = &textures[0];
static const void *const b = &textures[1];
static const void *const drawable = &textures[2];

static void storedAttachmentsNeverViolate() {
    AttachmentAccessLog log;
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::store, "filter");
    log.beginEncoder();
    log.recordAttachment(b, false, AttachmentStore::store, "composite");
    log.recordRead(a, AttachmentRead::sample);
    log.beginEncoder();
    log.recordAttachment(b, true, AttachmentStore::store, "composite");
    log.recordRead(b, AttachmentRead::present);
    require(log.violations().empty(), "stored attachments may be read by any later encoder");
    require(log.unreadWrites().empty(), "a sampled, reloaded and presented chain has no unread write");
}

static void discardedAttachmentReadLater() {
    AttachmentAccessLog log;
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::discard, "filter");
    log.beginEncoder();
    log.recordAttachment(b, false, AttachmentStore::store, "composite");
    log.recordRead(a, AttachmentRead::sample);
    const auto found = log.violations();
    require(found.size() == 1 && found[0].writeEncoder == 1 && found[0].readEncoder == 2 &&
        found[0].read == AttachmentRead::sample && found[0].store == AttachmentStore::discard,
        "a sample of a discarded attachment is reported");

    log.beginEncoder();
    log.recordAttachment(a, true, AttachmentStore::store, "composite");
    require(log.violations().size() == 2 && log.violations()[1].read == AttachmentRead::load,
        "a load of a discarded attachment is reported");
}

static void replacementEndsTheDiscardedContents() {
    AttachmentAccessLog log;
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::discard, "filter");
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::store, "filter");
    log.beginEncoder();
    log.recordAttachment(b, false, AttachmentStore::store, "composite");
    log.recordRead(a, AttachmentRead::sample);
    require(log.violations().empty(), "a write that clears or overwrites replaces the discarded contents");
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::memoryless, "filter");
    log.recordRead(a, AttachmentRead::sample);
    require(log.violations().empty(), "a memoryless attachment may be read within its own pass");
    log.beginEncoder();
    log.recordPartialWrite(a);
    log.recordAttachment(b, true, AttachmentStore::store, "composite");
    log.recordRead(a, AttachmentRead::copy);
    require(log.violations().size() == 1, "a partial write does not define the rest of a memoryless texture");
}

static void unreadWritesAreCandidates() {
    AttachmentAccessLog log;
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::store, "filter");
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::store, "filter");
    log.beginEncoder();
    log.recordAttachment(drawable, false, AttachmentStore::store, "final");
    log.recordRead(a, AttachmentRead::sample);
    log.beginEncoder();
    log.recordAttachment(b, false, AttachmentStore::store, "atlasUpdate");
    log.recordRead(b, AttachmentRead::retain);
    const auto unread = log.unreadWrites();
    require(unread.size() == 2, "an overwritten write and an unpresented drawable are unread");
    require(unread[0].encoder == 1 && unread[0].reason == "filter", "the overwritten write is the first");
    require(unread[1].reason == "final", "the drawable was never presented");
    log.clear();
    require(log.encoderCount() == 0 && log.violations().empty() && log.unreadWrites().empty(), "clear resets the frame");
}

static void readAfterTheWritingEncoderEnded() {
    AttachmentAccessLog log;
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::store, "backdrop");
    log.endEncoder();
    log.recordRead(a, AttachmentRead::sample);
    require(log.unreadWrites().empty(), "a kernel encoded after the writing pass reads its stored contents");

    log.clear();
    log.beginEncoder();
    log.recordAttachment(a, false, AttachmentStore::memoryless, "backdrop");
    log.recordRead(a, AttachmentRead::sample);
    require(log.violations().empty(), "a memoryless attachment may be read before its pass ends");
    log.endEncoder();
    log.recordRead(a, AttachmentRead::sample);
    const auto found = log.violations();
    require(found.size() == 1 && found[0].writeEncoder == 1 && found[0].readEncoder == 1 &&
        found[0].store == AttachmentStore::memoryless,
        "a kernel reading a memoryless attachment after its pass ended is reported");
}

int main() {
    try {
        storedAttachmentsNeverViolate();
        discardedAttachmentReadLater();
        replacementEndsTheDiscardedContents();
        unreadWritesAreCandidates();
        readAfterTheWritingEncoderEnded();
        std::cout << "Attachment access log tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
