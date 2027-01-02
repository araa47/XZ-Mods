"""Run the ARM test programs of a runtime build (mods/build.py --output DIR) under QEMU, several at a time.

    python tools/run_arm_tests.py DIR [--jobs N] [--only NAME ...]

A test that failed is run once more alone: some have a minimum speed, which a busy machine can miss. It is then
reported as passed on the second run. Needs qemu-arm, the ARM C library and FFmpeg.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import wave

MODS = Path(__file__).resolve().parents[1] / 'source/xdj-xz-toolkit/mods'
sys.path[:0] = [str(MODS), str(MODS / 'pdb')]


def arguments(name, build, folder):
    """The fixtures a test program expects on its command line."""
    if name == 'runtime-smoke':
        return [build / 'libxz-mods-development.so', build / 'libxz-directfb-mods-test.so']
    if name == 'decode-test':
        wav, flac = folder / 'fixture.wav', folder / 'fixture.flac'
        with wave.open(str(wav), 'wb') as file:
            file.setparams((2, 2, 44100, 0, 'NONE', 'not compressed'))
            file.writeframes(b''.join(struct.pack('<h', i % 60001 - 30000) for i in range(88200)))
        subprocess.run(['ffmpeg', '-y', '-v', 'error', '-i', str(wav), str(flac)], check=True)
        return [flac, wav]
    if name == 'extra-player-test':
        from extra_player_fixtures import fixtures
        fixtures(folder)
        return [folder]
    if name == 'shell-runtime-test':
        from make_fixture import make, make_ext
        (folder / 'fixture.pdb').write_bytes(make())
        (folder / 'exportExt.pdb').write_bytes(make_ext())
        return [folder / 'fixture.pdb']
    return []


def run(name, build):
    with tempfile.TemporaryDirectory(prefix='xz-arm-') as temporary:
        folder = Path(temporary)
        started = time.monotonic()
        result = subprocess.run(['qemu-arm', '-cpu', 'cortex-a9', '-L', '/usr/arm-linux-gnueabi', str(build / name),
                                 *map(str, arguments(name, build, folder))], cwd=folder, capture_output=True, text=True,
                                errors='replace', timeout=1800)
        return result.returncode, result.stdout + result.stderr, time.monotonic() - started


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('build', type=Path)
    parser.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 1))
    parser.add_argument('--only', action='append')
    args = parser.parse_args()
    build = args.build.resolve()
    names = args.only or sorted(json.loads((build / 'tests-build.json').read_text()))
    for name in names:
        (build / name).chmod(0o755)

    def noted(name):
        result = run(name, build)
        print(f'{name}: exit {result[0]} after {result[2]:.1f} s', flush=True)
        return result

    with ThreadPoolExecutor(args.jobs) as pool:
        first = dict(zip(names, pool.map(noted, names)))
    failed = []
    for name, (code, text, seconds) in first.items():
        again = ''
        if code:
            print(f'{name}: exit {code}, once more alone\n{text[-2000:]}', flush=True)
            code, text, seconds = run(name, build)
            again = ', second run'
        print(f'{"FAIL" if code else "PASS"} {name} ({seconds:.1f} s{again})', flush=True)
        if code:
            failed.append(name)
            print(text[-3000:])
    print(f'{len(names) - len(failed)} of {len(names)} passed' + (': ' + ', '.join(failed) + ' failed' if failed else ''))
    raise SystemExit(bool(failed))


if __name__ == '__main__':
    main()
