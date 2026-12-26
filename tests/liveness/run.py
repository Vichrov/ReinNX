"""Private, offline fault injection. No library data leaves the test process."""
import struct,sys
from unicorn import *
from unicorn.arm64_const import *
from elftools.elf.elffile import ELFFile
q=lambda *x:struct.pack('<%dQ'%len(x),*x)
for src in sys.argv[1:]:
 for patched in [False,True]:
    uc=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    lib=0x10000000
    uc.mem_map(lib+0x257d000,0x2000)
    uc.mem_map(lib+0x2595000,0x1000)
    with open(src,'rb') as f:
        for i,n in [(0x257d000,8192),(0x2595000,4096)]:
            f.seek(i)
            uc.mem_write(lib+i,f.read(n))
    uc.mem_map(0x20000000,0x1000000)
    with open('test.elf','rb') as f:
        elf=ELFFile(f)
        for seg in elf.iter_segments():
            if seg['p_type']=='PT_LOAD':
                uc.mem_write(seg['p_vaddr'],seg.data())
        apply=elf.header['e_entry']
    uc.mem_map(0x30000000,0x10000)
    stop=0x30000800
    def call(pc,*args):
        uc.reg_write(UC_ARM64_REG_SP,0x3000fff0)
        uc.reg_write(UC_ARM64_REG_LR,stop)
        for i,a in enumerate(args):uc.reg_write(UC_ARM64_REG_X0+i,a)
        uc.emu_start(pc,stop,count=200000)
        assert uc.reg_read(UC_ARM64_REG_PC)==stop
        return uc.reg_read(UC_ARM64_REG_X0)
    if patched: assert call(apply,lib,)==1
    # Stub only the host callbacks, GC start/stop and a failing allocator.
    ret=bytes.fromhex('c0035fd6')
    uc.mem_map(lib+0x25bb000,4096)
    uc.mem_map(lib+0x25c3000,4096)
    uc.mem_write(lib+0x25bb360,bytes.fromhex('000080d2')+ret)
    for a in [0x25c35e4,0x25c35e8]:uc.mem_write(lib+a,ret)
    cb=0x30000900
    uc.mem_write(cb,ret)
    state,vec,inner,root,object1=0x30001000,0x30001100,0x30001200,0x30001300,0x30001400
    uc.mem_write(state,q(0,vec,0,inner,0,0,0,cb,cb))
    uc.mem_write(vec,q(0,0,0))
    uc.mem_write(inner,q(0,0,0))
    readq=lambda a:struct.unpack('<Q',uc.mem_read(a,8))[0]
    if patched:
        call(lib+0x257d4a8,vec,4000)
        call(lib+0x257d4a8,inner,1000)
        root=readq(vec)
        assert root and readq(inner)!=root and readq(vec+16)==1048576
    # Exercise the rare move path inside the original ARM64 re-mark loop.
    # Free the other pool and reduce the logical capacity to force growth.
    if patched:call(lib+0x257d578,inner)
    uc.mem_write(root,q(object1))
    uc.mem_write(object1,q(0xabcd0001))
    uc.mem_write(vec,q(root,1,1))
    try:call(lib+0x257dbbc,state,vec)
    except UcError as ex:
        assert not patched and ex.errno==UC_ERR_READ_UNMAPPED
        pc=uc.reg_read(UC_ARM64_REG_PC)-lib
        assert pc==0x257dc48 and readq(vec)==0
        print(src,'original reproduces null read at',hex(pc))
    else:
        assert patched and readq(vec) and readq(readq(vec))==object1
        assert readq(object1)==0xabcd0001
        call(lib+0x257d578,vec)
        assert readq(vec)==0
        print(src,'rc2 AArch64 reserve, move, re-mark and destruction PASS')
