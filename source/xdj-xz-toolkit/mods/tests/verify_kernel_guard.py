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
    'lowers the player\'s threads though the kernel\'s could be raised': ('    const int by_workers = raise_workers(cpu, began, &workers_up);', '    const int by_workers = 0; (void)raise_workers;'),
    'raises the kernel\'s threads and lowers as well': ('    for (unsigned i = 0; i < count && !by_workers; i++) {', '    for (unsigned i = 0; i < count; i++) {', '    if (count && !by_workers) {', '    if (count) {', '    if (!by_workers) count = lowered;', '    count = lowered;'),
    'leaves a kernel thread raised': ('            sched_setscheduler(pid[i], SCHED_OTHER, &(struct sched_param){0}); /* its nice value is kept by the kernel */', '            (void)own;'),
    'leaves the guard raised': ('    sched_setscheduler(0, SCHED_FIFO, &(struct sched_param){.sched_priority = XZ_GUARD_PRIORITY});\n    *how_many = up;', '    *how_many = up;'),
    'leaves the canary raised': ('        if (with_canary) sched_setscheduler(canary, SCHED_OTHER, &(struct sched_param){0});\n', '        (void)with_canary;\n'),
    'raises the canary and not the kernel\'s threads': ('        if (!sched_setscheduler(pid[i], SCHED_FIFO, &(struct sched_param){.sched_priority = XZ_GUARD_WORKER})) pid[up++] = pid[i];', '        pid[up++] = pid[i];'),
    'takes a kernel thread of another core': ("        unsigned cpu = (unsigned)(close_at[-1] - '0');", '        unsigned cpu = 0;'),
    'takes a thread that is not the kernel\'s': ('        if (atoi(close_at + 4) != worker_parent) continue;\n', ''),
    'takes a name that only ends in the core\'s digit': ("        if (close_at[-2] != '/' || close_at[-1] < '0'", "        if (close_at[-1] < '0'"),
    'takes a kernel thread that is real-time already': ('        if (sched_getscheduler(pid) != SCHED_OTHER) continue;\n        if (next->count[cpu]', '        if (next->count[cpu]'),
}
def run(source, folder):
    (folder / 'guard.c').write_text(source.replace('#define XZ_GUARD_GRACE_US 60000000u', '#define XZ_GUARD_GRACE_US 1000000u'), encoding='utf-8')
    subprocess.run([compiler, '-std=gnu11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-DXZ_GUARD_STARVED_US=400000u', '-DXZ_GUARD_WORKERS_EVERY_US=500000u', f'-DGUARD_SOURCE="{folder}/guard.c"',
                    f'-I{root}', str(root / 'tests/test_kernel_guard.c'), '-o', str(folder / 't'), '-pthread'], check=True)
    try:
        return subprocess.run([str(folder / 't')], capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired as late:   # a thread left at real-time priority keeps the test's core: it never ends
        return subprocess.CompletedProcess(late.cmd, 124, (late.stdout or b'').decode(errors='replace') + 'did not end in 120 s\n', '')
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
