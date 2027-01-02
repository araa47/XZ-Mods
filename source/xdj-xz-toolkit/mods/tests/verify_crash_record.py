"""What a dead player leaves behind (crash_record.c): host test, broken copies must fail, and how it is linked and called.

  python tests/verify_crash_record.py [--firmware RBP]"""
import argparse, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
args = parser.parse_args()
text = (root / 'crash_record.c').read_text(encoding='utf-8')
BROKEN = {
    'nothing goes to the stick': ('    keep_all();\n', ''),
    'a stick that is gone is written to': (' || there.st_dev != sticks[now].device', ''),
    'a read-only stick is taken': ('strncmp(options, "rw", 2)', '0'),
    'the first stick, not the one of the mods': ("        if (!own && best.folder[0]) continue;\n", '        if (best.folder[0]) continue;\n'),
    'the file grows for ever': ('lseek(fd, 0, SEEK_END) < KEEP_MOST && ', ''),
    'a database fault is not recorded': ('        write_record("DATABASE", sig, si, context);\n', ''),
    "stock's handler is not called": ('    stock_handler(sig);\n', ''),
    'every handler is taken for the database\'s': (' || (uintptr_t)asked->sa_handler != stock', ''),
}
with tempfile.TemporaryDirectory(prefix='xz-crash-') as folder:
    def run(name, source):
        tree = Path(folder) / name
        (tree / 'mods/tests').mkdir(parents=True)
        (tree / 'mods/crash_record.c').write_text(source, encoding='utf-8')
        for file in ('crash_record.h', 'tests/test_crash_record.c'):
            (tree / 'mods' / file).write_text((root / file).read_text(encoding='utf-8'), encoding='utf-8')
        for stick in ('media/usb1/sda1', 'media/usb2/sdb1'):
            (tree / stick).mkdir(parents=True)
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', *(['-Werror'] if name == 'good' else ['-w']),
                        str(tree / 'mods/tests/test_crash_record.c'), '-o', str(tree / 'test')], check=True)
        try:
            return subprocess.run([str(tree / 'test')], cwd=tree, capture_output=True, text=True, timeout=20)
        except subprocess.TimeoutExpired:
            return subprocess.CompletedProcess([], 1, '', 'timed out')
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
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
    assert word_at(0x12b100) == 0x12af38 and word_at(0x12af60) == 0x1ad53f8    # what set_signal_handler installs; the task it compares with
    print("PASS 0x12af38 is the handler that stock's database installs")
assert '__sigaction(sig, xz_crash_record_replace(act, 0x12af38u, &mine) ? &mine : act, old)' in text
assert 'str(ROOT / "crash_record.c")' in (root / 'build.py').read_text(encoding='utf-8')
assert 'if(xz_crash_record_tick(crash,sizeof crash))xz_log(crash);' in (root / 'network/service.c').read_text(encoding='utf-8')
print('PASS linked, and served about once a second')
