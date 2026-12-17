"""Global ARM64 _GetBytes and CheckDownloadFileSize arithmetic only.
Inputs stand in for the two JNI returns and the download manager's size.
"""
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM
from unicorn.arm64_const import *
import sys

def verify(image):
    cpu=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    cpu.mem_map(0x328e000,0x3000)
    with open(image,'rb') as f:
        f.seek(0x328e000)
        cpu.mem_write(0x328e000,f.read(0x3000))
    cpu.mem_map(0x10000,4096)
    for free,needed,expected in [(0,1,0),(12<<30,8<<30,1),(12<<30,12<<30,1),(12<<30,(12<<30)+1,0)]:
        cpu.reg_write(UC_ARM64_REG_X19,free//4096)
        cpu.reg_write(UC_ARM64_REG_X0,4096)
        cpu.emu_start(0x3290198,0x329019c,count=1)
        assert cpu.reg_read(UC_ARM64_REG_X0)==free
        cpu.reg_write(UC_ARM64_REG_X19,needed)
        cpu.reg_write(UC_ARM64_REG_SP,0x10000)
        cpu.emu_start(0x328e4f0,0x328e504,count=5)
        assert cpu.reg_read(UC_ARM64_REG_X0)==expected
    print('PASS: Global ARM64 storage arithmetic, zero, >4 GiB, equality and one byte short')
if __name__=='__main__':verify(sys.argv[1])
