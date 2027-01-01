"""The kernel-work guard (kernel_guard.c) leaves a long load alone, and gives each real-time thread back what it had.
Host test with real-time threads on core 0 of this machine; broken copies must fail.

  python tests/verify_kernel_guard.py        Linux, as root or with CAP_SYS_NICE"""
import os, re, shutil, subprocess, sys, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'kernel_guard.c').read_text(encoding='utf-8')
assert re.search(r'#define XZ_GUARD_STARVED_US 3000000u', text), 'the limit: several times the longest load'
compiler = shutil.which('gcc') or shutil.which('cc')
try:
    os.sched_setscheduler(0, os.SCHED_RR, os.sched_param(5)); os.sched_setscheduler(0, os.SCHED_OTHER, os.sched_param(0))
except (AttributeError, PermissionError):
    print('SKIPPED: needs Linux and the right to real-time priorities'); sys.exit(77)
if not compiler or (os.cpu_count() or 1) < 4: print('SKIPPED: needs a C compiler and four cores'); sys.exit(77)
broken = {
    'restores the priority of the table': ('held[i].policy = policy; held[i].priority = own.sched_priority;', '(void)own;'),
    'reads the table while threads are lowered': ('if (steps & 1u) return;', '(void)steps;', 'if (__atomic_load_n(&relief_steps, __ATOMIC_ACQUIRE) != steps) return;', ''),
    'undoes the player\'s own change': ('if (sched_getscheduler(held[i].tid) == SCHED_OTHER)', 'if (1)'),
    'acts within a load': ('age >= XZ_GUARD_STARVED_US', 'age >= XZ_GUARD_STARVED_US / 2u'),
}
def run(source, folder):
    (folder / 'guard.c').write_text(source.replace('#define XZ_GUARD_GRACE_US 60000000u', '#define XZ_GUARD_GRACE_US 1000000u'), encoding='utf-8')
    subprocess.run([compiler, '-std=gnu11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-DXZ_GUARD_STARVED_US=400000u', f'-DGUARD_SOURCE="{folder}/guard.c"',
                    f'-I{root}', str(root / 'tests/test_kernel_guard.c'), '-o', str(folder / 't'), '-pthread'], check=True)
    return subprocess.run([str(folder / 't')], capture_output=True, text=True, timeout=120)
with tempfile.TemporaryDirectory() as name:
    folder = Path(name); r = run(text, folder); print(r.stdout, end='')
    if r.returncode: raise SystemExit(f'FAIL {r.returncode} {r.stderr[-400:]}')
    for what, pairs in broken.items():
        source = text
        for a, b in zip(pairs[::2], pairs[1::2]): assert source.count(a) == 1, (what, a); source = source.replace(a, b)
        r = run(source, folder)
        if 'SKIP' in r.stdout: print('not decided (window missed):', what); continue
        assert r.returncode, f'a copy that {what} passed'
        print('fails as it must:', what, '-', (r.stdout.strip().splitlines() or [''])[-1][:80], (re.findall(r"Assertion `(.*)' failed", r.stderr) or [''])[0][:60])
print('kernel guard: PASS')
