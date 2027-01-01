"""Home hands a job to its helper thread and only then writes "job running".
On the PS3 the helper has lower priority, so that was safe; on a PC the helper
can finish first and its "done" is overwritten -- Home then waits for ever.
Write the state first at the four places that have it the wrong way round."""
import glob, os, builtins
open=lambda f,m='r': builtins.open(f,m,encoding='utf-8',newline='\n' if 'w' in m else None)
C='func_00179078(ctx); DRAIN_TRAMPOLINE(ctx);\n        ctx->gpr[0] = (int64_t)(int32_t)(%d);\n        %s'
S=[(0x1A4D48,2,'vm_write32(ctx->gpr[30] + 0x130, ctx->gpr[0]);',30,0x130,''),
   (0x1A54A0,3,'goto loc_001A54F0;',30,4,'goto loc_001A54F4;'),
   (0x1A5D20,3,'vm_write32(ctx->gpr[29] + 0x4, ctx->gpr[0]);',29,4,''),
   (0x1A8B54,2,'vm_write32(ctx->gpr[31] + 0x4, ctx->gpr[0]);',31,4,'')]
n=0
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read(); t=s
    for lr,v,after,reg,off,new in S:
        a='ctx->lr = 0x%08X; '%lr+C%(v,after)
        if a in t:
            t=t.replace(a,'vm_write32(ctx->gpr[%d] + 0x%X, %d); ctx->lr = 0x%08X; func_00179078(ctx); DRAIN_TRAMPOLINE(ctx);\n        ctx->gpr[0] = (int64_t)(int32_t)(%d);\n        %s'%(reg,off,v,lr,v,new)); n+=1
    if t!=s: open(f,'w').write(t)
print('job order fixed at',n,'of 4 places')

# The scene preloader keeps the number of its running download job at 0x10532850 / 0x10532858; the job clears it when
# done. The number is only known once the job is queued, so: mark the slot first, and store the number only if the
# job has not cleared the mark meanwhile (pshome_job_mark / pshome_job_store, port/pshome_hle.cpp). And every job of
# this queue (24 callers, same habit) starts a moment later, when its caller has had time to note the number.
H='extern "C" void pshome_job_mark(uint32_t ea); extern "C" void pshome_job_store(uint32_t ea, uint64_t id); extern "C" void pshome_job_settle(void);\n'
J=[('ctx->lr = 0x002A75C0; func_001B2014(ctx); DRAIN_TRAMPOLINE(ctx);\n        vm_write64(ctx->gpr[27] + 0x8, ctx->gpr[3]);',0x10532858),
   ('ctx->lr = 0x002A7634; func_001B2014(ctx); DRAIN_TRAMPOLINE(ctx);\n        vm_write64(ctx->gpr[27] + 0x0, ctx->gpr[3]);',0x10532850),
   ('ctx->lr = 0x002A769C; func_001B2014(ctx); DRAIN_TRAMPOLINE(ctx);\n        ctx->gpr[9] = (int64_t)(int32_t)((uint32_t)0x1053 << 16);\n        ctx->gpr[9] = ctx->gpr[9] + (int64_t)(0x2850);\n        vm_write64(ctx->gpr[9] + 0x0, ctx->gpr[3]);',0x10532850)]
W='ctx->lr = 0x001B1BE8; ps3_indirect_call(ctx);'
got=set()
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read(); t=s
    for a,ea in J:
        if a in t and 'pshome_job_mark(0x%X); %s'%(ea,a[:20]) not in t:
            k=a.rindex('vm_write64')
            t=t.replace(a,'pshome_job_mark(0x%X); '%ea+a[:k]+'pshome_job_store(0x%X, ctx->gpr[3]);'%ea); got.add(a[:20])
    if W in t and 'pshome_job_settle(); '+W not in t: t=t.replace(W,'pshome_job_settle(); '+W); got.add('w')
    if t!=s:
        i=t.index('#include "ppu_recomp.h"\n')+len('#include "ppu_recomp.h"\n')
        if H not in t: t=t[:i]+H+t[i:]
        open(f,'w').write(t)
print('job number fixed at',len(got),'of 4 places')

# Closing a movie: Home waits until "no picture left" (func_00392304), asked as "is somebody waiting for one more than
# there are". After the end of the stream nobody waits any more: the picture thread only passes through that state for
# an instant every millisecond, and on a PC the two kept missing each other -- the whole game stood still for 10 to 30
# seconds when it closed its screens (starting an arcade game, for one). After the end, all taken is all taken.
F='void func_00392304(ppu_context* ctx) {\n    PPU_MM_SNAP\n'
P='        if (vm_read8(ctx->gpr[3] + 0x21) && vm_read32(ctx->gpr[3] + 0x24) >= vm_read32(ctx->gpr[3] + 0x38)) { ctx->gpr[3] = 1; return; }   /* pshome: tools/patch_order.py */\n'
n=0
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read()
    if F in s:
        n=1
        if F+P not in s: open(f,'w').write(s.replace(F,F+P))
