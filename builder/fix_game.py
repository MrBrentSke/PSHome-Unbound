"""fix_game.py: the small changes this port makes in the translated code of Home, found by the code around them.
A change that no longer fits stops the build: a game without it would hang or crash."""
import contextlib, glob, io, os, re, runpy, sys

PLAIN = '''/* On x86 one plain instruction does it, aligned (then in one piece, as on
 * Cell) or not; volatile keeps it one, and keeps a loop that waits reading. */
#define PPU_LOAD(T, v, p, n)  do { typedef T __attribute__((aligned(1), may_alias)) u_; v = *(const volatile u_*)(p); } while (0)
#define PPU_STORE(T, p, v, n) do { typedef T __attribute__((aligned(1), may_alias)) u_; *(volatile u_*)(p) = v; } while (0)
'''

def header(p):
    s = open(p, encoding='utf-8').read(); mark = 'static inline uint8_t vm_read8_mm('
    if 'PPU_LOAD' in s: return
    s, a = re.subn(r'if \(!\(ea & \du\)\) v = __atomic_load_n\(\(const (\w+)\*\)\(m->vb \+ ea\), __ATOMIC_RELAXED\);\n\s*else memcpy\(&v, m->vb \+ ea, (\d)\);', r'PPU_LOAD(\1, v, m->vb + ea, \2);', s)
    s, b = re.subn(r'if \(!\(ea & \du\)\) __atomic_store_n\(\((\w+)\*\)\(m->vb \+ ea\), be, __ATOMIC_RELAXED\);\n\s*else memcpy\(m->vb \+ ea, &be, (\d)\);', r'PPU_STORE(\1, m->vb + ea, be, \2);', s)
    if a != 3 or b != 3 or s.count(mark) != 1: raise SystemExit('fix_game: ppu_recomp.h is not as expected (%d, %d)' % (a, b))
    open(p, 'w', encoding='utf-8', newline='\n').write(s.replace(mark, PLAIN + mark))

def fix(folder, here):
    header(os.path.join(folder, 'ppu_recomp.h'))
    files = sorted(glob.glob(os.path.join(folder, 'ppu_recomp_[0-9]*.cpp'))); log = jumps = 0
    for f in files:
        s = open(f, encoding='utf-8').read(); t = s
        # the game's own (emptied) log function: pshome_log() in pshome_hle.cpp
        a = 'void func_00786350(ppu_context* ctx) {\n    PPU_MM_SNAP\n        return;'
        if a in t: t = t.replace(a, 'extern "C" void pshome_log(void*);\nvoid func_00786350(ppu_context* ctx) {\n    PPU_MM_SNAP\n        pshome_log(ctx);\n        return;'); log += 1
        # setjmp and longjmp
        t, x = re.subn(r'ctx->lr = (0x[0-9A-F]+); func_00421E10\(ctx\); DRAIN_TRAMPOLINE\(ctx\);', r'PSHOME_SETJMP(ctx, \1);', t)
        t, y = re.subn(r'ctx->lr = (0x[0-9A-F]+); func_00421F34\(ctx\); DRAIN_TRAMPOLINE\(ctx\);', r'PSHOME_LONGJMP(ctx, \1);', t)
        if x + y: t = '#include "pshome_setjmp.h"\n' + t; jumps += x + y
        if t != s: open(f, 'w', encoding='utf-8', newline='\n').write(t)
    print('log %d, setjmp/longjmp %d' % (log, jumps))
    if not log or not jumps: raise SystemExit('fix_game: the code is not the one this port was made for')
    os.environ['PSHOME_RECOMP'] = folder; out = io.StringIO()
    with contextlib.redirect_stdout(out): runpy.run_path(os.path.join(here, 'patch_order.py'), run_name='__main__')
    print(out.getvalue()); bad = [l for l in out.getvalue().splitlines() for m in [re.search(r'(\d+) of (\d+) places', l)] if m and m[1] != m[2]]
    if bad: raise SystemExit('fix_game: ' + '; '.join(bad))

if __name__ == '__main__': fix(sys.argv[1], os.path.dirname(os.path.abspath(__file__)))
