//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

namespace ipr::metal {

/// Whether execution objects created on the calling thread may read only frozen state: true on
/// a render thread (`RenderThread`), where the registries skip factories that do not declare
/// `frozenInput`.
bool requiresFrozenInput();

/// Sets `requiresFrozenInput` for the calling thread.
void setRequiresFrozenInput(bool required);

/// Reports registering a factory without frozen-input support while a render thread exists as
/// misuse: the objects it executes are not drawn there.
void checkFactoryRegistration(bool frozenInput, const char *registry);

/// Whether every factory registered with the filter, content and SDF source registries declares
/// frozen-input support: hosts select `ThreadingMode::RenderThread` only then.
bool registeredFactoriesAcceptFrozenInput();

} // namespace ipr::metal
