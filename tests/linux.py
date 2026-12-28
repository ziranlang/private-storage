"""Exercise the private-storage wire protocol with the installed SDK source tree."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
PACKAGE = 'org.ziranlang.storage'
OK = {'ok': True}
FAIL = {'ok': False}
COMMITTED = dict(OK, committed=True)


def request(op, file='settings', **fields):
    return {'preferences': dict(op=op, file=file, mode=0, **fields)}


def edit(values, clear=False, op='commit'):
    return request(op, values=values, clear=clear)


def check(directory):
    def calls(*messages, package=PACKAGE, script='probe'):
        env = dict(os.environ, ZIRAN_ROOT=str(ROOT), XDG_DATA_HOME=str(directory))
        if package is None:
            env.pop('ZIRAN_ANDROID_PACKAGE', None)
        else:
            env['ZIRAN_ANDROID_PACKAGE'] = package
        source = directory / (script + '.ts')
        lines = ['import {service,print} from "ziran";', 'const store=service("private-storage");',
                 'export function main(){']
        for message in messages:
            lines.append('print(store(' + json.dumps(json.dumps(message)) + '));')
        source.write_text('\n'.join(lines) + '\n}\n')
        run = subprocess.run(['build/ziran-compile', 'run', source], cwd=ROOT, env=env,
                             text=True, stdout=subprocess.PIPE, check=True, timeout=60)
        return [json.loads(line) for line in run.stdout.splitlines()]

    identity = {'preferences': {'op': 'packageName'}}
    database = request('databasePath', 'sleep.db')
    read = request('all')
    root = directory / PACKAGE
    db = root / 'databases' / 'sleep.db'
    saved = root / 'shared_prefs' / 'settings.json'
    for package in (None, '', '../other', '.', '..', 'a' * 129):
        assert calls(identity, database, read, edit({}), package=package) == [FAIL] * 4
    assert not root.exists()
    path = dict(OK, parent=str(db.parent), name=db.name)
    assert calls(identity, database, read) == [dict(OK, packageName=PACKAGE), path, dict(OK, values={})]
    assert not db.exists() and not saved.exists()
    for folder in (root, db.parent, saved.parent):
        assert stat.S_IMODE(folder.stat().st_mode) == 0o700
    values = {'gain': {'type': 'float', 'value': '0.75'}, 'count': {'type': 'int', 'value': '-2147483648'},
              'max': {'type': 'long', 'value': '9223372036854775807'}, 'enabled': True,
              'note': 'L’été 🌙', '__proto__': 'stored', 'days': ['Mon', 'Thu']}
    assert calls(edit(dict(values, days=['Thu', 'Mon', 'Thu']), op='apply'), read) == [OK, dict(OK, values=values)]
    assert stat.S_IMODE(saved.stat().st_mode) == 0o600
    assert calls(read, package=PACKAGE + '.other') == [dict(OK, values={})]
    assert calls(request('all', 'other')) == [dict(OK, values={})]
    invalid = [dict(identity, request={}), {'request': identity}, {'preferences': None},
               {'preferences': {'op': 'packageName', 'file': 'settings'}},
               {'preferences': dict(read['preferences'], mode=False)},
               {'preferences': dict(read['preferences'], mode=1)}, request('unknown'),
               request('all', extra=True), request('all', 'a' * 129), request('databasePath', '../db'),
               edit({'..': True}), edit({'bad/key': True}), edit([], True), edit({}, 1)]
    for bad in (3, [False], ['x', None], '\ud800', {'type': 'int', 'value': '2147483648'},
                {'type': 'long', 'value': '-9223372036854775809'}, {'type': 'int', 'value': '1\x00'},
                {'type': 'long', 'value': 9}, {'type': 'float', 'value': '1abc'},
                {'type': 'double', 'value': '0.5'}, {'type': 'int', 'value': '3', 'extra': True}):
        invalid.append(edit({'enabled': False, 'bad': bad}, True))
    before = saved.read_bytes()
    assert calls(*invalid) == [FAIL] * len(invalid)
    assert saved.read_bytes() == before
    assert calls(edit({'enabled': None, 'note': 'new'}), read) == [COMMITTED, dict(OK, values=dict(
        {k: v for k, v in values.items() if k != 'enabled'}, note='new'))]
    assert calls(edit({'start': True}, True)) == [COMMITTED]

    def writer(key):
        return calls(edit({key: key}), script=key)

    with ThreadPoolExecutor(max_workers=2) as pool:
        assert list(pool.map(writer, ['first', 'second'])) == [[COMMITTED], [COMMITTED]]
    assert calls(read) == [dict(OK, values={'start': True, 'first': 'first', 'second': 'second'})]
    db.touch(mode=0o600)
    assert calls(database) == [path]
    for target, operation in ((db, database), (saved, read)):
        other = directory / 'other'
        target.rename(other)
        for link in (target.symlink_to, target.hardlink_to):
            link(other)
            assert calls(operation) == [FAIL]
            if target == saved:
                assert calls(edit({}, True)) == [FAIL]
            target.unlink()
        other.rename(target)
        target.chmod(0o644)
        assert calls(operation) == [FAIL]
        target.chmod(0o600)
    for raw in (b'[]', b'{', b'{"x":null}', b'{"x":"\xff"}', b' ' * (1024 * 1024 + 1)):
        saved.write_bytes(raw)
        assert calls(read, edit({}, True)) == [FAIL, FAIL]
        assert saved.read_bytes() == raw
    saved.write_text(json.dumps({'x': 'a' * (1024 * 1024 - 64)}))
    assert calls(edit({'more': 'é' * 40})) == [FAIL]
    assert 'more' not in json.loads(saved.read_text())
    root.rename(directory / 'moved')
    root.symlink_to(directory / 'moved')
    assert calls(read, database, edit({})) == [FAIL] * 3
    print(f'PASS Linux package isolation, persistence, concurrent edits, {len(invalid)} invalid requests, links and size limits')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as temporary:
        check(Path(temporary).resolve())
