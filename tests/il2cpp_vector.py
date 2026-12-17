"""Global IL2CPP vector growth via its original aligned-realloc callback."""
import struct

def verify(lab):
    cpu=lab.cpu
    vec=0x1001a000
    cpu.mem_write(vec,bytes(24))
    for i in range(40):
        slot=lab.call(lab.il_base+0x259ce00,vec)
        base,count,capacity=struct.unpack('<QQQ',cpu.mem_read(vec,24))
        assert base and slot==base+i*8 and count==i+1 and capacity>=count,(i,slot,count,capacity)
        if i:
            values=struct.unpack('<'+'Q'*i,cpu.mem_read(base,8*i))
            assert values==tuple(range(1,i+1))
        cpu.mem_write(slot,struct.pack('<Q',i+1))
    print('PASS: original IL2CPP vector appended 40 pointers using the NRO allocator, preserving every prior value.')
