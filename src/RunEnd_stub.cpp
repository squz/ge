// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Every platform but iOS: the process already ends when the app's main
// returns. iOS uses RunEnd_ios.mm.

#include "RunEnd.h"

namespace ge::detail {

void noteRunStarted() {}

void endProcessAfterRun() {}

} // namespace ge::detail
