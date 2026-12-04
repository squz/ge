// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Server-build redirect of SDL's device-facing calls to the glass
// (🎯T219.5). Module.mk force-includes this header (`-include`) into every
// C++ / Objective-C++ translation unit of a server build — engine and app
// alike — so a game that calls SDL directly behaves the same as one that
// calls ge::openURL / ge::clipboard:
//
//   SDL_OpenURL(url)          → ge::openURL(url): opens on the glass
//   SDL_SetClipboardText(t)   → ge::clipboard::setText(t): the glass clipboard
//   SDL_GetClipboardText()    → the server-side mirror (see below)
//   SDL_HasClipboardText()    → whether the mirror holds text
//
// Why a compile-time rename: SDL is linked statically with its dynamic-API
// layer, whose single object defines every public SDL symbol, so a link-time
// override collides with it; and the Cocoa paths underneath (LaunchServices,
// NSPasteboard) can only be intercepted by patching system frameworks at
// runtime. A rename at the call site is explicit, auditable, and keeps the
// Mac's browser and clipboard out of reach of every compiled call.
//
// Synchronous reads cannot cross the wire. SDL_GetClipboardText in a server
// build returns the last text this session put on the glass clipboard or
// read back from it with ge::clipboard::getText — never the Mac's
// clipboard. Code that needs the glass's current clipboard must use the
// asynchronous ge::clipboard::getText.
//
// Direct builds never see this header; it is inert without GE_SERVER_BUILD.
#pragma once

#ifdef GE_SERVER_BUILD

// Declare SDL's real prototypes first, under their real names; the include
// guards keep later includes from re-declaring them under the new names.
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_misc.h>

#ifdef __cplusplus
extern "C" {
#endif
bool ge_server_SDL_OpenURL(const char* url);
bool ge_server_SDL_SetClipboardText(const char* text);
char* ge_server_SDL_GetClipboardText(void);
bool ge_server_SDL_HasClipboardText(void);
#ifdef __cplusplus
}
#endif

#define SDL_OpenURL ge_server_SDL_OpenURL
#define SDL_SetClipboardText ge_server_SDL_SetClipboardText
#define SDL_GetClipboardText ge_server_SDL_GetClipboardText
#define SDL_HasClipboardText ge_server_SDL_HasClipboardText

#endif // GE_SERVER_BUILD