print('closing a movie fixed at',n,'of 1 places')

# The debug menu runs its own little scripts in Home's script engine, at the moments Home runs one itself
# (pshome_lua_enter, port/pshome_lua.cpp): func_002F6AFC = call a script function by name, func_002F7EF0 = with arguments.
n=0; H='extern "C" void pshome_lua_enter(void* ctx, uint32_t kind);\n'
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read(); t=s
    for k,a in ((1,'002F6AFC'),(2,'002F7EF0')):
        F='void func_%s(ppu_context* ctx) {\n    PPU_MM_SNAP\n'%a; P='        pshome_lua_enter(ctx, %d);\n'%k
        if F in t:
            n+=1
            if F+P not in t: t=t.replace(F,H+F+P)
    if t!=s: open(f,'w').write(t)
print('script entry hooked at',n,'of 2 places')

# Person.SetBehavior: scripts may only start the moves of their own world; the debug menu may start every dance the player has.
A='ctx->lr = 0x00323758; func_001C50A8(ctx); DRAIN_TRAMPOLINE(ctx);\n'; B=' '*8+'pshome_lua_behave(ctx);\n'; H='extern "C" void pshome_lua_behave(void* ctx);\n'; n=0
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read()
    if A in s:
        n=1
        if A+B not in s:
            s=s.replace(A,A+B); i=s.index('#include "ppu_recomp.h"\n')+len('#include "ppu_recomp.h"\n'); open(f,'w').write(s[:i]+H+s[i:])
print('dances opened at',n,'of 1 places')

# A movie that ends while Home is behind: it still wants to pass over some pictures (+0x34), there are none left, and it
# keeps looking for them for ever -- the screen stands still on its last picture. No pictures left = nothing to pass over.
L='loc_0038FF5C:\n'; n=0
P='        { const uint32_t me = (uint32_t)ctx->gpr[31], v = vm_read32(me + 0x14) + 0x40C8;   /* pshome: tools/patch_order.py */\n          if (vm_read32(me + 0x34) && vm_read8(v + 0x21) && vm_read32(v + 0x24) >= vm_read32(v + 0x38)) vm_write32(me + 0x34, 0); }\n'
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read()
    i=s.find('void func_0038FF44(ppu_context* ctx) {')
    if i<0: continue
    k=s.find(L,i)
    if k<0 or k>s.find('\n}\n',i): continue
    n=1
    if not s.startswith(P,k+len(L)): open(f,'w').write(s[:k+len(L)]+P+s[k+len(L):])
print('end of a movie fixed at',n,'of 1 places')

# "or 31,31,31" tells a Cell that a loop is waiting; on x86 that is `pause`. The
# waits are for the SPU jobs of a frame: a core at full speed for nothing.
for _p in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    _s = open(_p).read(); _l = "ctx->gpr[31] = ctx->gpr[31] | ctx->gpr[31];"
    if _l in _s: open(_p, "w").write(_s.replace(_l, "__builtin_ia32_pause();   /* or 31,31,31: the title waits here, let the core rest */"))

# The picture's camera: func_00062280 makes the matrices of the camera it is handed (r28 = where it stands, camera to
# world). The free camera, the field of view and the mouse change it just before (pshome_camera_set, port/pshome_menu.cpp).
A='ctx->lr = 0x0006229C; func_00175E58(ctx); DRAIN_TRAMPOLINE(ctx);\n'; B=' '*8+'pshome_camera_set((uint32_t)ctx->gpr[28]);\n'; H='extern "C" void pshome_camera_set(uint32_t xf);\n'; n=0
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read()
    if A in s:
        n=1
        if A+B not in s:
            s=s.replace(A,A+B); i=s.index('#include "ppu_recomp.h"\n')+len('#include "ppu_recomp.h"\n'); open(f,'w').write(s[:i]+H+s[i:])
print('camera hooked at',n,'of 1 places')

# Home keeps the last 20 reports of the controller for its next picture. When that picture takes longer than 0.2 s, every
# new report falls on the same place and a short press is gone. So the port counts when Home looks (pshome_input_look)
# and keeps a press in until it has been seen (pad_hook, port/pshome_menu.cpp).
A='ctx->lr = 0x0017E8BC; func_003C7828(ctx); DRAIN_TRAMPOLINE(ctx);'; B=A+' pshome_input_look();'; H='extern "C" void pshome_input_look(void);\n'; n=0
for f in glob.glob(os.environ.get('PSHOME_RECOMP','recompiled')+'/ppu_recomp_[0-9]*.cpp'):
    s=open(f).read()
    if A in s:
        n=1
        if B not in s:
            s=s.replace(A,B); i=s.index('#include "ppu_recomp.h"\n')+len('#include "ppu_recomp.h"\n'); open(f,'w').write(s[:i]+H+s[i:])
print('button look hooked at',n,'of 1 places')
