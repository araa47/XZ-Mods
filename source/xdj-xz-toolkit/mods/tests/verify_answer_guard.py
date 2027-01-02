"""A database answer that gets lost must not stop DECK 1 and 2 from loading for good (answer_guard.c): host test, broken copies
must fail, the firmware's words it relies on, how it is linked and called.

  python tests/verify_answer_guard.py [--firmware RBP] [--cc "clang -include FILE"]"""
import argparse, shlex, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
parser.add_argument('--cc', default='gcc')
args = parser.parse_args()
text = (root / 'answer_guard.c').read_text(encoding='utf-8')
BROKEN = {
    'never ended': ('__atomic_store_n((uint32_t *)(void *)(base + (task + 2u) * 4u), 1, __ATOMIC_RELEASE);', ''),
    'the number is read after the question was freed': (
        '    if (task < TASKS) asked[task] = question[0]; /* before the call: the question is freed by whoever answers it */\n    return stock_send(remote, question);',
        '    const int rc = stock_send(remote, question);\n    if (task < TASKS) asked[task] = question[0];\n    return rc;'),
    'the late answer is not cancelled': ('if (rc && __atomic_load_n(&waits[task].ended, __ATOMIC_ACQUIRE)) cancelled(asked[task]);', ''),
    "stock's own failures are cancelled": ('if (rc && __atomic_load_n(&waits[task].ended, __ATOMIC_ACQUIRE))', 'if (rc)'),
    'a wait of this millisecond counts as endless': ('(int32_t)(now_ms() - began) < (int32_t)WAIT_MS', 'now_ms() - began < WAIT_MS'),
    'a computer is cut off': (' || waits[task].player == 17 || waits[task].player == 18', ''),
    'a lost connection counts as an answer': ('kind != 4 && rc', 'rc'),
}
with tempfile.TemporaryDirectory(prefix='xz-answer-') as folder:
    def run(name, source):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'answer_guard.c').write_text(source, encoding='utf-8')
        for file in ('answer_guard.h', 'clock_compat.h', 'tests/test_answer_guard.c'):
            (tree / file).write_text((root / file).read_text(encoding='utf-8'), encoding='utf-8')
        subprocess.run([*shlex.split(args.cc), '-std=gnu11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', *(['-Werror'] if name == 'good' else ['-w']),
                        str(tree / 'tests/test_answer_guard.c'), '-o', str(tree / 'test'), '-pthread'], check=True)
        return subprocess.run([str(tree / 'test')], capture_output=True, text=True, timeout=120)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(f'FAIL {good.returncode} {good.stderr[-2000:]}')
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new)).returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]

    def words(address, n):
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        return struct.unpack_from(f'<{n}I', data, offset + address - start)
    assert words(0x209cb8, 2) == (0xe92d4ff0, 0xe24dd01c) and words(0x20a550, 2) == (0xe92d40f8, 0xe1a04001) and words(0x209884, 2) == (0xe92d40f0, 0xe3500004)
    # no answer after 12.5 s (-50): the same wait again; the abort word: -100; a new question clears it
    assert words(0x209d1c, 2) == (0xe3740032, 0x1a00005f) and words(0x209d40, 5) == (0xe5953000, 0xe7931108, 0xe1d321b2, 0xe3510000, 0x13e04063)
    assert words(0x20a594, 1) == (0xe78c310e,)
    # an answer without room for it: back to the caller without a word
    assert words(0x2098b8, 4) == (0xebfccc63, 0xe2501000, 0x0a00000e, 0xe28dd00c)
    # the ring of cancelled questions, and who reads it; the task's place in the tables
    assert words(0x20ccb8, 1) == (0xe59f3038,) and words(0x20ccf8, 1) == (0x1b86150,) and words(0x20ab98, 2) == (0xe5900014, 0xe1520000) and words(0x13f590, 1) == (0xe92d4008,)
    print('PASS firmware 1.26 waits without an end, and has the ways out that are used')
assert 'str(ROOT / "answer_guard.c")' in (root / 'build.py').read_text(encoding='utf-8')
runtime = (root / 'runtime.c').read_text(encoding='utf-8')
assert 'xz_log(xz_answer_guard_start() ?' in runtime
for address in ('0x20a550', '0x209cb8', '0x209884'):  # xz_hook_arm takes only the addresses it knows; without them the guard stays off
    assert f'xz_hook_arm({address}u, ' in text and f'if(address=={address})guard=' in runtime, address
service = (root / 'network/service.c').read_text(encoding='utf-8')
assert 'if(xz_answer_guard_tick){char lost[240];if(xz_answer_guard_tick(lost,sizeof lost))xz_log(lost);}' in service
print('PASS linked, started and served')
