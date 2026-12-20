"""Execute the built probes with the user's relocated Global image."""
from pathlib import Path
import re
from unicorn.arm64_const import UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X30,UC_ARM64_REG_SP,UC_ARM64_REG_PC,UC_ARM64_REG_Q0
def verify(lab,il):
    cpu=lab.cpu
    sites=[int(v,16) for v in re.findall(r'\{(0x[0-9a-f]+),0x[0-9a-f]+u,"', (Path(__file__).parents[1]/'native/title_trace.cpp').read_text())]
    fn=lab.nro+lab.symbols['nxTraceTitle']
    end=0x6ad79ec
    cpu.mem_protect(il,0x6ad8000,3)
    assert lab.call(fn,il,il,end-4)==0
    original=bytes(cpu.mem_read(il+sites[-1],4))
    cpu.mem_write(il+sites[-1],bytes(4))
    assert lab.call(fn,il,il,end)==0
    cpu.mem_write(il+sites[-1],original)
    n=lab.call(fn,il,il,end)
    assert n==len(sites),n
    assert lab.call(fn,il,il,end)==0
    cpu.mem_protect(il,0x6ad8000,5)
    import struct
    from unicorn.arm64_const import UC_ARM64_REG_X8, UC_ARM64_REG_X19
    ptr=lab.heap+lab.heap_size-0x1000
    before=bytes(cpu.mem_read(ptr,0x160))
    for cores in (1,3,4,16):
        cpu.reg_write(UC_ARM64_REG_X0,cores)
        cpu.reg_write(UC_ARM64_REG_X8,ptr)
        cpu.reg_write(UC_ARM64_REG_X19,200)
        cpu.emu_start(il+0x25c2b68,il+0x25c2ba4,count=32)
        cap=max(12,cores)
        assert struct.unpack('<4I',cpu.mem_read(ptr+0x150,16))==(cores,cap,cores,cap)
    cpu.mem_write(ptr,before)
    print('PASS: Global IL2CPP worker limits and processor minima.')
    for site in sites:
        pc=il+site
        for reg,val in [(UC_ARM64_REG_SP,lab.stack),(UC_ARM64_REG_X30,lab.stop),(UC_ARM64_REG_X0,42),(UC_ARM64_REG_X1,123),(UC_ARM64_REG_Q0,777)]:
            cpu.reg_write(reg,val)
        cpu.emu_start(pc,pc+4,timeout=3000000,count=2000000)
        assert not lab.failure and cpu.reg_read(UC_ARM64_REG_PC)==pc+4,hex(site)
        assert cpu.reg_read(UC_ARM64_REG_X0)==42 and cpu.reg_read(UC_ARM64_REG_X1)==123
        assert cpu.reg_read(UC_ARM64_REG_Q0)==777 and cpu.reg_read(UC_ARM64_REG_X30)==lab.stop
        assert lab.stack-512<=cpu.reg_read(UC_ARM64_REG_SP)<lab.stack
    cpu.reg_write(UC_ARM64_REG_SP,lab.stack)
    print(f'PASS: {n} title probes, signature rejection, no double install, original prologues and return addresses.')
    verify_movie(lab,il)

