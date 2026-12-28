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
ERROR = object()


def request(op, file='settings', **fields):
    return {'preferences': dict(op=op, file=file, mode=0, **fields)}


def edit(values, clear=False, op='commit'):
    return request(op, values=values, clear=clear)


def recording(op, path, **fields):
    return {'recording': dict(op=op, path=path, **fields)}


def recordings(calls, directory, root):
    """The cases of tests/android/PreferencesProbe.java. ERROR expects a named failure."""
    log = 'probe/night/log'
    every = bytes(i & 255 for i in range(4096))

    def run(*cases, **options):
        replies = calls(*(recording(*case[0], **case[1]) for case in cases), **options)
        for (request, fields, expected), result in zip(cases, replies, strict=True):
            if expected is ERROR:
                assert result['ok'] is False and result['error'], (request, fields, result)
            else:
                assert result == dict(OK, value=expected), (request, fields, result)

    def case(op, path, expected, **fields):
        return (op, path), fields, expected

    run(case('root', '', ERROR), package=None)
    data = 'probe/night/bytes'
    bad_chunks = ('0', '00g0', 'FF', '００', 42, '00' * 4097)
    run(case('root', '', str(root)), case('isDirectory', '', True), case('list', '', []),
        case('mkdirs', 'probe/night', True), case('mkdirs', 'probe/night', False),
        case('writeBytes', data, True, hex=every.hex()), case('appendBytes', data, True, hex='80ff'),
        case('appendBytes', data, True, hex=''),
        *(case(op, data, ERROR, hex=bad) for op in ('writeBytes', 'appendBytes') for bad in bad_chunks),
        *(case(op, path, ERROR, hex='00') for op in ('writeBytes', 'appendBytes') for path in ('', '../outside')))
    assert (root / data).read_bytes() == every + b'\x80\xff'
    assert stat.S_IMODE((root / data).stat().st_mode) == 0o600
    assert stat.S_IMODE((root / 'probe/night').stat().st_mode) == 0o700
    run(case('writeBytes', data, True, hex=''), case('length', data, 0), case('delete', data, True),
        case('open', log, ERROR, mode='r'), case('open', log, ERROR, mode='rws'), case('exists', log, False),
        case('length', log, 0), case('delete', log, False), case('read', log, ERROR),
        case('write', 'absent/log', ERROR, text='x'), case('exists', 'absent/log', False),
        case('open', log, True, mode='rw'), case('exists', log, True), case('isDirectory', log, False),
        case('write', log, True, text='old'), case('write', log, True, text='é'),
        case('append', log, True, text='🌙\n'), case('open', log, True, mode='r'),
        case('read', log, 'é🌙\n'), case('length', log, 7),
        case('readBytes', log, 'c3a9', offset=0, length=2),
        case('readBytes', log, 'f09f8c990a', offset=2, length=8192),
        case('readBytes', log, '', offset=7, length=1), case('readBytes', log, '', offset=0, length=0),
        case('readBytes', log, ERROR, offset=-1, length=1), case('readBytes', log, ERROR, offset=0, length=-1),
        case('readBytes', log, ERROR, offset=0, length=8193),
        case('readByte', log, 195, offset=0), case('readByte', log, -1, offset=7),
        case('readByte', log, ERROR, offset=-1), case('setLength', log, ERROR, length=1.5),
        case('setLength', log, True, length=2), case('read', log, 'é'), case('list', log, None), case('list', 'missing', None),
        case('write', log + '/below', ERROR, text='x'))
    for bad in ('/abs', '../outside', 'probe/./night', 'probe//night', 'probe/', 'a\\b', 'a\0b', 7):
        run(case('exists', bad, ERROR), case('rename', log, ERROR, to=bad))
    run(case('delete', '', ERROR), case('rename', log, ERROR, to=''), case('unknown', log, ERROR),
        case('delete', 'probe/night', False))
    link, outside = root / 'probe/link', directory / 'outside'
    outside.mkdir(mode=0o700)
    for target in (root / 'probe/night', outside, root / 'missing'):
        link.symlink_to(target)
        run(*(case(op, 'probe/link/log', ERROR, hex='00', text='bad') for op in ('writeBytes', 'append', 'write')),
            case('mkdirs', 'probe/link/deep', ERROR), case('rename', log, ERROR, to='probe/link/moved'),
            case('open', 'probe/link', ERROR, mode='rw'), case('delete', 'probe/link', ERROR))
        link.unlink()
    assert not list(outside.iterdir()) and not (root / 'missing').exists()
    link.hardlink_to(root / log)
    run(case('read', log, ERROR), case('append', log, ERROR, text='x'))
    link.unlink()
    run(case('rename', log, True, to='probe/saved'), case('read', 'probe/saved', 'é'),
        case('list', 'probe', ['night', 'saved']), case('rename', log, False, to='probe/other'),
        case('delete', 'probe/saved', True), case('delete', 'probe/night', True), case('delete', 'probe', True),
        case('list', '', []))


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
    recordings(calls, directory, root / 'no_backup')
    root.rename(directory / 'moved')
    root.symlink_to(directory / 'moved')
    assert calls(read, database, edit({})) == [FAIL] * 3
    assert 'error' in calls(recording('root', ''))[0]
    print(f'PASS Linux package isolation, recording files, persistence, concurrent edits, {len(invalid)} invalid requests, links and size limits')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as temporary:
        check(Path(temporary).resolve())
