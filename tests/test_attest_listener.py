"""Global ARM64 onResult, with already-resolved metadata slots and a synthetic delegate.
Stop before Action.Invoke. No runtime initialization or game files included.
"""
import hashlib,struct,sys
from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_SP,UC_ARM64_REG_PC
with open(sys.argv[1],'rb') as f:
    assert hashlib.file_digest(f,'sha256').hexdigest()=='861ef3ba2c4f62877e98950ea92c4150965501a8112bd3b98d302abeda1f5bed'
    f.seek(0)
    elf=ELFFile(f)
    for symbol in ('thread_current','gchandle_get_target','object_get_class','class_get_name','class_get_method_from_name','method_get_param','type_get_type','string_new','runtime_invoke','format_stack_trace'):
        assert elf.get_section_by_name('.dynsym').get_symbol_by_name('il2cpp_'+symbol),symbol
    start=0x361614c
    f.seek(next(elf.address_offsets(start)))
    code=f.read(0xb4)
u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
for addr in (0x3616000,0x7991000,0x7347000,0x7272000,0x729c000,0x100000,0x101000,0x4a67000):
    u.mem_map(addr,4096)
u.mem_write(start,code)
def put(addr,v):u.mem_write(addr,struct.pack('<Q',v))
for a in (0x7991b71,0x7991b8a):u.mem_write(a,b'\1')
for a,v in [(0x73474d8,0x100000),(0x72721f0,0x100010),(0x100010,0x100100),
            (0x1001b8,0x100200),(0x100320,0x100400),(0x729c1c0,0x100500)]:put(a,v)
u.reg_write(UC_ARM64_REG_SP,0x102000)
u.reg_write(UC_ARM64_REG_X0,0x100300)
u.reg_write(UC_ARM64_REG_X1,0x100600)
u.emu_start(start,0x4a67720,count=64)
assert u.reg_read(UC_ARM64_REG_PC)==0x4a67720
assert u.reg_read(UC_ARM64_REG_X0)==0x100400 and u.reg_read(UC_ARM64_REG_X1)==0x100600
assert struct.unpack('<Q',u.mem_read(0x100200,8))[0]==0x100600
print('PASS: Global IL2CPP exports and original AttestListener.onResult report storage and delegate handoff.')
