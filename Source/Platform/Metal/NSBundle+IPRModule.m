//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import "Metal/NSBundle+IPRModule.h"

@interface IPRBundleFinder : NSObject
@end

@implementation IPRBundleFinder
@end

@implementation NSBundle (IPRModule)

+ (NSBundle *)ipr_moduleBundle {
    // Obtain SwiftPM's generated bundle before entering our once block.
    #ifdef SWIFTPM_MODULE_BUNDLE
    NSBundle *packageBundle = SWIFTPM_MODULE_BUNDLE;
    #else
    NSBundle *packageBundle = nil;
    #endif
    static NSBundle *moduleBundle;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSMutableArray<NSBundle *> *candidates = [NSMutableArray array];
        #if IPR_DEBUG
        NSString *override = NSProcessInfo.processInfo.environment[@"PACKAGE_RESOURCE_BUNDLE_PATH"];
        if (!override) {
            override = NSProcessInfo.processInfo.environment[@"PACKAGE_RESOURCE_BUNDLE_URL"];
        }
        if (override) {
            NSBundle *bundle = [NSBundle bundleWithPath:override];
            if (bundle) {
                [candidates addObject:bundle];
            }
        }
        #endif
        if (packageBundle) {
            [candidates addObject:packageBundle];
        }
        NSBundle *frameworkBundle = [NSBundle bundleForClass:IPRBundleFinder.class];
        [candidates addObject:frameworkBundle];
        [candidates addObject:NSBundle.mainBundle];
        for (NSBundle *candidate in candidates) {
            if ([candidate URLForResource:@"default" withExtension:@"metallib"]) {
                moduleBundle = candidate;
                return;
            }
        }
        // Keep a non-null bundle: Metal reports a missing library to the existing error path.
        // Do not throw from dispatch_once or assume a SwiftPM bundle name in other builds.
        moduleBundle = frameworkBundle;
    });
    return moduleBundle;
}

@end
