"""CLASSIC's lanes stand on one time axis at mixed TEMPO, in 2 and 4 DECKS (lane_axis.h).

  python verify_classic_wave_align.py [--zig ZIG]
test_classic_wave_align.c: the real wave hooks over a model of stock's drawing, four decks at 130.0 BPM with TEMPO
+5.65, 0, 0 and +6.60 for seconds; the beat ticks on the surface against where the beats sound. Then the same with one
part of the fix taken out at a time (both lanes on one native deck's column; lanes drawn at now beside stock's older
positions; no age for a frame in which a native deck jumped; no hold as a deck starts), which must fail. gcc with ASan/UBSan, or zig cc with UBSan when --zig is given."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import argparse
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--zig')
args = parser.parse_args()
here = Path(__file__).resolve().parent
runtime = (here / 'native_wave_runtime.c').read_text(encoding='utf-8')
compiler = [args.zig, 'cc', '-fsanitize=undefined'] if args.zig else ['gcc', '-fsanitize=address,undefined']
files = ['test_classic_wave_align.c', 'layered_wave_runtime.c', 'layered_wave.c', 'native_wave.c', 'wave_viewport.c',
         'extra_lane.c', 'extra_detail.c', 'ui_draw.c', 'route_card.c', 'cable_anim.c', 'deck_view.c']
without = {
    'one column for both lanes': ('column_us[i]=xz_lane_axis_column(native,active,b->rest_us,bpm?x->bpm_x100:0,tempo?x->tempo_x100:0);',
                                  'column_us[i]=drawn[1]?drawn[1]:drawn[0];(void)bpm;(void)tempo;'),
    "stock's older positions": ('lag=xz_lane_axis_lag_us(at,shown,native[d].tempo_x100);', '(void)at;'),
    'the last age when a native deck jumps': ('if(playing&&!lag)lag=b->lag_us;', '(void)playing;'),
    'the hold as a deck starts': ('lag_us[i]=(uint32_t)since<lag/1000u?(uint32_t)since*1000u:lag;', 'lag_us[i]=lag;'),
}


def build(folder, name, extra=()):
    binary = Path(folder) / (name + '.exe')
    subprocess.run([*compiler, '-fno-sanitize-recover=all', '-std=gnu11', '-O2', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
                    '-Wno-misleading-indentation', *extra, *[str(here / f) for f in files], '-pthread', '-lm', '-o', str(binary)],
                   check=True)
    return str(binary)


def fails_without(folder, i, what, line, instead):
    assert runtime.count(line) == 1, 'FAIL the source no longer has: ' + line
    source = Path(folder) / f'without_{i}.c'
    source.write_text(runtime.replace(line, instead), encoding='utf-8')
    result = subprocess.run([build(folder, f'without_{i}', ['-I', str(here), f'-DXZ_WAVE_SOURCE="{source}"'])],
                            capture_output=True, text=True)
    assert result.returncode == 1 and 'FAIL ' in result.stderr, f'FAIL the test passes without {what}'
    return f'PASS fails without {what}: {result.stderr.strip()}'


with tempfile.TemporaryDirectory(prefix='xz-classic-align-') as folder, ThreadPoolExecutor(5) as pool:
    aligned = pool.submit(lambda: subprocess.run([build(folder, 'align')], check=True))
    jobs = [pool.submit(fails_without, folder, i, what, *change) for i, (what, change) in enumerate(without.items())]
    aligned.result()
    for job in jobs:
        print(job.result())
