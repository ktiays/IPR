//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ipr::rendering {

/// How a pass leaves a color attachment when it ends.
enum class AttachmentStore : uint8_t {
    /// The contents are written back to the texture.
    store,
    /// The contents are undefined after the pass (`DontCare`).
    discard,
    /// The texture has no backing memory outside the pass.
    memoryless,
};

/// How a texture is read after it was written as an attachment.
enum class AttachmentRead : uint8_t {
    /// A later pass loads it as its own attachment.
    load,
    /// A shader samples or reads it (a composite, a filter, a projection, a compute kernel).
    sample,
    /// A blit copies from it (a backdrop capture, an output copy, a mip generation).
    copy,
    /// The drawable is presented.
    present,
    /// A cache or output keeps it for later frames (the raster cache, the backdrop result cache,
    /// the shadow coverage cache, a layer output).
    retain,
};

const char *attachmentReadName(AttachmentRead read);

/// The attachment writes and texture reads of one frame, in encoding order
/// (`IPR_ATTACHMENT_VERIFY=1`). Resources are compared by identity at texture granularity, so
/// every region of a texture is conservatively one resource: a read of any part of it after a
/// discarded write is a violation.
class AttachmentAccessLog {
public:
    struct Violation {
        /// The encoder that wrote the attachment and the one that read it, numbered from 1 in
        /// encoding order; a read between encoders belongs to the encoder before it.
        uint32_t writeEncoder = 0;
        uint32_t readEncoder = 0;
        uint32_t resource = 0;
        AttachmentStore store = AttachmentStore::discard;
        AttachmentRead read = AttachmentRead::sample;
    };

    struct UnreadWrite {
        uint32_t encoder = 0;
        uint32_t resource = 0;
        /// The reason of the writing encoder, as recorded by the caller.
        std::string reason;
    };

    /// Starts an encoder; later events belong to it.
    void beginEncoder();

    /// Ends the current encoder. A read before the next encoder begins still belongs to it but
    /// sees the stored contents of its attachments, as a kernel encoded between passes does.
    void endEncoder();

    /// The attachment of the current encoder: `loads` when its load action reads the previous
    /// contents. A write that does not load replaces the whole texture.
    void recordAttachment(const void *texture, bool loads, AttachmentStore store, std::string reason);

    /// A read of `texture` by the current encoder, or between encoders for `present` and
    /// `retain`.
    void recordRead(const void *texture, AttachmentRead read);

    /// A partial write by a blit or a kernel: it neither reads nor replaces what the texture held.
    void recordPartialWrite(const void *texture);

    /// Every read of a texture whose last full or partial attachment write before it did not
    /// store. A read within the writing encoder itself, before it ends, is not a violation for a
    /// memoryless attachment (it never leaves the tile) but is for a discarded one read by a later
    /// encoder or after the writing encoder ended.
    std::vector<Violation> violations() const;

    /// Stored attachment writes that nothing read before the texture was replaced or the frame
    /// ended: the candidates a narrower store action could serve.
    std::vector<UnreadWrite> unreadWrites() const;

    size_t encoderCount() const { return encoders_; }

    void clear();

private:
    enum class Kind : uint8_t { write, read, partialWrite };

    struct Event {
        Kind kind;
        uint32_t encoder;
        uint32_t resource;
        bool loads = false;
        AttachmentStore store = AttachmentStore::store;
        AttachmentRead read = AttachmentRead::sample;
        std::string reason;
        bool afterEncoder = false;
    };

    uint32_t resource(const void *texture);

    std::unordered_map<const void *, uint32_t> resources_;
    std::vector<Event> events_;
    uint32_t encoders_ = 0;
    bool encoding_ = false;
};

} // namespace ipr::rendering
