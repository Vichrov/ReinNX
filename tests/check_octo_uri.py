"""Verify the Global Octo local URL prefix, indirections and call targets.
Run with the patched libil2cpp.so and matching global-metadata.dat.
Does not initialize IL2CPP or claim a completed request.
"""
import hashlib,struct,sys
from pathlib import Path
from elftools.elf.elffile import ELFFile
from capstone import Cs,CS_ARCH_ARM64,CS_MODE_ARM
lib,meta=map(Path,sys.argv[1:])
d=meta.read_bytes()
assert hashlib.sha256(d).hexdigest()=='d8d394028474cb70eab0be03f2adf5772d82a7bf76c29217ee14c676fd5f0cf0'
with lib.open('rb') as f:
    assert hashlib.file_digest(f,'sha256').hexdigest()=='861ef3ba2c4f62877e98950ea92c4150965501a8112bd3b98d302abeda1f5bed'
    f.seek(0)
    elf=ELFFile(f)
    segments=[s.header for s in elf.iter_segments() if s.header.p_type=='PT_LOAD']
    def fetch(va,n):
        s=next(s for s in segments if s.p_vaddr<=va and va+n<=s.p_vaddr+s.p_filesz)
        f.seek(s.p_offset+va-s.p_vaddr)
        return f.read(n)
    def ptr(va):return struct.unpack('<Q',fetch(va,8))[0]
    start=0x438acb8
    cs=Cs(CS_ARCH_ARM64,CS_MODE_ARM)
    cs.detail=True
    instructions={i.address:i for i in cs.disasm(fetch(start,0x158),start)}
    page=instructions[start].operands[1].imm
    disp=instructions[start+4].operands[1].mem.disp
    slot=ptr(page+disp)
    uses=ptr(0x7239290+24)
    indices={b&0x1fffffff for a,b in struct.iter_unpack('<II',d[18844140:21723332])
             if b>>29==5 and ptr(uses+8*a)==slot}
    assert indices=={20936}
    length,offset=struct.unpack_from('<II',d,264+8*indices.pop())
    prefix=d[187000+offset:187000+offset+length]
    assert prefix==b'file://'
    for pos,dest in [(0x438accc,0x440cbb0),(0x438ad48,0x5406260),(0x438adc4,0x5406e94),(0x438adf4,0x539ee10)]:
        op=instructions[pos]
        assert op.mnemonic=='bl' and op.operands[0].imm==dest
    print('PASS: Global Octo file:// literal, Concat and audio, texture and generic UnityWebRequest call sites.')
