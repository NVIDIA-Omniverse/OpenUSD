# Copyright 2026 Pixar
# Licensed under the terms set forth in the LICENSE.txt file available at
# https://openusd.org/license.
"""Check every declared native/binding target's compilation and link role."""
import argparse
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--manifest', required=True)
parser.add_argument('--python-enabled', type=int, required=True)
parser.add_argument('--windows', type=int, required=True)
args = parser.parse_args()
targets = {}


def unwrap(dependency):
    wrapper = re.fullmatch(r'\$<(?:LINK_ONLY|BUILD_INTERFACE|INSTALL_INTERFACE):(.+)>', dependency)
    if wrapper:
        return unwrap(wrapper[1])
    wrapper = re.fullmatch(r'\$<LINK_LIBRARY:[^,]+,(.+)>', dependency)
    if wrapper:
        return [target for item in wrapper[1].split(',') for target in unwrap(item)]
    return [dependency]


for line in Path(args.manifest).read_text().splitlines():
    name, role, kind, definitions, interface, links, interface_links = line.split('\t')
    targets[name] = dict(role=role, kind=kind, definitions=definitions,
                         interface=interface, links=links + ';' + interface_links)

# Native monoliths keep binding support in separately compiled shared targets.
monolith = targets.get('usd_m')
if monolith and monolith['kind'] in ('SHARED_LIBRARY', 'STATIC_LIBRARY'):
    if monolith['role'] != 'NATIVE':
        raise RuntimeError('Monolith bypasses the native dependency policy')
    for name in ('boost', 'python'):
        if name in targets and targets[name]['kind'] != 'SHARED_LIBRARY':
            raise RuntimeError('Binding support was folded into the monolith: ' + name)
native = 0
for name, target in targets.items():
    role = target['role']
    if 'Py_LIMITED_API' in target['interface']:
        raise RuntimeError('Native restrictions leak to consumers: ' + name)
    if role == 'NATIVE':
        native += 1
        if 'PXR_BOOST_PYTHON_SOURCE' in target['definitions']:
            raise RuntimeError('Native code exports binding runtime symbols: ' + name)
        has_flag = 'Py_LIMITED_API=0x030B0000' in target['definitions'].split(';')
        if has_flag != bool(args.python_enabled):
            raise RuntimeError('Incorrect native Limited API policy: ' + name)
        if args.python_enabled and args.windows and 'Py_NO_LINK_LIB' not in target['definitions'].split(';'):
            raise RuntimeError('Native Python auto-linking is not suppressed: ' + name)
        seen, pending = set(), [name]
        while pending:
            dependency = pending.pop()
            if dependency in seen:
                continue
            seen.add(dependency)
            if dependency == 'Python3::Python':
                raise RuntimeError('Native closure uses versioned Python: ' + name)
            info = targets.get(dependency)
            if not info or info['role'] == 'AGGREGATE':
                continue
            if info['role'] in ('BINDING_SUPPORT', 'MODULE'):
                raise RuntimeError(f'Native target {name} reaches bindings: {dependency}')
            pending.extend(target for link in info['links'].split(';') for target in unwrap(link))
    elif role in ('BINDING_SUPPORT', 'MODULE'):
        if 'Py_LIMITED_API' in target['definitions']:
            raise RuntimeError('Bindings compiled with native restrictions: ' + name)
    elif role == 'RUNTIME':
        if target['kind'] != 'INTERFACE_LIBRARY':
            raise RuntimeError('Native runtime requirements became a compiled library')
if not native:
    raise RuntimeError('Policy audit did not find any native targets')
print(f'PASS: {native} native targets; private Limited API, full-API bindings and neutral runtime')
