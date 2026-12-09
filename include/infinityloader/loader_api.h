// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// loader_api.h - the loader-internal accessor for the C ABI service table.
//
// Clients never include this header: they receive the table through il_host_info::api
// (see loader.h). It exists so that loader.cpp (which builds the il_host_info) and
// loader_api.cpp (which implements the table) stay separate and individually testable.
#pragma once

#include "infinityloader/loader.h"

namespace il {

/// The process-wide service table handed to every module. Constant data with static storage
/// duration: safe to use from constructors that run before ours (no initialisation-order issue).
const il_api* host_api() noexcept;

}  // namespace il
