"""lift_home_jobs.py : lift Home's SPU job modules completely.

The toolkit's lift_jobmods.py ends a module's code at the last instruction reachable by direct branches. Home's
modules call most of their work through pointers built at run time, so everything behind that point was interpreted,
one instruction at a time -- the sound mixer and most geometry jobs. Here the sweep goes on: after the reachable
code, each next run of instructions is taken as a function as long as all of it decodes and ends properly.
Three modules carry 0 instead of 0x4000 as their link address and were not found at all."""
import sys,struct,os
T=os.environ.get('PS3RECOMP_TOOLS') or os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,T)
import lift_jobmods as L, spu_disasm as D
BAD={}
def ok(raw,pc,base):
    w=struct.unpack_from('>I',raw,pc-base)[0]
    if w==0: return False
    i=D.spu_decode(w,pc); m=i.mnemonic
    return not (m.startswith('.') or 'unk' in m.lower() or m=='stop' and w!=0)
PAD={0x00200000,0x40200000}|{0x40200000|i for i in range(128)}      # lnop, nop
def runs(raw,seen,hi,base,extra):
    """extend `seen` with functions reached only through pointers; returns their starts"""
    starts=[]; pc=(max(seen)+4) if seen else base+0x30
    lo=base+0x30; pos=lo
    while pos<hi:
        if pos in seen: pos+=4; continue
        w=struct.unpack_from('>I',raw,pos-base)[0]
        if w in PAD or w==0: pos+=4; continue
        r=L.reachable(raw,[pos],hi,base)-seen
        good=len(r)>=2 and all(ok(raw,a,base) for a in r) and max(r)+4<=hi
        # must end in a branch: the instruction before the first gap is one
        if good:
            top=max(r); lw=struct.unpack_from('>I',raw,top-base)[0]
            good=(lw>>23) in L._RELATIVE_JUMP|L._ABSOLUTE_JUMP or (lw>>21) in L._INDIRECT_END or top+4 in seen or lw in PAD
        # a run whose branches leave towards data is data
        if not good:
            if pos>max(seen): break
            pos+=4; continue
        seen|=r; starts.append(pos)
    return starts
CACHE={}
def analyse(raw,name,base):
    if name in CACHE: return CACHE[name]
    hi=min(base+len(raw),L.CODE_END.get(name,base+len(raw)))
    seeds={base+struct.unpack_from('>I',raw,0x10)[0],base+0x30}
    derived=L.manual_link_sites(raw,base)+L.switch_table_sites(raw,base); starts=[]
    while True:
        seen=L.reachable(raw,seeds,hi,base)
        new={t for s,t in derived if s in seen}-seeds
        if not new: new=set(runs(raw,seen,hi,base,()))-seeds; starts+=sorted(new)
        if not new: break
        seeds|=new
    CACHE[name]=(max(seen)+4,sorted(seeds)); return CACHE[name]
import hashlib
nm=lambda raw: 'jobmod_%s_e%04X'%(hashlib.sha1(raw).hexdigest()[:12],struct.unpack_from('>I',raw,0x10)[0])
def module_code_end(raw,name,base=L.BASE): return analyse(raw,name,base)[0]
old=L.module_seeds
def module_seeds(raw,base=L.BASE):
    return sorted(set(old(raw,base))|{hex(a) for a in analyse(raw,nm(raw),base)[1]},key=lambda s:int(s,0))
def find(elf):
    out=[]
    for vaddr,blob in L.elf_load_segments(elf):
        at=blob.find(b'\xc0\xde\xc0\xde')
        while at!=-1:
            h=at-0x20
            if h>=0 and h%16==0 and struct.unpack_from('>I',blob,h+0x28)[0] in (0,L.BASE) and blob[h]==0x42|0 or h>=0 and h%16==0 and blob[h] in(0x42,0x43):
                eo,image=struct.unpack_from('>II',blob,h+0x10); size=image-32
                if 0x30<=eo<size and image<=0x40000-L.BASE and h+size<=len(blob): out.append((vaddr+h,bytes(blob[h:h+size])))
            at=blob.find(b'\xc0\xde\xc0\xde',at+4)
    return sorted(out)
# Effect plug-ins (link address 0, top flag bit at +0x2C) are placed behind the sound mixer at whatever local-store
# address is free (0x8400 in Winter Wonderland): lifted once with --reloc and registered as movable code.
def movable(raw): return struct.unpack_from('>I',raw,0x28)[0]==0 and raw[0x2C]>>7==1
class Sub:
    def __getattr__(s,k): return getattr(SP,k)
    def run(s,cmd,**k):
        if RAW[0] is not None and movable(RAW[0]): cmd=cmd+['--reloc']
        return SP.run(cmd,**k)
import subprocess as SP
RAW=[None]; MOV=set(); L.subprocess=Sub(); old_lift=L.lift_module
def lift_module(raw,name,*a,**k):
    RAW[0]=raw
    if movable(raw): MOV.add(name)
    return old_lift(raw,name,*a,**k)
L.lift_module=lift_module; old_emit=L.emit_register_verified
def emit(manifest,code,REG,sym):
    old_emit(manifest,code,REG,sym); t=open(REG).read(); import re
    t=t.replace('extern void spu_begin_image(int image_id);','extern void spu_begin_image(int image_id);\n'
                'extern void spu_overlay_register_region_reloc(uint32_t content_ea, uint32_t span, uint32_t canon, int image_id);',1)
    for i,m in enumerate(manifest):
        if m['name'] not in MOV: continue
        img=L.JOBMOD_IMAGE_BASE+i; span=m['code_end']-L.BASE
        t=re.sub(r'static const uint8_t code_%d\[.*?\};\n'%img,'',t,flags=re.S)
        a=t.index('    { static const spu_overlay_code_segment seg = {0x4030u, sizeof code_%d,'%img); b=t.index('\n    }\n',a)+7
        t=t[:a]+'    spu_begin_image(%d); %sspu_recomp_register();   /* movable */\n'%(img,m['prefix'])+''.join('    spu_overlay_register_region_reloc(0x%08Xu, 0x%Xu, 0x4000u, %d);\n'%(ea,span,img) for ea in m['eas'])+t[b:]
    open(REG,'w').write(t)
L.emit_register_verified=emit
L.module_code_end=module_code_end; L.module_seeds=module_seeds; L.find_engine_modules=find
if __name__=='__main__':
    if len(sys.argv)>1 and sys.argv[1]=='-n':
        for ea,raw in find(open(sys.argv[2],'rb').read()):
            e,s=analyse(raw,nm(raw),L.BASE); print('%08X %s size %X code_end %X functies %d'%(ea,nm(raw),len(raw),e,len(s)))
    else: L.main()
