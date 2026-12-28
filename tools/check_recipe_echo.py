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
SECRET = re.compile(r"PASSWORD|PASSWD|PASSPHRASE|SECRET|TOKEN|CREDENTIAL|PRIVATE_KEY|API_?KEY|SPYDER_(?:KEY|DIAL)"
                    r"|FASTLANE_SESSION|UNITY_SERIAL|WEBHOOK|(?:^|[_/.-])(?:PWD|PASS|DSN|P8|BEARER|AUTHORIZATION|COOKIE)(?:$|[_/.-])", re.I)
REFERENCE = re.compile(r"(?<!\$)(?:\$\$)*\$[({]([\w./-]+)[)}]")
CV_REFERENCE = re.compile(REFERENCE.pattern + r"|(?<!\$)\$([\w./]+)")
ASSIGN = re.compile(r"^(?:(?:export|override|private|lazy)\s+)*([\w./-]+)\s*[:?+]?=\s*(.*)")
# A make function that reads a secret store while expanding the line.
READS = re.compile(r"(?<!\$)\$\(shell\s[^\n]*(?:find-(?:generic|internet)-password[^\n]*\s-w\b|secret\s+get\b)")
XTRACE = re.compile(r"(?:^|[\s;&|/!])(?:set|(?:ba|da|z|k)?sh)\s+(?:-\w+\s+)*(?:-[a-zA-Z]*x\w*\b|-o\s+xtrace\b)")


def secret(name):
    name = name.upper().rsplit("/", 1)[-1]
    return (name not in {"APPSTORE_API_KEY", "PWD"}
            and not name.endswith(("_ID", "_PATH", "_FILE", "_DIR", "_NAME", "_ACCOUNT", "_SERVICE"))
            and SECRET.search(name))


def references(body, cv):
    for match in (CV_REFERENCE if cv else REFERENCE).finditer(body):
        yield match[1] or match[2]


def mentions(body):
    return any(secret(word) for word in re.findall(r"[\w./-]+", body))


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
        assignment = ASSIGN.match(text)
        if assignment:
            yield start + 1, assignment[2], assignment[1]
        elif text.startswith("\t") or (cv and text.startswith(" ")):
            body = text.strip()
            if not body.startswith("#"):
                yield start + 1, body, None


def faults(root):
    aliases = set()
    dependents = {}
    recipes = []
    for top, dirs, files in os.walk(root):
        # A directory with its own .git is another repo (a submodule): it
        # runs this check in its own gate.
        dirs[:] = sorted(d for d in dirs
                         if d not in SKIP and not os.path.exists(os.path.join(top, d, ".git")))
        for name in sorted(files):
            path = os.path.join(top, name)
            rel = os.path.relpath(path, root)
            if name == "Makefile" or name.endswith(".mk") or name == "cvfile":
                cv = name == "cvfile"
                for num, body, var in recipe_lines(path):
                    refs = list(references(body, cv))
                    if var:
                        if READS.search(body) or any(map(secret, refs)):
                            aliases.add(var)
                        for ref in refs:
                            dependents.setdefault(ref, set()).add(var)
                    else:
                        recipes.append((rel, num, body, refs))
            elif name.endswith(".sh"):
                with open(path, errors="replace") as fh:
                    text = fh.read()
                if not mentions(text):
                    continue
                for num, line in enumerate(text.split("\n"), 1):
                    if XTRACE.search(line):
                        yield "%s:%d: xtrace in a script that handles secrets" % (rel, num)

    # Follow assignments across included files. Visit each name once,
    # including when recursive make variables refer back to one another.
    todo = list(aliases)
    while todo:
        for var in dependents.get(todo.pop(), ()):
            if var not in aliases:
                aliases.add(var)
                todo.append(var)
    for rel, num, body, refs in recipes:
        ref = next((r for r in refs if secret(r) or r in aliases), None)
        if not body.lstrip("+-").startswith("@"):
            if ref:
                yield "%s:%d: echoed recipe line expands %s; pass it through the environment" % (rel, num, ref)
            elif READS.search(body):
                yield "%s:%d: echoed recipe line reads a secret while expanding" % (rel, num)
        if XTRACE.search(body.lstrip("@+- ")) and (ref or mentions(body)):
            yield "%s:%d: xtrace on a line that handles a secret" % (rel, num)


def main(argv):
    found = [f for root in (argv or ["."]) for f in faults(root)]
    for f in found:
        print(f, file=sys.stderr)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
