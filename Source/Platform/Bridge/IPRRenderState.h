//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

enum IPRRenderState : unsigned long {
    IPRRenderStateReady,
    IPRRenderStateEmpty,
    IPRRenderStateFailed,
};

/// Internal preparation status, separate from the meaning of a successfully generated field.
@protocol IPRContentPreparation <NSObject>
@property (nonatomic, readonly) IPRRenderState ipr_preparationState;
@end

#ifdef __cplusplus
#include "Rendering/RenderState.h"
static_assert(static_cast<unsigned>(ipr::RenderState::Ready) == IPRRenderStateReady);
static_assert(static_cast<unsigned>(ipr::RenderState::Empty) == IPRRenderStateEmpty);
static_assert(static_cast<unsigned>(ipr::RenderState::Failed) == IPRRenderStateFailed);
#endif
