"""A network client that hangs up in the middle of an answer must not end the player (pipe_guard.c): host test, broken copies
must fail, how it is linked and called; with the unit's root file system (rbp in it) the same with the player's own functions.

  python tests/verify_pipe_guard.py [--firmware RBP] [--root ROOT --zig ZIG]"""
import argparse, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
parser.add_argument('--root', type=Path)
parser.add_argument('--zig', default='zig')
args = parser.parse_args()
text = (root / 'pipe_guard.c').read_text(encoding='utf-8')
BROKEN = {
    'no handler': ('    sigaction(SIGPIPE, &now, NULL);\n}', '}'),
    'ignored, also by the programs the player starts': ('now.sa_handler = on_pipe;', 'now.sa_handler = SIG_IGN;'),
    'not counted': ('__atomic_add_fetch(&hung_up, 1, __ATOMIC_RELAXED);', ''),
    "somebody else's choice is replaced": (' || now.sa_handler != SIG_DFL', ''),
}
with tempfile.TemporaryDirectory(prefix='xz-pipe-') as folder:
    def run(name, source):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'pipe_guard.c').write_text(source, encoding='utf-8')
        for file in ('pipe_guard.h', 'tests/test_pipe_guard.c'):
            (tree / file).write_text((root / file).read_text(encoding='utf-8'), encoding='utf-8')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', *(['-Werror'] if name == 'good' else ['-w']),
                        str(tree / 'tests/test_pipe_guard.c'), '-o', str(tree / 'test')], check=True)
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

    def word_at(address):
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        return struct.unpack_from('<I', data, offset + address - start)[0]
    # ldr r0,[r0,#16]; b writev@plt   and   b send@plt: nothing between the database's answer and the kernel
    assert (word_at(0x38dc98), word_at(0x38dc9c), word_at(0x38dcd0)) == (0xe5900010, 0xeaf2080f, 0xeaf207d2)
    # the three sends of a connection's first words: r3, the flags, is 0 there
    assert (word_at(0x38cf40), word_at(0x38e104)) == (0xe1a03004, 0xe3a03000)
    print('PASS firmware 1.26 answers with writev and with send without flags')
if args.root:
    library = args.root / 'pipeguard.so'
    subprocess.run([args.zig, 'cc', '-target', 'arm-linux-gnueabi.2.13', '-mcpu=cortex_a9', '-O1', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-shared',
                    '-fPIC', '-DXZ_STOCK_WRITE', str(root / 'tests/test_pipe_guard.c'), '-o', str(library),
                    '-Wl,-T,' + str(root / 'xz-relocations.ld')], check=True)
    done = subprocess.run(['chroot', str(args.root), '/bin/sh', '-c', 'LD_PRELOAD=/pipeguard.so /rbp'], capture_output=True, text=True, timeout=300)
    library.unlink()
    print(done.stdout.strip())
    if done.returncode or 'PASS firmware' not in done.stdout:
        raise SystemExit(f'FAIL {done.returncode} {done.stdout[-500:]} {done.stderr[-1500:]}')
assert 'str(ROOT / "pipe_guard.c")' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_log(xz_pipe_guard_start() ?' in (root / 'runtime.c').read_text(encoding='utf-8')
service = (root / 'network/service.c').read_text(encoding='utf-8')
assert 'if(xz_pipe_guard_service)xz_pipe_guard_service();' in service and 'if(xz_pipe_guard_tick(gone,sizeof gone))xz_log(gone);' in service
print('PASS linked, started and served')
