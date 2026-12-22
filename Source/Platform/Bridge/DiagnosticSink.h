//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

namespace ipr::bridge {

/// Routes engine diagnostics to the unified logging system (subsystem `me.ktiays.IPR`, one
/// category per diagnostic category). Idempotent; the Objective-C entry points call it.
void installSystemLogSink();

} // namespace ipr::bridge
