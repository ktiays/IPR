//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface NSBundle (IPRModule)

/// Returns the resource bundle associated with the IPR module.
@property (class, nonatomic, readonly) NSBundle *ipr_moduleBundle;

@end

NS_ASSUME_NONNULL_END
