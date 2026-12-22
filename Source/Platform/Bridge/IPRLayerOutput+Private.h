//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "include/IPRLayerOutput.h"
#import "include/IPRLayerOutputContent.h"
#include "Scene/LayerOutput.h"
@interface IPRLayerOutput ()
- (instancetype)_initWithCppOutput:(std::shared_ptr<ipr::LayerOutput>)output;
- (std::shared_ptr<ipr::LayerOutput>)_cppOutput;
@end
@interface IPRLayerOutputContent ()
- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::LayerContent>)content;
- (std::shared_ptr<ipr::LayerContent>)_cppContent;
@end
