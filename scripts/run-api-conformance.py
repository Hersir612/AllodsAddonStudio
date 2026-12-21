#!/usr/bin/env python3
"""Run the embedded API checks and the QTest methods that observe host-side effects."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SAMPLES = 'emu_world_wall.externalSampleCommonCoreScripts'


def run_suite(editor, suite, methods, env):
    # Derive executable names only from the checked-in allowlist. Do not execute
    # a path supplied in CLI JSON or search the system PATH.
    binary = editor.with_name('test_' + suite + editor.suffix)
    with tempfile.TemporaryDirectory() as work:
        result = Path(work) / 'results.xml'
        run = subprocess.run([binary, *sorted(methods), '-o', str(result) + ',xml'],
                             cwd=editor.parent, env=env, stdout=sys.stderr, timeout=180)
        root = ET.parse(result).getroot()
    results = {}
    for case in root.findall('TestFunction'):
        name = case.attrib['name']
        if name not in methods:
            continue
        incidents = case.findall('Incident')
        # A skip, XFAIL, blacklisted row or missing data row is not a pass.
        ok = bool(incidents) and all(item.get('type') == 'pass' for item in incidents)
        if name in results:
            raise ValueError(f'duplicate result for {suite}.{name}')
        results[name] = ok
        if not ok:
            print(ET.tostring(case, encoding='unicode'), file=sys.stderr)
    if results.keys() != methods or (run.returncode and all(results.values())):
        raise ValueError(f'incomplete or aborted QTest run: {suite}, exit {run.returncode}')
    return results


def complete(report, editor, env):
    raw = (ROOT / 'resources/emu/api_conformance.json').read_bytes()
    if report['registrySha256'] != hashlib.sha256(raw).hexdigest():
        raise ValueError('stale conformance registry in editor, rebuild before running QTest')
    registry = json.loads(raw)
    expected = {row['path']: row for row in registry['cards']}
    if registry['revision'] != report['revision'] or registry['errata'] != report['errata']:
        raise ValueError('the editor embeds a different revision of the reference')
    suites = defaultdict(set)
    for row in report['cards']:
        key = row['path']
        if row.get('native', []) != expected[key].get('native', []):
            raise ValueError(f'stale embedded native test list for {key}, rebuild the editor')
        for selector in row.get('native', []):
            if selector == SAMPLES and not env.get('AOUI_TEST_SAMPLE_COMMON'):
                if row['status'] == 'native-required':
                    row['status'] = 'external-required'
                    row['reason'] = 'Для проверки CoreScripts укажите каталог SampleCommon в AOUI_TEST_SAMPLE_COMMON.'
                continue
            suite, method = selector.split('.')
            if not suite.isidentifier() or not method.isidentifier():
                raise ValueError(f'invalid selector {selector}')
            suites[suite].add(method)
    results = {}
    for suite, methods in sorted(suites.items()):
        for method, passed in run_suite(editor, suite, methods, env).items():
            key = f'{suite}.{method}'
            results[key] = passed
            report['cases']['qt.' + key] = dict(file=f'tests/test_{suite}.cpp',
                                                method=method, passed=passed, fixture='QTest')
    for row in report['cards']:
        for key in row.get('native', []):
            if key == SAMPLES and not env.get('AOUI_TEST_SAMPLE_COMMON'):
                continue
            row['tests'].append('qt.' + key)
            if not results[key]:
                row.setdefault('errors', []).append(f'QTest did not pass: {key}')
                row['status'] = 'failed'
        if row['status'] == 'native-required':
            if not row.get('native'):
                raise ValueError(f'no native check for {row["path"]}')
            row['status'] = 'passed'
    report['nativeChecks'] = len(results)
    report['checks'] = len(report['cases'])
    report['totals'] = Counter(row['status'] for row in report['cards'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--editor', type=Path, default=ROOT / 'build' / ('aas.exe' if os.name == 'nt' else 'aas'))
    parser.add_argument('--card', action='append', default=[])
    parser.add_argument('--subsystem', action='append', default=[])
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    editor = args.editor.resolve(strict=True)
    with tempfile.TemporaryDirectory() as work:
        env = dict(os.environ, XDG_CONFIG_HOME=work, QT_QPA_PLATFORM='offscreen')
        if env.get('AOUI_TEST_SAMPLE_COMMON'):
            env['AOUI_TEST_SAMPLE_COMMON'] = str(Path(env['AOUI_TEST_SAMPLE_COMMON']).resolve(strict=True))
        cmd = [editor, '--api-conformance', '--json']
        for field in ('card', 'subsystem'):
            for value in getattr(args, field):
                cmd.extend(['--' + field, value])
        result = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, timeout=300)
        if result.returncode not in (0, 1):
            print('Conformance runner failed or selected no cards', file=sys.stderr)
            return 2
        report = json.loads(result.stdout)
        complete(report, editor, env)
    if args.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
    else:
        for row in report['cards']:
            if args.card or row.get('errors'):
                print(row['path'], row['status'], row.get('reason', ''), *row.get('errors', []))
        print(report['revision'], len(report['cards']), 'cards,', report['checks'], 'checks,',
              report['nativeChecks'], 'in QTest')
        print(json.dumps(report['totals']))
    return int(bool(result.returncode or report['totals'].get('failed')))


if __name__ == '__main__':
    sys.exit(main())
