"""Replay the Global 3.7.1 GC discard routine with the host build of the VM shim."""
import ctypes as C
import sys
import struct
from pathlib import Path
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X30, UC_ARM64_REG_SP, UC_ARM64_REG_PC

game = Path(sys.argv[1]).read_bytes()
shim = C.CDLL(sys.argv[2])
mapping = getattr(shim, '_Z6nxMmapPvmiiil')
mapping.argtypes = [C.c_void_p, C.c_size_t, C.c_int, C.c_int, C.c_int, C.c_int64]
mapping.restype = C.c_void_p
region = mapping(None, 12288, 3, 0x22, -1, 0)
assert region and region != C.c_void_p(-1).value
C.memset(region, 42, 12288)
cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
start = 0x25a8b38
page = start & ~4095
phoff = struct.unpack_from('<Q', game, 32)[0]
stride, count = struct.unpack_from('<HH', game, 54)
for i in range(count):
    typ, _, off, va, _, length, _, _ = struct.unpack_from('<II6Q', game, phoff + i*stride)
    if typ == 1 and va <= page and page + 4096 <= va + length:
        cpu.mem_map(page, 4096)
        cpu.mem_write(page, game[off+page-va:off+page-va+4096])
        break
else:
    raise ValueError('GC routine unavailable')
for addr in (0x79a6000, 0x7a9f000, 0x10000, 0x20cb000):
    cpu.mem_map(addr, 4096)
cpu.mem_write(0x79a62d0, struct.pack('<Q',4096))
cpu.reg_write(UC_ARM64_REG_SP, 0x11000)
cpu.reg_write(UC_ARM64_REG_X30, 0x10000)
cpu.reg_write(UC_ARM64_REG_X0, region+1)
calls = []
def mmap_plt(uc, pc, size, data):
    args = [uc.reg_read(UC_ARM64_REG_X0+i) for i in range(6)]
    assert args == [region+4096,4096,0,0x32,0xffffffff,0] or args == [region+4096,4096,0,0x32,0xffffffffffffffff,0]
    calls.append(mapping(*args))
    uc.reg_write(UC_ARM64_REG_X0, calls[-1])
    uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_X30))
cpu.hook_add(UC_HOOK_CODE,mmap_plt,begin=0x20cb6a0,end=0x20cb6a0)
cpu.reg_write(UC_ARM64_REG_X1,8191)
cpu.emu_start(start, 0x10000, count=128)
assert calls == [region+4096] and cpu.reg_read(UC_ARM64_REG_PC)==0x10000
assert struct.unpack('<Q',cpu.mem_read(0x7a9fa20,8))[0]==4096
protect = getattr(shim,'_Z10nxMprotectPvmi')
protect.argtypes = [C.c_void_p,C.c_size_t,C.c_int]
assert protect(region+4096,4096,3)==0
assert C.string_at(region,12288)==b'*'*4096+bytes(4096)+b'*'*4096
print('PASS: original IL2CPP GC retires one page, returns normally, neighbors retained, recommit zero-filled (host VM backend)')
