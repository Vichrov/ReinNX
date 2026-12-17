"""Global ARM64 onBillingSetupFinished after the first response-code getter.
Model the interface slot and delegate objects only, stop before delegate Invoke.
"""
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM
from unicorn.arm64_const import *
import struct,sys

def branch(path,code):
    cpu=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    cpu.mem_map(0x3bb9000,4096)
    with open(path,'rb') as f:
        f.seek(0x3bb9000)
        cpu.mem_write(0x3bb9000,f.read(4096))
    cpu.mem_map(0x10000,0x10000)
    cpu.mem_map(0x7271000,4096)
    def q(addr,val):cpu.mem_write(addr,struct.pack('<Q',val))
    q(0x10000,0x11000)
    q(0x110b0,0x12000)
    cpu.mem_write(0x11126,b'\x01\0')
    q(0x12000,0x13000)
    q(0x14000,0x13000)
    q(0x11130,0x15000)
    cpu.mem_write(0x15000,struct.pack('<II',0x52800000+(code<<5),0xd65f03c0))
    q(0x16020,0x18000)
    q(0x16028,0x19000)
    q(0x72716b0,0x17000)
    for r,v in [(UC_ARM64_REG_X0,code),(UC_ARM64_REG_X19,0x10000),(UC_ARM64_REG_X20,0x16000),
                (UC_ARM64_REG_X21,0x14000),(UC_ARM64_REG_SP,0x1a000)]:cpu.reg_write(r,v)
    target=0x4a6272c if code else 0x462da40
    cpu.mem_map(target&~4095,4096)
    cpu.emu_start(0x3bb9ea8,target,count=90)
    assert cpu.reg_read(UC_ARM64_REG_PC)==target
    assert cpu.reg_read(UC_ARM64_REG_X0)==(0x19000 if code else 0x18000)
    assert cpu.reg_read(UC_ARM64_REG_X1)==code
if __name__=='__main__':
    for code in (3,0):branch(sys.argv[1],code)
    print('PASS: Global IL2CPP BillingClientStateListener dispatches 3 to error delegate and 0 to success.')
