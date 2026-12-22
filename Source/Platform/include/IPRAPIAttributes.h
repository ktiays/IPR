//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

// Import annotations for the Apple API. Shared engine declarations do not include this header.
#if defined(__has_attribute)
    #if __has_attribute(enum_extensibility)
        #define IPR_OPEN_ENUM __attribute__((enum_extensibility(open)))
    #endif
    #if __has_attribute(swift_name)
        #define IPR_SWIFT_NAME(name) __attribute__((swift_name(#name)))
    #endif
#endif
#ifndef IPR_SWIFT_NAME
    #define IPR_SWIFT_NAME(name)
#endif

#ifndef IPR_OPEN_ENUM
    #define IPR_OPEN_ENUM
#endif
