#!/usr/bin/env python3
"""build_game.py: makes PSHome.exe out of the player's own EBOOT.elf, on the player's own PC.

    python build_game.py --elf EBOOT.elf --out PSHome.exe [--work DIR] [--kit DIR] [--jobs N]

The kit (see make_kit.sh) holds the lifter, a compiler and our own code, already compiled. It holds nothing of the game.
 1. check that EBOOT.elf is the version this port was written for
 2. translate the PowerPC code to C++ and the SPU programs to C, and make this port's small changes in it (fix_game.py)
 3. compile what came out
 4. link it with our own code
Prints "progress <0..1> <text>" lines and exits with 0 when it worked. A build that was stopped goes on where it was.
What was compiled is kept (parts): when a new version changes only our own code, steps 2 and 3 are skipped."""
import argparse, concurrent.futures as cf, ctypes, glob, hashlib, json, os, shutil, struct, subprocess, sys, threading, time

VERSION = 1                       # raise this when a new kit has to translate or compile the game again
SHA256 = '4243b114c543b4a0def30e5ed427df5b5b0b21aa09292e1cf420ab64773a11b5'     # NPIA00005, 1.87
CODE_END = 0xA81438
WWSPM = (0x10107E00, 12288, 0x996801A83CD6E821)        # the job manager: a loose SPU program that runs at local store 0xA00
CHUNK = 45000                     # lines in a file: how much memory the compiler needs

class Stop(Exception): pass
_last = [0.0]; _lock = threading.Lock(); _running = set()
def progress(f, text):
    with _lock:
        _last[0] = max(_last[0], f); print('progress %.3f %s' % (_last[0], text), flush=True)
def low_priority():
    return {'creationflags': 0x00004000 | 0x08000000} if os.name == 'nt' else {}       # below normal, no console window
def run(cmd, log, cwd=None, env=None):
    with open(log, 'wb') as f:
        p = subprocess.Popen(cmd, stdout=f, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, cwd=cwd, env=env, **low_priority())
        with _lock: _running.add(p)
        try: code = p.wait()
        finally:
            with _lock: _running.discard(p)
    if code:
        tail = open(log, errors='replace').read()[-1500:]
        raise Stop('%s stopped with code %d (see %s)\n%s' % (os.path.basename(cmd[0]), code, log, tail))
def memory_gb():
    try:
        if os.name == 'nt':
            class M(ctypes.Structure): _fields_ = [('n', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [(x, ctypes.c_ulonglong) for x in 'abcdefg']
            m = M(); m.n = ctypes.sizeof(m); ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)); return m.b / 2**30      # free right now
        return os.sysconf('SC_AVPHYS_PAGES') * os.sysconf('SC_PAGE_SIZE') / 2**30
    except Exception: return 4.0

