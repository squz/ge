#!/usr/bin/env bash
# tools/ios-export.sh — the one place an iOS archive is exported (🎯T252).
#
# `xcodebuild -exportArchive` is where an archive becomes something Apple
# receives: with `destination upload` in the options plist it goes straight to
# App Store Connect. A game's lane that calls xcodebuild for that directly can
# ship the dev app (APP_ID.dev) with nothing reading the id first. Every export
# goes through here instead:
#
#   1. the archive's id is read back and must be exactly APP_ID (the store app)
#   2. xcodebuild -exportArchive runs
#   3. any .ipa it wrote is read back and must be exactly APP_ID
#
# `tools/check_ios_upload_paths.py` fails a repo that exports or uploads
# anywhere else.
#
# Usage: ios-export.sh --app-id APP_ID --archive X.xcarchive --export-path DIR \
#                      --options OPTIONS.plist [-- EXTRA XCODEBUILD ARGS]
#
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
app_id="" archive="" export_path="" options=""
while [ $# -gt 0 ]; do
    case "$1" in
        --app-id)      app_id="${2:?}"; shift 2 ;;
        --archive)     archive="${2:?}"; shift 2 ;;
        --export-path) export_path="${2:?}"; shift 2 ;;
        --options)     options="${2:?}"; shift 2 ;;
        --)            shift; break ;;
        *) echo "ios-export: unknown argument: $1" >&2; exit 2 ;;
    esac
done
if [ -z "${app_id}" ] || [ -z "${archive}" ] || [ -z "${export_path}" ] || [ -z "${options}" ]; then
    echo "usage: ios-export.sh --app-id APP_ID --archive X.xcarchive --export-path DIR --options PLIST" >&2
    exit 2
fi

python3 "${here}/check_app_identity.py" --lane store --app-id "${app_id}" ios-xcarchive "${archive}"

# Xcode's export shells out to rsync by bare name; Homebrew's rsync breaks it.
# GE_XCODEBUILD is for the oracle (tools/test_ios_export.py), which fakes it.
PATH=/usr/bin:/bin:/usr/sbin:/sbin "${GE_XCODEBUILD:-/usr/bin/xcodebuild}" -exportArchive \
    -archivePath "${archive}" -exportPath "${export_path}" \
    -exportOptionsPlist "${options}" -allowProvisioningUpdates ${1+"$@"}

# `destination upload` leaves no ipa behind; `destination export` does.
for ipa in "${export_path}"/*.ipa; do
    [ -f "${ipa}" ] || continue
    python3 "${here}/check_app_identity.py" --lane store --app-id "${app_id}" ios-ipa "${ipa}"
done
