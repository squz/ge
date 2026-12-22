#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail when an iOS export or upload happens outside the checked choke points (🎯T252).

An iOS build leaves for Apple through exactly two places, and each reads the
app's id back before anything goes:

  tools/ios-export.sh   xcodebuild -exportArchive (archive checked first, any .ipa checked after)
  fastlane/Fastfile     three named lanes, each with its own rule:
    build_ipa           may call gym; check_ipa_identity must follow it
    upload_testflight   may call pilot; check_ipa_identity must precede it
    submit_release      may call deliver, only with skip_binary_upload: true

Anything else that exports or uploads can ship the dev app (APP_ID.dev) with
nothing noticing: a Makefile calling xcodebuild -exportArchive, a cv rule running
altool, `spyder fastlane -- pilot`, `bundle exec fastlane deliver`, `fastlane run
upload_to_testflight`, a second pilot( in the Fastfile, an extensionless script.

The audit reads EVERY tracked text file (binaries are skipped by content, not by
name) and fails on:

  * the strong verbs, as words, anywhere: -exportArchive, altool, iTMSTransporter,
    Transporter, upload_to_testflight, upload_to_app_store. A full-line comment
    is not code and is not read; a trailing comment is, so word it without them.
  * the ambiguous fastlane verbs (pilot, deliver, gym, build_app, build_ios_app,
    testflight, appstore) when a fastlane command line names them: any word
    containing `fastlane` (fastlane, ship_fastlane, ...) followed on the same
    statement by the verb, with or without `run`, `--`, options or quotes.
  * the same verbs as calls (with or without parentheses) in any Ruby file: .rb,
    Fastfile*, Deliverfile, Pilotfile, Rakefile, .erb, a ruby shebang.
  * in a Fastfile, those calls anywhere but the lane named above, and a lane
    whose identity check is missing or on the wrong side of the call.

Two classes of file are not read, by exact path or by what they are:

  * prose by extension (.md .txt .rst .adoc): documentation no lane executes.
  * a .patch / .diff is read by its added lines only: context and removed lines
    are not introduced by applying it.
  * exact paths: this audit and its test (they spell every verb), check_app_identity.py
    (its docstring does), and bullseye.yaml / hygiene.yaml and docs/releases.yaml
    (ledgers of prose assertions and release evidence; they hold no command field). Never a whole directory: docs/,
    test/ and tests/ are read like any other.

Not covered: a lane name or command assembled from a variable (`fastlane $(LANE)`
with LANE := pilot) cannot be read statically. xcrun notarytool is not an App
Store upload (it notarizes Developer ID builds) and is not matched.

  check_ios_upload_paths.py [ROOT]      (default: the current directory)

A repo that vendors ge as a submodule is audited without it (git lists a
submodule as one entry; ge audits itself).
"""

import os
import re
import subprocess
import sys

# Strong verbs: unambiguous, matched as words in every scanned file.
STRONG = [
    ('xcodebuild -exportArchive', re.compile(r'-exportArchive(?![A-Za-z0-9])'), None),
    ('altool', re.compile(r'(?<![A-Za-z0-9])altool(?![A-Za-z0-9])'), None),
    ('iTMSTransporter', re.compile(r'(?<![A-Za-z0-9])iTMSTransporter(?![A-Za-z0-9])'), None),
    ('Transporter upload', re.compile(r'\bxcrun\b[^\n]*?(?<![\w-])Transporter\b|\bTransporter\.app\b'), None),
    ('fastlane upload_to_testflight', re.compile(r'(?<![A-Za-z0-9])upload_to_testflight(?![A-Za-z0-9])'), 'testflight'),
    ('fastlane upload_to_app_store', re.compile(r'(?<![A-Za-z0-9])upload_to_app_store(?![A-Za-z0-9])'), 'appstore'),
]

# Ambiguous verbs (`deliver` and `gym` are ordinary words) and what each does.
VERB_KIND = {
    'pilot': 'testflight', 'testflight': 'testflight',
    'deliver': 'appstore', 'appstore': 'appstore',
    'gym': 'build', 'build_app': 'build', 'build_ios_app': 'build',
}
VERBS = '|'.join(sorted(VERB_KIND, key=len, reverse=True))
LONG_VERBS = '|'.join(v for v in sorted(VERB_KIND, key=len, reverse=True) if v not in ('testflight', 'appstore'))

# `fastlane` as part of any word (ship_fastlane, spyder-fastlane), then, on the
# same statement, a verb standing alone: after a space or a quote, not as `type:x`.
FASTLANE_VERB = re.compile(rf'fastlane\w*[^\n]*?(?<![\w:=./-])({LONG_VERBS})(?![\w-])')
# `testflight` and `appstore` are fastlane aliases and also ordinary option values
# (`type:"appstore"`), so they count only as the lane: the first word after fastlane
# and its options.
FASTLANE_ALIAS = re.compile(
    r'fastlane\w*(?:[\'",\s\[(]+(?:--?[\w-]*(?:=\S+)?|run|ios|mac))*[\'",\s\[(]+(testflight|appstore)(?![\w:=-])')
# The verb as a Ruby call: name( ... ), `name key: v`, `name do`, or alone on a line;
# `:name`, `.name`, "name" are symbols, receivers and strings, not calls.
RUBY_CALL = re.compile(
    rf'(?:^|[\s(;{{,=|&!]|other_action\.|Actions::)({VERBS})(?![\w-])(?=\s*\(|\s*$|\s+\w+:|\s+do\b|\s*[;)}}])')
# A Ruby trailing comment: whitespace, #, whitespace.
RUBY_TRAILING_COMMENT = re.compile(r'(?<=\s)#(?=\s|$).*$')

COMMENT_LINE = re.compile(r'^\s*(?:#|//)')
RUBY_FILE = re.compile(r'(?:^|/)(?:Fastfile[^/]*|Deliverfile|Pilotfile|Rakefile)$|\.(?:rb|rake|erb|gemspec)$')
FASTFILE = re.compile(r'(?:^|/)Fastfile[^/]*$')
DELIVERFILE = re.compile(r'(?:^|/)Deliverfile$')

PROSE_SUFFIXES = ('.md', '.txt', '.rst', '.adoc')
PATCH_SUFFIXES = ('.patch', '.diff')
# Exact paths, never directories (also under ge/, for a repo that vendors ge as files).
READ_NOTHING = {
    'tools/check_ios_upload_paths.py', 'tools/test_ios_export.py', 'tools/check_app_identity.py',
    'bullseye.yaml', 'hygiene.yaml', 'docs/releases.yaml',
}
EXPORT_WRAPPER = 'tools/ios-export.sh'


def exact_path(rel: str, paths) -> bool:
    return rel in paths or (rel.startswith('ge/') and rel[3:] in paths)


def tracked_files(root: str) -> list:
    out = subprocess.run(['git', '-C', root, 'ls-files', '-z'], check=True,
                         capture_output=True, text=True).stdout
    return [p for p in out.split('\0') if p]


def read_text(path: str):
    """The file's text, or None for a symlink, a directory (submodule), or a binary."""
    if os.path.islink(path) or not os.path.isfile(path):
        return None
    try:
        with open(path, 'rb') as f:
            data = f.read()
        if b'\0' in data[:8192]:
            return None
        return data.decode('utf-8')
    except (UnicodeDecodeError, OSError):
        return None


def statements(code):
    """(first line number, joined text) per statement; a line ending in a backslash,
    comma, opening bracket or operator continues onto the next."""
    pending, start = '', 0
    for n, line in code:
        if not pending:
            start = n
        stripped = line.rstrip()
        if stripped.endswith('\\'):
            pending += stripped[:-1] + ' '
        elif stripped.endswith((',', '(', '[', '{', '&&', '||', '|', '+')):
            pending += stripped + ' '
        else:
            yield start, pending + line
            pending = ''
    if pending:
        yield start, pending


def audit_export_wrapper(rel: str, code) -> list:
    """The wrapper may export, but only after the archive's id was read back, and it
    must read any ipa back after."""
    findings = []
    first = lambda pred: next((n for n, line in code if pred(line)), None)
    export = first(lambda line: '-exportArchive' in line)
    archive_check = first(lambda line: 'check_app_identity.py' in line and 'ios-xcarchive' in line)
    ipa_check = first(lambda line: 'check_app_identity.py' in line and 'ios-ipa' in line)
    if export is None:
        return findings
    if archive_check is None or archive_check > export:
        findings.append((rel, export, 'export before the archive id check',
                         'check_app_identity.py ios-xcarchive must run before -exportArchive'))
    if ipa_check is None or ipa_check < export:
        findings.append((rel, export, 'export without an ipa id check after',
                         'check_app_identity.py ios-ipa must run after -exportArchive'))
    return findings


def audit_fastfile(rel: str, lines) -> list:
    """Allow each fastlane verb only in the lane that owns it, with the identity
    check on the right side of the call."""
    findings = []
    has_import = any(re.match(r'\s*import\b', line) for line in lines)
    # Lanes and helper methods by indentation: `lane :x do` .. matching `end`.
    blocks, current, indent = {}, None, 0
    for n, line in enumerate(lines, 1):
        if COMMENT_LINE.match(line):
            continue
        m = re.match(r'(\s*)(?:lane\s+:(\w+)\s+do\b|def\s+(\w+))', line)
        if m and current is None:
            current, indent = m.group(2) or m.group(3), len(m.group(1))
            blocks[current] = {'start': n, 'end': n, 'calls': [], 'kind': 'lane' if m.group(2) else 'def'}
            continue
        if current is not None:
            blocks[current]['end'] = n
            if re.match(r'\s*end\b', line) and len(line) - len(line.lstrip()) == indent:
                current = None
    lane_of = {}
    for name, b in blocks.items():
        for n in range(b['start'], b['end'] + 1):
            lane_of[n] = name

    for n, line in enumerate(lines, 1):
        if COMMENT_LINE.match(line):
            continue
        code = RUBY_TRAILING_COMMENT.sub('', line)
        kinds = []
        for m in RUBY_CALL.finditer(code):
            kinds.append((m.group(1), VERB_KIND[m.group(1)]))
        for label, pattern, kind in STRONG:
            if pattern.search(code):
                if kind is None:
                    findings.append((rel, n, f'{label} in a Fastfile', line.strip()))
                else:
                    kinds.append((label, kind))
        for pattern in (FASTLANE_VERB, FASTLANE_ALIAS):
            for m in pattern.finditer(code):
                findings.append((rel, n, f'`fastlane {m.group(1)}` run from the Fastfile', line.strip()))
        for verb, kind in kinds:
            blocks_here = lane_of.get(n)
            b = blocks.get(blocks_here) if blocks_here else None
            if b is not None:
                b['calls'].append((n, verb, kind))
            else:
                findings.append((rel, n, f'{verb} outside a lane', line.strip()))
    # A fastlane command split across lines (backslash, comma, open bracket) is one
    # statement; the per-line scan above cannot see the verb on a later line.
    fastfile_code = [(n, RUBY_TRAILING_COMMENT.sub('', l)) for n, l in enumerate(lines, 1) if not COMMENT_LINE.match(l)]
    stmts = list(statements(fastfile_code))
    for i, (n, statement) in enumerate(stmts):
        end = stmts[i + 1][0] - 1 if i + 1 < len(stmts) else len(lines)
        for pattern in (FASTLANE_VERB, FASTLANE_ALIAS):
            for m in pattern.finditer(statement):
                message = f'`fastlane {m.group(1)}` run from the Fastfile'
                if not any(f[2] == message and n <= f[1] <= end for f in findings):
                    findings.append((rel, n, message, statement.strip()))
    if re.search(r'destination\W+upload', '\n'.join(l for l in lines if not COMMENT_LINE.match(l))):
        n = next(i for i, l in enumerate(lines, 1) if re.search(r'destination\W+upload', l) and not COMMENT_LINE.match(l))
        findings.append((rel, n, 'destination upload in a Fastfile', lines[n - 1].strip()))

    helper = blocks.get('check_ipa_identity')
    if any(b['calls'] for b in blocks.values()):
        if helper is None and not has_import:
            findings.append((rel, 1, 'no check_ipa_identity', 'a Fastfile that exports or uploads must define check_ipa_identity'))
        if helper is not None:
            body = '\n'.join(lines[helper['start'] - 1:helper['end']])
            if 'check_app_identity.py' not in body or 'ios-ipa' not in body:
                findings.append((rel, helper['start'], 'check_ipa_identity does not read the ipa id',
                                 'it must run check_app_identity.py ios-ipa'))

    def check_lines(b):
        return [n for n in range(b['start'], b['end'] + 1)
                if re.search(r'(?<![\w:.])check_ipa_identity\s*\(', lines[n - 1]) and not COMMENT_LINE.match(lines[n - 1])]

    for name, b in blocks.items():
        for n, verb, kind in b['calls']:
            text = lines[n - 1].strip()
            if kind == 'build':
                if name != 'build_ipa':
                    findings.append((rel, n, f'{verb} in lane {name}: only build_ipa builds an ipa', text))
                elif not any(c > n for c in check_lines(b)):
                    findings.append((rel, n, f'{verb} in build_ipa without check_ipa_identity after it', text))
            elif kind == 'testflight':
                if name != 'upload_testflight':
                    findings.append((rel, n, f'{verb} in lane {name}: only upload_testflight uploads', text))
                elif not any(c < n for c in check_lines(b)):
                    findings.append((rel, n, f'{verb} in upload_testflight before check_ipa_identity', text))
            elif kind == 'appstore':
                body = '\n'.join(lines[b['start'] - 1:b['end']])
                if name != 'submit_release':
                    findings.append((rel, n, f'{verb} in lane {name}: only submit_release may call it', text))
                elif (not re.search(r'skip_binary_upload:\s*true', body)
                        or re.search(r'(?<![\w])(?:ipa|pkg):', body)):
                    findings.append((rel, n, f'{verb} in submit_release must pass skip_binary_upload: true and no ipa:/pkg:', text))
    return findings


def audit_file(rel: str, text: str) -> list:
    lines = text.splitlines()
    if rel.endswith(PATCH_SUFFIXES):
        # A stored diff is data until applied; what it introduces is its added lines.
        lines = [l[1:] if l.startswith('+') and not l.startswith('+++') else '' for l in lines]
    if exact_path(rel, {EXPORT_WRAPPER}):
        return audit_export_wrapper(rel, [(n, l) for n, l in enumerate(lines, 1) if not COMMENT_LINE.match(l)])
    if FASTFILE.search(rel):
        return audit_fastfile(rel, lines)
    ruby = bool(RUBY_FILE.search(rel)) or (bool(lines) and re.match(r'#!.*\bruby\b', lines[0]) is not None)
    code = [(n, l) for n, l in enumerate(lines, 1) if not COMMENT_LINE.match(l)]
    findings = []
    for n, line in code:
        for label, pattern, _ in STRONG:
            if pattern.search(line):
                findings.append((rel, n, f'{label} outside a checked choke point', line.strip()))
        if ruby:
            stripped = RUBY_TRAILING_COMMENT.sub('', line)
            for m in RUBY_CALL.finditer(stripped):
                findings.append((rel, n, f'fastlane {m.group(1)} outside the Fastfile lanes', line.strip()))
            if DELIVERFILE.search(rel) and re.match(r'\s*(?:ipa|pkg)\b', line):
                findings.append((rel, n, 'Deliverfile names a binary to upload', line.strip()))
    for n, statement in statements(code):
        for pattern in (FASTLANE_VERB, FASTLANE_ALIAS):
            for m in pattern.finditer(statement):
                findings.append((rel, n, f'fastlane {m.group(1)} outside the Fastfile lanes', statement.strip()))
    # One finding per line and label, whichever rule saw it.
    seen, unique = set(), []
    for f in findings:
        if (f[0], f[1], f[2]) not in seen:
            seen.add((f[0], f[1], f[2]))
            unique.append(f)
    return unique


def audit(root: str) -> list:
    findings = []
    for rel in tracked_files(root):
        if rel.endswith(PROSE_SUFFIXES) or exact_path(rel, READ_NOTHING):
            continue
        text = read_text(os.path.join(root, rel))
        if text is not None:
            findings.extend(audit_file(rel, text))
    return findings


def main(argv=None) -> int:
    root = os.path.abspath((argv or sys.argv[1:] or ['.'])[0])
    findings = audit(root)
    for rel, n, label, text in findings:
        print(f'ios-upload-paths: FAIL: {rel}:{n}: {label}: {text[:140]}', file=sys.stderr)
    if findings:
        print('ios-upload-paths: export through ge/tools/ios-export.sh (archive and ipa id are read back), '
              'upload through the fastlane upload_testflight lane (the ipa id is read back first).',
              file=sys.stderr)
        return 1
    print(f'ios-upload-paths: ok: no iOS export or upload outside the choke points in {root}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
