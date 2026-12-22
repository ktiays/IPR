//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#include "Metal/RenderContext.h"

using ipr::rendering::AttachmentAccessLog;
using ipr::rendering::AttachmentRead;
using ipr::rendering::AttachmentStore;

@interface IPRAttachmentAccessTests : XCTestCase
@end

@implementation IPRAttachmentAccessTests

- (id<MTLTexture>)targetWithDevice:(id<MTLDevice>)device {
    MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                          width:8
                                                                                         height:8
                                                                                      mipmapped:NO];
    descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    descriptor.storageMode = MTLStorageModePrivate;
    return [device newTextureWithDescriptor:descriptor];
}

- (void)encodeClearOf:(id<MTLTexture>)texture
                store:(MTLStoreAction)store
              samples:(id<MTLTexture>)sampled
        commandBuffer:(id<MTLCommandBuffer>)commandBuffer {
    MTLRenderPassDescriptor *pass = ipr::metal::makeRenderPassDescriptor(nullptr);
    pass.colorAttachments[0].texture = texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = store;
    ipr::metal::RenderPassTask task = ipr::metal::beginRenderPass(commandBuffer, pass, nullptr);
    if (sampled) {
        task.draw({sampled}, [sampled](id<MTLRenderCommandEncoder> encoder, const ipr::metal::TaskPlacement &) {
            [encoder setFragmentTexture:sampled atIndex:0];
        });
    }
    task.end();
}

// The recording encoder sees texture arguments bound on a wrapped encoder, so a discarded
// attachment read by a later pass is reported, and a stored one never is.
- (void)testRecordingEncoderReportsReadsOfDiscardedAttachments {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLTexture> first = [self targetWithDevice:device];
    id<MTLTexture> second = [self targetWithDevice:device];
    for (const MTLStoreAction store : {MTLStoreActionStore, MTLStoreActionDontCare}) {
        AttachmentAccessLog log;
        id<MTLCommandBuffer> commandBuffer = [queue commandBuffer];
        {
            const ipr::metal::AttachmentAccessScope scope(&log);
            [self encodeClearOf:first store:store samples:nil commandBuffer:commandBuffer];
            [self encodeClearOf:second store:MTLStoreActionStore samples:first commandBuffer:commandBuffer];
            ipr::metal::recordTextureRead(second, AttachmentRead::present);
        }
        [commandBuffer commit];
        [commandBuffer waitUntilCompleted];
        XCTAssertEqual(log.encoderCount(), 2u);
        const auto violations = log.violations();
        if (store == MTLStoreActionStore) {
            XCTAssertTrue(violations.empty());
            XCTAssertTrue(log.unreadWrites().empty());
        } else {
            XCTAssertEqual(violations.size(), 1u);
            if (!violations.empty()) {
                XCTAssertEqual(violations[0].writeEncoder, 1u);
                XCTAssertEqual(violations[0].readEncoder, 2u);
                XCTAssertEqual(violations[0].store, AttachmentStore::discard);
                XCTAssertEqual(violations[0].read, AttachmentRead::sample);
            }
        }
    }
}

// Outside a scope nothing is recorded and encoders are not wrapped.
- (void)testEncodersOutsideAScopeAreNotRecorded {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLTexture> target = [self targetWithDevice:device];
    id<MTLCommandBuffer> commandBuffer = [queue commandBuffer];
    MTLRenderPassDescriptor *pass = ipr::metal::makeRenderPassDescriptor(nullptr);
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    ipr::metal::RenderPassTask task = ipr::metal::beginRenderPass(commandBuffer, pass, nullptr);
    XCTAssertFalse([(id)task.immediateEncoder() isProxy]);
    task.end();
    [commandBuffer commit];
    [commandBuffer waitUntilCompleted];
}

@end
