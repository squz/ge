// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// No-op orientation stub for platforms where SDL_HINT_ORIENTATIONS suffices
// (Android) or orientation lock is not applicable (desktop).

#include "player_orientation.h"

void playerForceOrientation(uint8_t) {}

void playerReleaseOrientation(void) {}

const char* playerPlistOrientationHint(void) { return nullptr; }

int playerGetPhysicalOrientation() { return 3; } // SDL_ORIENTATION_PORTRAIT

int playerGetInterfaceOrientation() { return 0; } // SDL_ORIENTATION_UNKNOWN: ask SDL

int playerContentRotationCwDegrees() { return 0; }

void playerApplyLandscapeOnPortraitChassis(void*, int, int) {}
