"""Global IL2CPP FileShare predicate with one modeled open-file list node.
The two lock helpers are skipped in this single-threaded CPU lab only.
"""
import struct
from unicorn.arm64_const import UC_ARM64_REG_PC,UC_ARM64_REG_X30

def verify(lab, sym, text, dest, final):
    cpu=lab.cpu
    buf,node=0x1001d900,0x1001da00
    def key(name,val):
        assert lab.call(sym(name),val,buf)==0
        return bytes(cpu.mem_read(buf,16))
    alt=dest+'.second'
    final.with_name(final.name+'.second').write_bytes(final.read_bytes())
    first=lab.call(sym('open'),text(dest),0)
    second=lab.call(sym('open'),text(alt),0)
    assert first!=second and max(first,second)<0x10000
    a=key('fstat',first)
    b=key('fstat',second)
    assert a==key('stat',text('file://'+dest))==key('lstat',text(dest))
    assert b==key('stat',text(alt)) and a!=b and a!=bytes(16)
    head=lab.il_base+0x79a5678
    saved=bytes(cpu.mem_read(head,8))
    def skip_lock(cpu,*_):cpu.reg_write(UC_ARM64_REG_PC,cpu.reg_read(UC_ARM64_REG_X30))
    hooks=[lab.at(lab.il_base+x,skip_lock) for x in (0x20cbeb0,0x25539e0)]
    def allows(held,candidate):
        cpu.mem_write(node,bytes(0x50))
        cpu.mem_write(node+0x30,held)
        cpu.mem_write(head,struct.pack('<Q',node))
        cpu.mem_write(buf,candidate)
        return lab.call(lab.il_base+0x25531ec,buf,1,1)
    try:
        assert allows(bytes(16),bytes(16))==0
        assert allows(a,b)==1 and allows(b,a)==1
        assert allows(a,a)==0 and allows(b,b)==0
    finally:
        cpu.mem_write(head,saved)
        for hook in hooks:cpu.hook_del(hook)
        for fd in (first,second):assert lab.call(sym('close'),fd)==0
    assert lab.call(sym('unlink'),text(alt))==0
    print('PASS: original Global ARM64 FileShare reproduced zero-key collision. Separate files allowed, same-file exclusion preserved.')
