//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "IPRLayerContent.h"
#import "IPRLayerOutput.h"
NS_ASSUME_NONNULL_BEGIN
NS_SWIFT_NAME(LayerOutputContent)
@interface IPRLayerOutputContent : NSObject <IPRLayerContent>
- (instancetype)init NS_UNAVAILABLE;
- (instancetype)initWithOutput:(IPRLayerOutput *)output NS_SWIFT_NAME(init(output:));
@property (nonatomic, readonly, strong) IPRLayerOutput *output;
@end
NS_ASSUME_NONNULL_END
