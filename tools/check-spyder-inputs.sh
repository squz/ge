#!/bin/sh
# ge/android's dial-in inputs, checked before the cook: minutes go by before
# Gradle would see them, and it cannot see an address that is only blank.
# Reads ge_dev_spyder_dial and ge_dev_spyder_key from the environment, never
# the command line, and prints neither (tools/check_recipe_echo.py).
# $1: non-empty when the caller gave GE_SPYDER_DIAL.
dial=${ge_dev_spyder_dial-}
key=${ge_dev_spyder_key-}

fail() {
    printf 'ge/android: %s\n' "$1" >&2
    shift
    for line; do printf '  %s\n' "$line" >&2; done
    exit 1
}
trim() {
    t=${1#"${1%%[![:space:]]*}"}
    printf '%s' "${t%"${t##*[![:space:]]}"}"
}

if [ -z "$dial" ]; then
    # Only an explicit, empty GE_SPYDER_DIAL= builds without one.
    [ -n "${1-}" ] && exit 0
    fail "no spyder address for this dev build ('spyder dial-in-address' gave none)." \
        "Without one the game has no app channel: no microphone, no spoken commands, no self-update." \
        "spyder asks the tailscale command, which cannot run inside an agent's write guard." \
        "Pass it: GE_SPYDER_DIAL=<this Mac's tailnet name>:3033 make ...  (never commit the name)." \
        "To build without one on purpose: GE_SPYDER_DIAL= make ..."
fi

# What Gradle bakes (trimmed) and the app can dial (appchannel's parseTarget).
dial=$(trim "$dial")
host=${dial%:*}
port=${dial##*:}
good=yes
case $dial in *:*) ;; *) good= ;; esac
case $host in ''|*[!A-Za-z0-9.-]*) good= ;; esac
case $port in ''|*[!0-9]*|??????*) good= ;; esac
if [ -z "$good" ] || [ "$port" -lt 1 ] || [ "$port" -gt 65535 ]; then
    fail "GE_SPYDER_DIAL must be host:port, with a port of 1-65535." \
        "To build without an address on purpose, make it empty: GE_SPYDER_DIAL= make ..."
fi

key=$(trim "$key")
case $key in *[!0-9a-f]*) key= ;; esac
[ ${#key} -eq 64 ] || fail "this build dials spyder and has no key to check it by: 64 hex digits." \
    "'spyder app-channel-key' prints it (an older spyder has no such command: update spyder)," \
    "or set GE_SPYDER_KEY. An empty GE_SPYDER_DIAL= builds without dial-in."
