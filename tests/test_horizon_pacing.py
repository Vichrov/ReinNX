"""Run the pinned build's ARM64 pacing decision and original Unity branches."""
import hashlib
from pathlib import Path
import sys
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_X0

def verify(nro, unity):
    assert hashlib.sha256(unity).hexdigest() == '3bc0bb2434171854839f9e4da00504f4ff413e0237ecea80b8a1cbbf6c8d3c9f'
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    game = 0x40000000
    cpu.mem_map(game+0xb8000,4096)
    cpu.mem_write(game+0xb8000,unity[0xb8000:0xb9000])
    cpu.mem_map(game+0x412000, 4096)
    cpu.mem_write(game+0x412000, unity[0x412000:0x413000])
    cpu.mem_map(game+0x12be000,4096)
    def branch(offset, instructions, destination):
        cpu.emu_start(game+offset,game+0x413000,count=instructions)
        assert cpu.reg_read(UC_ARM64_REG_PC)==game+destination
    branch(0x412a7c,3,0x412a88)
    # Locate the release compiler's two byte stores and the base calculation.
    stores=bytes.fromhex('01c00b3901801439')
    assert nro.count(stores)==1
    end=nro.index(stores)+8
    begin=nro.rindex(bytes.fromhex('01009cd2'),end-64,end)
    cpu.mem_map(0x10000,4096)
    cpu.mem_write(0x10000,nro[begin:end])
    cpu.reg_write(UC_ARM64_REG_X0,game)
    cpu.emu_start(0x10000,0x10000+end-begin)
    assert cpu.mem_read(game+0x12be520,1)==b'\x01'
    branch(0x412a7c,3,0x412b2c)
    branch(0x412a20,3,0x412a40)
    branch(0x412a40,3,0xb85d0)
    print('PASS: shipped NRO selected Unity device fallback; original ARM64 skipped Swappy initialization and branched to eglSwapBuffers PLT. No display modeled.')

if __name__=='__main__':
    verify(*(Path(f).read_bytes() for f in sys.argv[1:]))
