#!/usr/bin/env bash
# Oracle for 🎯T213: tool scripts that claim success must exit non-zero when
# the artifact they name is missing or could not be produced.
#
# Each case runs the real script against a fixture that makes it fail and
# asserts a non-zero status, then against a fixture that makes it succeed and
# asserts zero — a script that always exits 0 and one that always exits 1 both
# fail here. Covers wire-icons.py, ship/build.sh, ship/release.sh (alpha
# dry-run and first_ipa), patch-dawn.py, vkprobe/build-cli.sh --run (with a
# fake adb: no device is touched) and the static acceptance on
# sample/tiltbuggy/oracle/build.sh.
#
# TOOLS_UNDER_TEST overrides the directory holding the scripts (default:
# tools/ in this checkout); the mutation check points it at pre-fix copies.
#
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

GE_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TOOLS="${TOOLS_UNDER_TEST:-$GE_ROOT/tools}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

fails=0
fail() { echo "  ✗ $*" >&2; fails=$((fails + 1)); }
pass() { echo "  ✓ $*"; }

# expect_status <want: zero|nonzero> <label> <command...>
# Runs the command with output captured to $WORK/out; sets LAST_OUT.
expect_status() {
  local want="$1" label="$2" rc=0
  shift 2
  "$@" >"$WORK/out" 2>&1 || rc=$?
  LAST_OUT="$(cat "$WORK/out")"
  if [ "$want" = zero ] && [ "$rc" -eq 0 ]; then pass "$label (exit 0)"
  elif [ "$want" = nonzero ] && [ "$rc" -ne 0 ]; then pass "$label (exit $rc)"
  else fail "$label: wanted $want, got exit $rc"; echo "$LAST_OUT" | sed 's/^/      | /' >&2
  fi
}

# ── wire-icons.py ────────────────────────────────────────────────────────
echo "── wire-icons.py ──"
WI="$TOOLS/wire-icons.py"
mk_wired_fixture() {  # $1 = dir
  mkdir -p "$1/ios" "$1/android"
  printf '<?xml version="1.0"?>\n<plist>\n<dict>\n    <key>A</key>\n    <string>b</string>\n</dict>\n</plist>\n' >"$1/ios/Info.plist"
  printf 'cmake_minimum_required(VERSION 3.20)\nadd_executable(Game main.cpp)\n' >"$1/ios/CMakeLists.txt"
  printf '<manifest>\n<application android:label="x">\n</application>\n</manifest>\n' >"$1/android/AndroidManifest.xml"
}
wi() {  # $1 = dir, rest = extra args
  local d="$1"; shift
  python3 -I "$WI" --ios-info-plist "$d/ios/Info.plist" --ios-cmakelists "$d/ios/CMakeLists.txt" \
    --android-manifest "$d/android/AndroidManifest.xml" "$@"
}

d="$WORK/wi-good"; mk_wired_fixture "$d"
expect_status zero    "wire-icons patches a complete project" wi "$d"
grep -q CFBundleIconName "$d/ios/Info.plist" || fail "plist was not patched"
expect_status zero    "wire-icons is idempotent on a wired project" wi "$d"

d="$WORK/wi-nofiles"; mkdir -p "$d"
expect_status nonzero "wire-icons with no named file present" wi "$d"
d="$WORK/wi-noplist"; mk_wired_fixture "$d"; rm "$d/ios/Info.plist"
expect_status nonzero "wire-icons with Info.plist missing" wi "$d"
d="$WORK/wi-nocmake"; mk_wired_fixture "$d"; rm "$d/ios/CMakeLists.txt"
expect_status nonzero "wire-icons with CMakeLists missing" wi "$d"
d="$WORK/wi-nomanifest"; mk_wired_fixture "$d"; rm "$d/android/AndroidManifest.xml"
expect_status nonzero "wire-icons with AndroidManifest missing" wi "$d"
d="$WORK/wi-nodict"; mk_wired_fixture "$d"; printf '<plist></plist>\n' >"$d/ios/Info.plist"
expect_status nonzero "wire-icons with a plist that has no </dict>" wi "$d"
d="$WORK/wi-noexe"; mk_wired_fixture "$d"; printf '# no target\n' >"$d/ios/CMakeLists.txt"
expect_status nonzero "wire-icons with no add_executable()" wi "$d"
d="$WORK/wi-noapp"; mk_wired_fixture "$d"; printf '<manifest></manifest>\n' >"$d/android/AndroidManifest.xml"
expect_status nonzero "wire-icons with no <application>" wi "$d"
d="$WORK/wi-noios"; mk_wired_fixture "$d"; rm -r "$d/ios"
expect_status zero    "wire-icons --no-ios on an Android-only project" wi "$d" --no-ios

