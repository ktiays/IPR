//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRSDFVisualizationEffect.h"
#import "Bridge/SDF/IPRSDFEffect+Private.h"

@implementation IPRSDFVisualizationEffect

- (instancetype)init {
    return [self _initWithCppEffect:ipr::SDFVisualizationEffect{}];
}

@end
