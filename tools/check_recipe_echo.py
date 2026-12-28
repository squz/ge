#!/usr/bin/env python3
"""Fail when a build recipe can put a secret into a log.

Make and cv echo recipe lines, and cv keeps the echo in its job logs. So a
secret reaches a tool through the environment or a file descriptor: the recipe
line names a shell variable ($$NAME), never a make or cv expansion of the
value. Shell scripts that handle secrets may not turn on xtrace.

Usage: check_recipe_echo.py [ROOT ...]   (default: .)
Exit 0 when clean, 1 with one line per fault. Prints names, never values.
"""

import os
import re
import sys

# A name that holds a credential (spyder's key is held to the same rule).
# _ID, _PATH and similar name where a credential is, not the credential, and
# APPSTORE_API_KEY is App Store Connect's key ID (the secret is the .p8 file).
SECRET = (r"(?:PASSWORD|PASSWD|SECRET|TOKEN|PRIVATE_KEY|(?<!APPSTORE_)API_KEY|APIKEY|SPYDER_KEY)"
          r"(?!S?_(?:ID|PATH|FILE|DIR|NAME|ACCOUNT|SERVICE)\b)")
# $(NAME) / ${NAME} expanded by make or cv: not $$(...), which the shell sees.
EXPANSION = re.compile(r"(?<!\$)(?:\$\$)*\$[({]([A-Za-z0-9_./-]*?%s[A-Za-z0-9_./-]*)[)}]" % SECRET, re.I)
# A make function that reads a secret store while expanding the line.
READS = re.compile(r"(?<!\$)\$\(shell\s[^\n]*(?:find-(?:generic|internet)-password[^\n]*\s-w\b|secret\s+get\b)")
XTRACE = re.compile(r"(?:^|[;&|]\s*)\s*(?:set\s+-[a-wyz]*x[a-z]*\b|set\s+-o\s+xtrace\b)|^#!.*\bsh\s+-[a-z]*x")
MENTIONS = re.compile(SECRET)
SKIP = {".git", "vendor", "build", "node_modules", "third_party", ".cv", ".cxx", ".gradle"}


def recipe_lines(path):
    """Yield (line number, text) for each recipe line, continuations joined."""
    cv = os.path.basename(path).startswith("cvfile")
    with open(path, errors="replace") as fh:
        lines = fh.read().split("\n")
    i = 0
    while i < len(lines):
        start, text = i, lines[i]
        while text.endswith("\\") and i + 1 < len(lines):
            i += 1
            text = text[:-1] + " " + lines[i].strip()
        i += 1
        if text.startswith("\t") or (cv and text.startswith(" ")):
            body = text.strip()
            if not body.startswith("#"):
                yield start + 1, body


def faults(root):
    for top, dirs, files in os.walk(root):
        # A directory with its own .git is another repo (a submodule): it
        # runs this check in its own gate.
        dirs[:] = sorted(d for d in dirs
                         if d not in SKIP and not os.path.exists(os.path.join(top, d, ".git")))
        for name in sorted(files):
            path = os.path.join(top, name)
            rel = os.path.relpath(path, root)
            if name == "Makefile" or name.endswith(".mk") or name == "cvfile":
                for num, body in recipe_lines(path):
                    # "@" keeps a line out of the echo, but not out of xtrace.
                    echoed = not body.lstrip("+-").startswith("@")
                    m = EXPANSION.search(body)
                    if echoed and m:
                        yield "%s:%d: echoed recipe line expands %s; pass it through the environment" % (rel, num, m.group(1))
                    elif echoed and READS.search(body):
                        yield "%s:%d: echoed recipe line reads a secret while expanding" % (rel, num)
                    if XTRACE.search(body.lstrip("@+- ")) and MENTIONS.search(body):
                        yield "%s:%d: xtrace on a line that handles a secret" % (rel, num)
            elif name.endswith(".sh"):
                with open(path, errors="replace") as fh:
                    text = fh.read()
                if not MENTIONS.search(text):
                    continue
                for num, line in enumerate(text.split("\n"), 1):
                    if XTRACE.search(line):
                        yield "%s:%d: xtrace in a script that handles secrets" % (rel, num)


def main(argv):
    found = [f for root in (argv or ["."]) for f in faults(root)]
    for f in found:
        print(f, file=sys.stderr)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