# ── patch-dawn.py ────────────────────────────────────────────────────────
echo "── patch-dawn.py ──"
PD="$TOOLS/patch-dawn.py"
# Fixture where every snippet is present: harvested from the script itself by
# recording what it asks patch() to replace, so it cannot drift from the script.
dawn_ok="$WORK/dawn-ok"
python3 -I - "$PD" "$dawn_ok" <<'PY'
import importlib.util, pathlib, sys
spec = importlib.util.spec_from_file_location("pd", sys.argv[1])
pd = importlib.util.module_from_spec(spec); spec.loader.exec_module(pd)
calls = []
pd.patch = lambda path, old, new, *, label=None: calls.append((path, old)) or True
sys.argv = ["patch-dawn.py", sys.argv[2]]
pd.main()
by_file = {}
for path, old in calls:
    by_file.setdefault(path, []).append(old)
for path, olds in by_file.items():
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(olds) + "\n")
PY
expect_status zero    "patch-dawn on a tree with every snippet" python3 -I "$PD" "$dawn_ok"
case "$LAST_OUT" in *"Dawn patches applied."*) pass "success line printed on success" ;; *) fail "no success line on success" ;; esac
expect_status zero    "patch-dawn re-run on an already-patched tree" python3 -I "$PD" "$dawn_ok"

dawn_bad="$WORK/dawn-bad"
cp -R "$dawn_ok" "$dawn_bad"
: >"$dawn_bad/src/dawn/native/vulkan/SwapChainVk.cpp"   # one snippet absent
expect_status nonzero "patch-dawn with one snippet absent" python3 -I "$PD" "$dawn_bad"
case "$LAST_OUT" in *"Dawn patches applied."*) fail "printed the success line despite an absent snippet" ;; *) pass "no success line when a snippet is absent" ;; esac
expect_status nonzero "patch-dawn on an empty tree" python3 -I "$PD" "$WORK/dawn-missing"