class Build:
    def __init__(s, a):
        s.kit, s.work, s.out, s.elf = (os.path.abspath(x) for x in (a.kit, a.work, a.out, a.elf))
        s.keep = os.path.join(os.path.dirname(s.out), 'parts'); s.tools = os.path.join(s.kit, 'tools'); s.logs = os.path.join(s.work, 'log'); s.a = a
        s.jobs = a.jobs or max(1, min(os.cpu_count() or 2, int(memory_gb() / 0.9)))
        for d in (s.work, s.logs): os.makedirs(d, exist_ok=True)
    def py(s, tool, *args): return [sys.executable, '-I', '-B', '-X', 'utf8', os.path.join(s.kit, 'run_tool.py'), os.path.join(s.tools, tool), *map(str, args)]
    def check(s):
        progress(0.0, 'Checking your game')
        try: s.data = open(s.elf, 'rb').read()
        except OSError as e: raise Stop('Cannot read EBOOT.elf: %s' % e)
        if s.data[:4] == b'SCE\0': raise Stop('This EBOOT is still encrypted. Decrypt it first (RPCS3: Utilities, Decrypt PS3 Binaries).')
        if s.data[:4] != b'\x7fELF': raise Stop('This is not an EBOOT.elf.')
        if hashlib.sha256(s.data).hexdigest() != SHA256: raise Stop('This is another version of PlayStation Home. Only version 1.87 (NPIA00005) works.')
        free = shutil.disk_usage(s.work).free / 2**30
        if free < 4: raise Stop('Not enough disk space: 4 GB is needed, %.1f GB is free.' % free)
    def at(s, ea, n):
        ph, k = struct.unpack_from('>Q', s.data, 32)[0], struct.unpack_from('>H', s.data, 56)[0]
        for i in range(k):
            t, _, off, va, _, size, _, _ = struct.unpack_from('>IIQQQQQQ', s.data, ph + i * 56)
            if t == 1 and va <= ea < va + size: return s.data[off + ea - va:off + ea - va + n]
        raise Stop('Address %X is not in this game.' % ea)
    def once(s, name, fn):
        """skip a step that a build that was stopped had finished already"""
        mark = os.path.join(s.work, name + '.done'); key = s.code_id()
        if os.path.exists(mark) and open(mark).read() == key: return
        fn(); open(mark, 'w').write(key)
    def kit_id(s):
        p = os.path.join(s.kit, 'kit.txt'); return open(p).read().strip() if os.path.exists(p) else '-'
    def code_id(s):
        """what the compiled game depends on: the lifter, the headers, the compiler, and how this script uses them"""
        p = os.path.join(s.kit, 'code.txt'); return (open(p).read().strip() if os.path.exists(p) else s.kit_id()) + ' %d %s' % (VERSION, s.a.chunk_lines)
    def parts(s):
        """the objects an earlier build kept, when they are all there and still fit this kit"""
        try: m = json.load(open(os.path.join(s.keep, 'parts.json')))
        except (OSError, ValueError): return None
        if not isinstance(m, dict) or m.get('code') != s.code_id() or not m.get('files'): return None
        r = []
        for n, size in m['files'].items():
            p = os.path.join(s.keep, os.path.basename(n))
            if not os.path.exists(p) or os.path.getsize(p) != size: return None
            r.append(p)
        return r
    def keep_parts(s):
        try:
            shutil.rmtree(s.keep, ignore_errors=True); os.makedirs(s.keep, exist_ok=True); m = {}
            for p in s.objects: n = os.path.basename(p); os.replace(p, os.path.join(s.keep, n)); m[n] = os.path.getsize(os.path.join(s.keep, n))
            json.dump({'code': s.code_id(), 'files': m}, open(os.path.join(s.keep, 'parts.json'), 'w'))
        except OSError as e: print('the parts could not be kept: %s' % e, flush=True); shutil.rmtree(s.keep, ignore_errors=True)
    # ------------------------------------------------------------------ PowerPC
    def lift_ppu(s):
        d = os.path.join(s.work, 'ppu'); shutil.rmtree(d, ignore_errors=True); os.makedirs(d); t = os.path.join(s.work, 'info'); os.makedirs(t, exist_ok=True)
        local = os.path.join(t, 'EBOOT.elf'); open(local, 'wb').write(s.data)
        run(s.py('ppu_loader.py', local, '-o', t), os.path.join(s.logs, 'loader.txt'))
        run(s.py('ppu_lifter.py', local, '--functions', os.path.join(t, 'EBOOT.functions.json'), '--hle-stubs', os.path.join(t, 'EBOOT.imports.json'),
                 '--code-end', hex(CODE_END), '--chunk-lines', s.a.chunk_lines, '-j', min(s.jobs, 8), '-o', d), os.path.join(s.logs, 'ppu.txt'))
        run(s.py('fix_game.py', d), os.path.join(s.logs, 'fix.txt'))
    # ------------------------------------------------------------------ SPU
    def lift_spu(s):
        sys.path.insert(0, s.tools)
        from wrap_spu_elf import wrap
        d = os.path.join(s.work, 'spu'); shutil.rmtree(d, ignore_errors=True); os.makedirs(d); img = os.path.join(d, 'images'); elf = os.path.join(s.work, 'info', 'EBOOT.elf')
        run(s.py('extract_spu_images.py', elf, '-o', img), os.path.join(s.logs, 'spu_images.txt'))
        if len(glob.glob(os.path.join(img, 'spu_*_at_*.elf'))) != 5: raise Stop('The SPU programs are not the ones this port was made for.')
        table = os.path.join(d, 'spu_workloads.c'); env = dict(os.environ, PYTHONPATH='')
        run(s.py('build_spu_workloads.py', '--images', img, '--lifted', d, '--out', table, '--constructor', '--title', 'home'), os.path.join(s.logs, 'spu.txt'), env=env)
        pm = os.path.join(img, 'wwsjob_pm.bin'); open(pm, 'wb').write(wrap(s.at(WWSPM[0], WWSPM[1]), base=0xA00, entry=0xA00))
        run(s.py('spu_lifter.py', '--auto-functions', pm, '-o', os.path.join(d, 'wwsjob_pm'), '--symbol-prefix', 'wwsjob_pm_', '--return-entries'), os.path.join(s.logs, 'spu_pm.txt'))
        t = open(table, encoding='utf-8').read(); a = 'void spu_register_all(void)\n{\n'; b = '    spu_begin_image(0);\n}'
        if t.count(a) != 1 or t.count(b) != 1: raise Stop('The table of SPU programs is not as expected.')
        t = t.replace(a, 'extern void wwsjob_pm_spu_func_00000A00(spu_context*);\nextern void wwsjob_pm_spu_recomp_register(void);\n\n' + a)
        t = t.replace(b, '    spu_begin_image(6); wwsjob_pm_spu_recomp_register();\n    spu_workload_register_img(0x%016XULL, wwsjob_pm_spu_func_00000A00, 6, "wwsjob_pm");\n' % WWSPM[2] + b)
        open(table, 'w', encoding='utf-8', newline='\n').write(t)
        run(s.py('lift_home_jobs.py', '--engine-elf', elf, '--out', d, '--symbol-prefix', 'pshome'), os.path.join(s.logs, 'spu_jobs.txt'))
        for f in glob.glob(os.path.join(d, '*', 'spu_recomp.c')):
            t = open(f, encoding='utf-8').read().replace('"../../runtime/spu/', '"'); open(f, 'w', encoding='utf-8', newline='\n').write(t)
        n = len(glob.glob(os.path.join(d, '*', 'spu_recomp.c')))
        if n != 29: raise Stop('Found %d SPU programs instead of 29.' % n)
    # ------------------------------------------------------------------ compile and link
    def flags(s, lang):
        inc = os.path.join(s.kit, 'include'); r = ['--target=x86_64-w64-windows-gnu', '-nostdinc', '-D_WIN32_WINNT=0x0A00', '-DPS3RECOMP_RSX_VULKAN', '-w', '-fno-strict-aliasing', '-fwrapv', '-march=x86-64-v3', '-O2']
        res = glob.glob(os.path.join(s.kit, 'clang', 'lib', 'clang', '*', 'include'))
        if lang == 'ppu': r += ['-std=gnu++20', '-ffp-contract=off', '-I' + os.path.join(s.work, 'ppu'), '-I' + os.path.join(inc, 'own')]
        else: r += ['-std=gnu17', '-DSPU_USE_DISPATCH_MT', '-DSPU_X86_RZ']
        for x in ('ce/runtime/spu', 'ce/include', 'ce/runtime/ppu', 'ce/runtime/memory', 'ce/runtime/syscalls', 'ce/runtime/platform', 'ce/libs/video'): r.append('-I' + os.path.join(inc, *x.split('/')))
        if lang == 'ppu': r += ['-isystem', os.path.join(inc, 'c++'), '-isystem', os.path.join(inc, 'c++', 'x86_64-w64-mingw32')]
        return r + ['-isystem', res[0], '-isystem', os.path.join(inc, 'mingw')]
    def tool(s, name):
        p = os.path.join(s.kit, 'clang', 'bin', name + ('.exe' if os.name == 'nt' else '')); return p if os.path.exists(p) else shutil.which(name) or name
    def compile(s):
        o = os.path.join(s.work, 'obj'); os.makedirs(o, exist_ok=True); todo = []; cc = s.tool('clang')
        for f in glob.glob(os.path.join(s.work, 'ppu', '*.cpp')): todo.append((os.path.getsize(f) * 1.0, 'ppu', f, os.path.join(o, os.path.basename(f)[:-4] + '.o')))
        for f in glob.glob(os.path.join(s.work, 'spu', '*', 'spu_recomp.c')) + glob.glob(os.path.join(s.work, 'spu', '*.c')):
            n = os.path.basename(os.path.dirname(f)) if f.endswith('spu_recomp.c') else os.path.basename(f)[:-2]; todo.append((min(os.path.getsize(f) * 0.6, 4e6), 'spu', f, os.path.join(o, n + '.o')))
        todo.sort(key=lambda t: -t[0]); total = sum(t[0] for t in todo); done = [0.0]; s.objects = [t[3] for t in todo]; t0 = time.time(); new = [0.0]; fail = []
        fl = {}
        for lang in ('ppu', 'spu'):
            fl[lang] = os.path.join(s.work, lang + '.rsp'); open(fl[lang], 'w', encoding='utf-8').write('\n'.join('"%s"' % x.replace('\\', '/') for x in s.flags(lang)))
        def one(t):
            if fail: return
            size, lang, src, obj = t; fresh = not os.path.exists(obj)
            if fresh:
                try: run([cc, '@' + fl[lang], '-x', 'c++' if lang == 'ppu' else 'c', '-c', src, '-o', obj + '.tmp'], os.path.join(s.logs, os.path.basename(obj) + '.txt'))
                except Exception as e: fail.append(e); return
                os.replace(obj + '.tmp', obj)
            with _lock: done[0] += size; new[0] += size if fresh else 0
            left = (time.time() - t0) / new[0] * (total - done[0]) / 60 if new[0] > total * 0.04 else None
            progress(0.13 + 0.83 * done[0] / total, 'Building the game' + ('' if left is None else ', about %d min left' % (left + 1)))
        progress(0.13, 'Building the game')
        with cf.ThreadPoolExecutor(s.jobs) as ex: list(ex.map(one, todo))
        if fail: raise fail[0]
    def link(s):
        progress(0.97, 'Putting it together'); lib = os.path.join(s.kit, 'lib'); q = lambda p: '"%s"' % p.replace('\\', '/')
        order = open(os.path.join(lib, 'link.txt'), encoding='utf-8').read().split('\n'); r = []
        for x in order:
            x = x.strip()
            if x == '@GAME': r += [q(p) for p in sorted(s.objects)]
            elif x.startswith('@'): r.append(q(os.path.join(lib, x[1:])))
            elif x: r.append(x)
        tmp = s.out + '.tmp'; r += ['-L' + q(os.path.join(lib, 'sys')), '-o', q(tmp)]; p = os.path.join(s.work, 'link.rsp'); open(p, 'w', encoding='utf-8').write('\n'.join(r))
        run([s.tool('ld.lld'), '@' + p], os.path.join(s.logs, 'link.txt')); os.replace(tmp, s.out)
    def go(s):
        t0 = time.time(); s.check(); stamp = s.out + '.txt'; key = 'build %d kit %s' % (VERSION, s.kit_id())
        if os.path.exists(s.out) and os.path.exists(stamp) and open(stamp).read() == key: shutil.rmtree(s.work, ignore_errors=True); progress(1, 'Already built'); return
        if os.path.exists(stamp): os.remove(stamp)          # a build that is cut short must never look finished
        s.objects = s.parts()
        if s.objects:
            s.link(); open(stamp, 'w').write(key); shutil.rmtree(s.work, ignore_errors=True)
            progress(1, 'Ready to play'); print('updated in %.0f seconds' % (time.time() - t0), flush=True); return
        progress(0.01, 'Translating the game (1 of 2)'); s.once('ppu', s.lift_ppu)
        progress(0.09, 'Translating the game (2 of 2)'); s.once('spu', s.lift_spu)
        mark = os.path.join(s.work, 'obj', 'kit'); key2 = s.code_id()
        if not os.path.exists(mark) or open(mark).read() != key2:
            shutil.rmtree(os.path.dirname(mark), ignore_errors=True); os.makedirs(os.path.dirname(mark)); open(mark, 'w').write(key2)
        s.compile(); s.link(); open(stamp, 'w').write(key)
        if not s.a.no_parts and not s.a.keep: s.keep_parts()
        if not s.a.keep: shutil.rmtree(s.work, ignore_errors=True)
        progress(1, 'Ready to play'); print('built in %.1f minutes with %d at a time' % ((time.time() - t0) / 60, s.jobs), flush=True)

def main():
    here = os.path.dirname(os.path.abspath(__file__)); p = argparse.ArgumentParser(description='Builds PSHome.exe from your own EBOOT.elf')
    p.add_argument('--elf', required=True); p.add_argument('--out', required=True); p.add_argument('--kit', default=here); p.add_argument('--work', default=None)
    p.add_argument('--jobs', type=int, default=0); p.add_argument('--chunk-lines', type=int, default=CHUNK); p.add_argument('--keep', action='store_true'); p.add_argument('--no-parts', action='store_true')
    p.add_argument('--only-lift', action='store_true'); a = p.parse_args(); a.work = a.work or os.path.join(os.path.dirname(os.path.abspath(a.out)), 'build')
    try:
        b = Build(a)
        if a.only_lift: b.check(); b.lift_ppu(); b.lift_spu(); return 0
        b.go(); return 0
    except Stop as e: print('error ' + str(e), flush=True); return 2
    except KeyboardInterrupt: return 3
    except OSError as e: print('error %s' % e, flush=True); return 2
if __name__ == '__main__': sys.exit(main())
