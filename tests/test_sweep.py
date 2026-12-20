"""Run the Global Unity sweep loop with its actual instructions on synthetic tables."""
from pathlib import Path
import hashlib, re, struct, sys
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UcError
from unicorn.arm64_const import UC_ARM64_REG_X8, UC_ARM64_REG_X9, UC_ARM64_REG_X10, UC_ARM64_REG_X11, UC_ARM64_REG_X12, UC_ARM64_REG_X20, UC_ARM64_REG_SP

raw=Path(sys.argv[1]).read_bytes()
assert hashlib.sha256(raw).hexdigest()=='3bc0bb2434171854839f9e4da00504f4ff413e0237ecea80b8a1cbbf6c8d3c9f'
src=(Path(__file__).parents[1]/'native/image.cpp').read_text()
h=2166136261
for b in raw[0x3189b8:0x318ad4]:h=((h^b)*16777619)&0xffffffff
assert ('fingerprint!=0x%08xu'%h) in src
words=re.findall('0x([a-f0-9]+)u',src.split('guard[]={')[1].split('};')[0])
again=int(re.search('again=0x([a-f0-9]+)u',src)[1],16)
def run(rows,capacity,patched=True):
    cpu=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    cpu.mem_map(0x318000,4096)
    cpu.mem_write(0x318000,raw[0x318000:0x319000])
    if patched:
        cpu.mem_write(0x3189b8,struct.pack('<20I',*(int(x,16) for x in words)))
        cpu.mem_write(0x318ad0,struct.pack('<I',again))
    size=24*len(rows)
    base=0x1000000
    cpu.mem_map(base,0x600000)
    sp=0x1500000
    out=0x1300000
    cpu.mem_write(base,b''.join(struct.pack('<QQQ',*r) for r in rows))
    cpu.mem_write(sp+248,struct.pack('<Q',capacity))
    cpu.mem_write(sp+232,struct.pack('<Q',out))
    cpu.mem_write(sp+8,struct.pack('<Q',sp))
    for k,v in [(UC_ARM64_REG_X8,base+size),(UC_ARM64_REG_X12,base),(UC_ARM64_REG_X20,capacity),(UC_ARM64_REG_SP,sp)]:
        cpu.reg_write(k,v)
    cpu.mem_write(0x123c000+1728,struct.pack('<Q',sp))
    cpu.emu_start(0x3189a4,0x318ad4,count=10000000)
    assert cpu.reg_read(UC_ARM64_REG_X9)<=capacity
    n=struct.unpack('<Q',cpu.mem_read(sp+248,8))[0]
    assert not any(cpu.mem_read(out+16*capacity,16))
    return bytes(cpu.mem_read(out,16*n))
valid=(3,5,0x1500100)
bad=(1,3,0x800054c3cc3890)
assert run([valid]*3,3)==run([valid]*3,3,False)
assert run([bad,(9,0xffffffff,0),(0xffffffff,3,0),valid],4)==run([valid],1)
assert run([bad],1)==b''
assert run([valid],0)==b''
rows=[valid]*0x1aa62+[bad]
try:run(rows,0x1aa4d,False)
except UcError as e:assert 'READ_UNMAPPED' in str(e)
else:raise AssertionError('stock loop should fault')
assert len(run(rows,0x1aa4d))==16*0x1aa4d
print('PASS: original crash path, bounded sweep, shorter table, invalid entries, normal equivalence')