# ── ship scripts, against a throwaway repo and a stub `bundle` ───────────
echo "── tools/ship ──"
repo="$WORK/shiprepo"
mkdir -p "$repo/tools/ship"
cp "$TOOLS"/ship/*.sh "$repo/tools/ship/"
git -C "$repo" init -q
git -C "$repo" -c user.name=t -c user.email=t@t add -A
git -C "$repo" -c user.name=t -c user.email=t@t commit -q -m init
git -C "$repo" tag v0.0.1
# `bundle exec fastlane build_ipa …` writes an .ipa into $SHIP_OUTPUT_DIR only
# when STUB_WRITE_IPA=1; either way it exits 0, as fastlane did in the defect.
# An exported function, not a PATH stub: build.sh puts /usr/bin first on PATH,
# where the real system `bundle` would win and fail for an unrelated reason.
bundle() {
  if [ "${STUB_WRITE_IPA:-0}" = 1 ] && [ -n "${SHIP_OUTPUT_DIR:-}" ]; then
    mkdir -p "$SHIP_OUTPUT_DIR"; : >"$SHIP_OUTPUT_DIR/App.ipa"
  fi
  return 0
}
export -f bundle
ship_env() {
  env SHIP_SCHEME=S APP_STORE_CONNECT_API_KEY_KEY_ID=k \
    APP_STORE_CONNECT_API_KEY_ISSUER_ID=i APP_STORE_CONNECT_API_KEY_KEY_PATH=p MATCH_PASSWORD=m "$@"
}

rm -rf "$repo/build"
expect_status nonzero "ship/build.sh when fastlane returns 0 but writes no .ipa" \
  ship_env STUB_WRITE_IPA=0 "$repo/tools/ship/build.sh" --tag v0.0.1 --lane alpha --keep-worktree
# Must fail because of the missing .ipa, not for some unrelated reason.
case "$LAST_OUT" in *"no .ipa is in"*) pass "build.sh named the missing .ipa" ;; *) fail "build.sh failed, but not for the missing .ipa"; echo "$LAST_OUT" | sed 's/^/      | /' >&2 ;; esac
rm -rf "$repo/build"; git -C "$repo" worktree prune
expect_status zero    "ship/build.sh when an .ipa is written" \
  ship_env STUB_WRITE_IPA=1 "$repo/tools/ship/build.sh" --tag v0.0.1 --lane alpha
rm -rf "$repo/build"; git -C "$repo" worktree prune

expect_status nonzero "ship/release.sh alpha SHIP_DRY_RUN=1 with no .ipa" \
  ship_env SHIP_DRY_RUN=1 STUB_WRITE_IPA=0 "$repo/tools/ship/release.sh" --lane alpha
case "$LAST_OUT" in *"built but NOT uploaded"*|*" built ("*) fail "dry run claimed a build that produced no .ipa" ;; *) pass "dry run does not claim a build" ;; esac
case "$LAST_OUT" in *"no .ipa in"*) pass "release.sh named the missing .ipa" ;; *) fail "release.sh failed, but not for the missing .ipa"; echo "$LAST_OUT" | sed 's/^/      | /' >&2 ;; esac
rm -rf "$repo/build"
expect_status zero    "ship/release.sh alpha SHIP_DRY_RUN=1 with an .ipa" \
  ship_env SHIP_DRY_RUN=1 STUB_WRITE_IPA=1 "$repo/tools/ship/release.sh" --lane alpha
rm -rf "$repo/build"

# first_ipa, extracted from release.sh so the function under test is the shipped one.
eval "$(sed -n '/^first_ipa() {/,/^}/p' "$TOOLS/ship/release.sh")"
mkdir -p "$WORK/ipa-empty" "$WORK/ipa-has"; : >"$WORK/ipa-has/X.ipa"
if first_ipa "$WORK/ipa-empty" >/dev/null 2>&1; then fail "first_ipa returned 0 for a directory with no .ipa"
else pass "first_ipa returns non-zero when no ipa matches"; fi
if [ "$(first_ipa "$WORK/ipa-has" 2>/dev/null)" = "$WORK/ipa-has/X.ipa" ]; then pass "first_ipa prints the ipa path"
else fail "first_ipa did not print the ipa path"; fi

# ── vkprobe/build-cli.sh --run, with a fake adb ──────────────────────────
echo "── vkprobe/build-cli.sh --run ──"
if ! { source "$TOOLS/android-ndk.sh"; ge_android_ndk_dir "${GE_ANDROID_NDK_MAJOR:-27}" >/dev/null 2>&1; }; then
  fail "no Android NDK r${GE_ANDROID_NDK_MAJOR:-27}: the vkprobe cases cannot run (not counted as passed)"
else
  mkdir -p "$WORK/adbbin"
  cat >"$WORK/adbbin/adb" <<'ADB'
#!/usr/bin/env bash
# Fake adb. FAKE_ADB_DEVICES: space-separated serials. FAKE_ADB_RC: what the
# probe "exits" with; "none" prints no status marker (adb died mid-run).
case "$*" in
  devices) echo "List of devices attached"; for s in $FAKE_ADB_DEVICES; do printf '%s\tdevice\n' "$s"; done ;;
  *"getprop ro.product.model"*) echo "FakePhone" ;;
  *" push "*) ;;
  *"chmod 755"*) ;;
  *"ge-vkprobe; echo"*)
    echo "fake probe output"
    [ "$FAKE_ADB_RC" = none ] || echo "ge-vkprobe-exit=$FAKE_ADB_RC" ;;
  *) echo "fake adb: unexpected: $*" >&2; exit 99 ;;
esac
ADB
  chmod +x "$WORK/adbbin/adb"
  vk() { env PATH="$WORK/adbbin:$PATH" "$@" "$TOOLS/vkprobe/build-cli.sh" --run; }
  expect_status zero    "vkprobe --run, probe accepts (exit 0)"  vk FAKE_ADB_DEVICES="dev1" FAKE_ADB_RC=0
  expect_status zero    "vkprobe --run, probe rejects (exit 1 stays success)" vk FAKE_ADB_DEVICES="dev1" FAKE_ADB_RC=1
  expect_status nonzero "vkprobe --run, probe exits 2"            vk FAKE_ADB_DEVICES="dev1" FAKE_ADB_RC=2
  expect_status nonzero "vkprobe --run, probe killed by SIGSEGV (139)" vk FAKE_ADB_DEVICES="dev1" FAKE_ADB_RC=139
  expect_status nonzero "vkprobe --run, no exit status came back" vk FAKE_ADB_DEVICES="dev1" FAKE_ADB_RC=none
  expect_status nonzero "vkprobe --run, no device connected"      vk FAKE_ADB_DEVICES="" FAKE_ADB_RC=0
  expect_status nonzero "vkprobe --run, one of two devices fails" vk FAKE_ADB_DEVICES="dev1 dev2" FAKE_ADB_RC=139
fi

# ── tiltbuggy physics oracle: static acceptance ──────────────────────────
echo "── sample/tiltbuggy/oracle ──"
ob="$GE_ROOT/sample/tiltbuggy/oracle/build.sh"
if grep -n '|| true' "$ob" >/dev/null; then fail "oracle/build.sh still contains '|| true'"; else pass "oracle/build.sh has no '|| true'"; fi
if grep -n '/Users/marcelo/work/github.com/squz/ge' "$ob" >/dev/null; then fail "oracle/build.sh hardcodes another checkout"; else pass "oracle/build.sh hardcodes no checkout path"; fi
grep -q 'kMaxOneSpinShare30f' "$GE_ROOT/sample/tiltbuggy/oracle/limits.h" || fail "limits.h lacks kMaxOneSpinShare30f"
if grep -nE 'fopen|ofstream' "$GE_ROOT/sample/tiltbuggy/oracle/harness.cpp" >/dev/null; then fail "harness opens files for writing (it must not write limits.h)"; else pass "harness writes no files"; fi

echo
if [ "$fails" -ne 0 ]; then echo "test-tool-scripts: $fails failure(s)" >&2; exit 1; fi
echo "test-tool-scripts: all passed"