def verify_movie(lab,il):
    import struct
    from unicorn.arm64_const import UC_ARM64_REG_X19,UC_ARM64_REG_X20,UC_ARM64_REG_X21,UC_ARM64_REG_D8
    cpu=lab.cpu
    work=lab.heap+lab.heap_size-0x3000
    before=bytes(cpu.mem_read(work,0x2000))
    media,other,dark,state,path=[work+n for n in (0,0x200,0x400,0x600,0x800)]
    cpu.mem_write(work,bytes(0x2000))
    clip='test/001.mp4'
    cpu.mem_write(path+16,struct.pack('<I',len(clip))+clip.encode('utf-16le'))
    cpu.mem_write(media+32,struct.pack('<Q',path))
    # The synthetic return-site entry must reserve the original AVPro frame.
    frame=lab.stack-0x60
    cpu.mem_write(frame+0x58,struct.pack('<Q',il+0x32904ac))
    def run(site,target,x19,x20,x21):
        for reg,val in [(UC_ARM64_REG_X19,x19),(UC_ARM64_REG_X20,x20),(UC_ARM64_REG_X21,x21),
                        (UC_ARM64_REG_SP,frame),(UC_ARM64_REG_D8,123),(UC_ARM64_REG_X30,lab.stop)]:
            cpu.reg_write(reg,val)
        cpu.emu_start(il+site,il+target,timeout=3000000,count=2000000)
        assert not lab.failure and cpu.reg_read(UC_ARM64_REG_PC)==il+target,hex(site)
        assert cpu.reg_read(UC_ARM64_REG_SP)==frame and cpu.reg_read(UC_ARM64_REG_D8)==123
        assert [cpu.reg_read(reg) for reg in (UC_ARM64_REG_X19,UC_ARM64_REG_X20,UC_ARM64_REG_X21)]==[x19,x20,x21]
        return cpu.reg_read(UC_ARM64_REG_X0)
    def opened(ok):
        site=0x391838c if ok else 0x3918394
        assert run(site,site+4,media,0,0)==int(ok)
    for site,resume in [(0x321bed8,0x321c078),(0x321c308,0x321c394),(0x321b820,0x321b8ac)]:
        def wait(player,skip):
            cpu.mem_write(dark+16,struct.pack('<Q',player))
            a,b=(dark,0) if site==0x321bed8 else (0,dark)
            assert run(site,resume if skip else site+4,state,a,b)==player
        wait(media,False)
        opened(False)
        wait(other,False)
        wait(media,True)
        wait(media,False)
        opened(False)
        opened(True)
        wait(media,False)
    from unicorn.arm64_const import UC_ARM64_REG_X8
    cpu.mem_write(dark+24,struct.pack('<Q',media))
    for site,callback in [(0x32904ac,0x3290544),(0x321c91c,0x321ca80)]:
        for ok in (False,True):
            opened(ok)
            cpu.reg_write(UC_ARM64_REG_X0,int(ok))
            ret=run(site,site+4 if ok else callback,state,dark,dark)
            if site==0x32904ac:assert cpu.reg_read(UC_ARM64_REG_X8)==il+0x73dc000
            else:assert ret==media
    cpu.mem_write(dark+16,struct.pack('<Q',media))
    cpu.mem_write(state+0x48,struct.pack('<Q',other))
    for ok in (False,True):
        opened(ok)
        run(0x321bdc4,0x321bdc8 if ok else 0x321c078,state,dark,0)
        assert cpu.reg_read(UC_ARM64_REG_X1)==other
    print('PASS: framework event wait, movie completion and pre-fade rejection paths.')
    # Exercise both real CreateBookAsync entry points through the original
    # skip store, then run each consumer's conditional branch.
    from unicorn.arm64_const import UC_ARM64_REG_X26
    act=work+0x1000
    cpu.mem_write(act+0x18,struct.pack('<Q',dark))
    for caller,site in [(0x2b42bbc,0x2b433f0),(0x2b435dc,0x2b43b88)]:
        def book(player,skip):
            cpu.mem_write(dark+0x50,struct.pack('<Q',player))
            cpu.mem_write(act+0x28,bytes(1))
            cpu.reg_write(UC_ARM64_REG_X26,act)
            cpu.reg_write(UC_ARM64_REG_X8,dark)
            run(site,0x2b43c20 if skip else site+4,state,0,0)
            assert bytes(cpu.mem_read(act+0x28,1))==bytes([int(skip)])
            if skip:
                run(0x2b43ff4,0x2b43ffc,state,0,act)
                run(0x2b446f8,0x2b44728,state,act,0)
        opened(False)
        book(media,False)
        cpu.mem_write(frame+0x58,struct.pack('<Q',il+caller))
        opened(False)
        book(other,False)
        book(media,True)
        book(media,False)
        opened(False)
        opened(True)
        book(media,False)
        cpu.mem_write(frame+0x58,struct.pack('<Q',il+0x32904ac))
    print('PASS: Picturebook primary and fallback skip, both consumers, isolation and successful retry.')
    # Isolate the original methods before metadata bootstrap: only the
    # null-backend branches avoid type lookups. Restore the lazy-init flags.
    flags=[il+0x7993000+x for x in (0xa91,0xaa7,0xb5d)]
    saved=[bytes(cpu.mem_read(k,1)) for k in flags]
    try:
        for k in flags:cpu.mem_write(k,bytes([1]))
        assert lab.call(il+0x39071dc,other,path,0,0,0,0,0,0)==0
        assert lab.call(il+0x39091ac,other,0)==0
        assert lab.call(il+0x39181a8,media,0)==0
        assert not lab.failure
        assert run(0x321bed8,0x321c078,state,dark,0)==media
    finally:
        for k,data in zip(flags,saved):cpu.mem_write(k,data)
    print('PASS: original AVPro Android null backend failed to open and never signalled Finished, outer Open failure reaches the original callback site.')
    # Execute the real completion delegate with the cage flag set, verifying
    # that the UI stops waiting and enables cleanup of the movie screen.
    cpu.mem_write(state+16,struct.pack('<QB',other,1))
    cpu.mem_write(other+0xa8,b'\0\1')
    lab.call(il+0x321fb50,state,0)
    assert bytes(cpu.mem_read(other+0xa8,2))==b'\1\0'
    cpu.mem_write(work,before)
    print('PASS: Global AVPro failed/successful open, 3 wait paths, per-player isolation, retry, original cage completion callback.')
