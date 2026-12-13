"""Audit generated Windows Ninja test links without invoking any build tool."""
from collections import Counter
from pathlib import Path
import re
import sys

build = Path(sys.argv[1] if len(sys.argv) > 1 else 'build-meson-release')
text = (build / 'build.ninja').read_text(encoding='utf-8')
if not re.search(r'^pool link_pool\n +depth = 1$', text, re.M):
    sys.exit('Expected a single-slot link_pool')
rules = dict(re.findall(r'^rule (\S+)\n((?: .+\n)+)', text, re.M))
tests = {}
for target, rule, edge in re.findall(r'^build (tests/[^\n:]+\.exe): (\S+)[^\n]*\n((?: .+\n)*)', text, re.M):
    pool = re.search(r'^ +pool = (\S+)$', edge, re.M) or re.search(r'^ +pool = (\S+)$', rules.get(rule,''), re.M)
    if not pool or pool[1] != 'link_pool':
        sys.exit(f'Unrestricted test link: {target} ({rule})')
    tests[target] = rule
if not tests:
    sys.exit('No Windows test targets found')
print(len(tests), 'test links in link_pool, depth 1', dict(Counter(tests.values())))

# Ninja timestamps are relative to a single invocation. Pass the pre-build
# log line count only for one build with no intervening log recompaction.
if len(sys.argv) > 2:
    rows = (build / '.ninja_log').read_text(encoding='utf-8').splitlines()
    expected = None
    if sys.argv[2].isdecimal():
        rows = rows[int(sys.argv[2]):]
    else:
        # A recompacted log loses the previous offset. Match the complete
        # ordered test-link list from this build against its log suffix.
        output = Path(sys.argv[2]).read_text(encoding='utf-8')
        expected = re.findall(r'(?m)^\[\d+/\d+\] Linking target (tests/[^\n]+\.exe)$', output)
        if not expected or not set(expected) <= tests.keys():
            sys.exit('Missing or unknown test links in build transcript')
    links = []
    for line in rows:
        fields = line.split('\t')
        if len(fields) >= 4 and fields[3] in tests:
            links.append((int(fields[0]), int(fields[1]), fields[3]))
    if expected:
        links = links[-len(expected):]
        if [t for _, _, t in links] != expected:
            sys.exit('Build transcript differs from Ninja log')
    if not links or len({x[2] for x in links}) != len(links):
        sys.exit('Expected one Ninja invocation with test links')
    links.sort()
    for prev, current in zip(links, links[1:]):
        if current[0] < prev[1]:
            sys.exit(f'Concurrent links: {prev}, {current}')
    print(f'{len(links)} measured test link intervals, no overlap')
