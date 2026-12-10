// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-private log helpers for unit tests (🎯T207). NOT a public header.
#pragma once

#ifndef NDEBUG
#include <spdlog/sinks/base_sink.h>

namespace ge::log::detail {

// The production app-channel structured-log sink (log.cpp AppChannelLogSink),
// unattached to any logger. Debug builds only, like the sink itself.
spdlog::sink_ptr makeAppChannelLogSinkForTest();

}  // namespace ge::log::detail
#endif  // NDEBUG
