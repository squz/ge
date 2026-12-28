#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Every tracked shell script runs under macOS's own /bin/bash, which is 3.2.

A Mac without Homebrew's bash first on PATH runs them with that one. It has no
mapfile, no associative arrays and no ${x^}, and under `set -u` it fails on
"${a[@]}" when a is empty. An array that starts empty is therefore expanded as
${a[@]+"${a[@]}"}, or ${a[*]-}. tools/test_compile_budget.py also runs the cooks
themselves under /bin/bash.
"""

import os
import re
import subprocess
import tempfile
import unittest

ROOT = os.environ.get('GE_BUDGET_TREE') or os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASH_4 = re.compile(r'''\b(?:mapfile|readarray|coproc)\s | \b(?:declare|local|typeset)\s+-[a-zA-Z]*[Ang]
                        | \$\{\w+(?:\[[^]]*\])?(?:,|\^|@[a-zA-Z]\}) | \bwait\s+-n | \|& | &>> | \$\{\w+\[-''', re.X)
STARTS_EMPTY = re.compile(r'\b(\w+)=\(\s*(?:\)|\$\()')


def problems(text):
    code = [re.sub(r'(^|\s)#.*', '', line) for line in text.split('\n')]
    empty = set(STARTS_EMPTY.findall('\n'.join(code)))
    for number, line in enumerate(code, 1):
        found = BASH_4.search(line)
        if found:
            yield number, f'needs bash 4: {found[0].strip()}'
        for name in empty:
            bare = re.sub(r'\$\{%s\[@\]\+"\$\{%s\[@\]\}"\}' % (name, name), '', line)
            if re.search(r'\$\{%s\[[@*]\]\}' % name, bare):
                yield number, f'{name} may be empty: write ${{{name}[@]+"${{{name}[@]}}"}} or ${{{name}[*]-}}'


class MacBash(unittest.TestCase):
    def test_every_tracked_script(self):
        listed = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '--', '*.sh', 'tools', 'scripts'],
                                cwd=ROOT, stdout=subprocess.PIPE, text=True, check=True).stdout.split('\n')
        scripts, bad = [], []
        for name in sorted(set(filter(None, listed))):
            path = os.path.join(ROOT, name)
            if name.startswith('vendor/') or not os.path.isfile(path):
                continue
            with open(path, 'rb') as f:
                text = f.read().decode('utf-8', 'replace')
            if not (name.endswith('.sh') or re.match(r'#!.*\b(ba)?sh\b', text)):
                continue
            scripts.append(name)
            bad += [f'{name}:{number}: {what}' for number, what in problems(text)]
            parsed = subprocess.run(['/bin/bash', '-n', path], stderr=subprocess.PIPE, text=True)
            if parsed.returncode:
                bad.append(parsed.stderr)
        self.assertGreater(len(scripts), 30, 'the scripts were not found')
        self.assertEqual(bad, [], '\n' + '\n'.join(bad))

    def test_the_check_finds_each_kind(self):
        for text in ('mapfile -t a < f', 'declare -A t=(', 'echo ${x^}', 'wait -n', 'a=()\nf "${a[@]}"',
                     'a=()\necho "${a[*]}"', 'local -n r=x', 'f |& g'):
            self.assertEqual(len(list(problems(text))), 1, text)
        for text in ('a=()\nf ${a[@]+"${a[@]}"}', 'a=()\necho "${a[*]-} ${#a[@]}"', 'a=(x)\nf "${a[@]}"', '# mapfile x'):
            self.assertEqual(list(problems(text)), [], text)

    def test_the_guarded_form_keeps_every_word(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'x.sh')
            with open(path, 'w') as f:
                f.write('set -euo pipefail\nn() { echo $#; }\na=()\nn ${a[@]+"${a[@]}"}\na=("b c" "")\nn ${a[@]+"${a[@]}"}\n')
            self.assertEqual(subprocess.check_output(['/bin/bash', path], text=True), '0\n2\n')


if __name__ == '__main__':
    unittest.main()
