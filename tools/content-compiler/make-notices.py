"""Writes the licence notices of everything sixm-compile is built from (OpenRAGE's or-io and the Rust crates it uses):
each crate's name, version and licence, then its own licence and notice files as shipped in the cargo registry.
Fails on a crate whose licence is not one SixM ships (no GPL, LGPL or AGPL).

    py -I tools/content-compiler/make-notices.py <out.txt> <openrage checkout>
"""
import os
import pathlib
import subprocess
import sys

ALLOWED = ('MIT', 'Apache-2.0', 'BSD-2-Clause', 'BSD-3-Clause', 'Zlib', '0BSD', 'Unlicense', 'Unicode-3.0', 'LicenseRef-SixM')
here = pathlib.Path(__file__).resolve().parent
out = pathlib.Path(sys.argv[1])
openrage = pathlib.Path(sys.argv[2]).resolve()  # the OpenRAGE checkout (SIXM_OPENRAGE_ROOT)
patch = f"patch.'https://github.com/ragetools/openrage'.or-io.path='{(openrage / 'crates/io/or-io').as_posix()}'"
tree = subprocess.run(['cargo', '--config', patch, 'tree', '--offline', '-e', 'normal,build', '--prefix', 'none', '--format', '{p}|{l}'],
                      cwd=here, capture_output=True, text=True, check=True).stdout
crates = sorted({line.split(' (')[0] if '(' in line.split('|')[0] else line.split('|')[0] for line in tree.splitlines() if '|' in line})
licences = {}
for line in tree.splitlines():
    if '|' in line:
        p, l = line.split('|', 1)
        licences[p.split(' (')[0].strip()] = l.strip()
registry = next((pathlib.Path(os.path.expanduser('~/.cargo/registry/src')).iterdir()))
parts = ['Licences of sixm-compile (SixM). It is built from OpenRAGE (MIT) and these Rust crates.\n']
for p in crates:
    name, version = p.strip().split(' v')
    lic = licences.get(p.strip(), '?')
    if name == 'sixm-compile':
        continue
    words = lic.replace('(', ' ').replace(')', ' ').replace('/', ' ').split()
    if not any(w in ALLOWED for w in words) or any(w.startswith(('GPL', 'LGPL', 'AGPL')) for w in words):
        sys.exit(f'{name} {version}: licence {lic} is not one SixM ships')
    src = registry / f'{name}-{version}'
    if name.startswith('or-io'):
        src = openrage
    parts.append('=' * 100 + f'\n{name} {version}: {lic}\n')
    files = sorted(f for f in src.iterdir() if f.is_file() and f.name.upper().startswith(('LICENSE', 'LICENCE', 'COPYING', 'NOTICE', 'UNLICENSE'))) if src.exists() else []
    if not files:
        parts.append('(no licence file in the crate; licence as declared above)\n')
    for f in files:
        parts.append(f'--- {f.name}\n' + f.read_text(encoding='utf-8', errors='replace') + '\n')
out.write_text(''.join(parts), encoding='utf-8')
print(f'wrote {out} ({len(crates) - 1} crates)')
