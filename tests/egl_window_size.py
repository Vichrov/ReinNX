"""Global 3.7.1 EGL import against the shipped NRO, with modeled driver responses."""
import struct
from unicorn.arm64_const import UC_ARM64_REG_X3

def verify(lab):
    cpu=lab.cpu
    def ptr(name): return lab.nro+lab.symbols[name]
    def u32(addr,value): cpu.mem_write(addr,struct.pack('<I',value))
    native, surface, out=0x1001e000,0x1001e080,0x1001e100
    layer=ptr('_ZL5layer')
    saved=bytes(cpu.mem_read(layer+216,8))
    cpu.mem_write(layer+216,struct.pack('<Q',native))
    raw,success,size=0,1,(1280,720)
    def driver(*_):
        if success: u32(cpu.reg_read(UC_ARM64_REG_X3),raw)
        return success
    def dimensions(window,w,h):
        assert window==native
        u32(w,size[0]); u32(h,size[1]); return 0
    hooks=[lab.leaf('eglQuerySurface',driver),lab.leaf('nwindowGetDimensions',dimensions),
           lab.leaf('eglCreateWindowSurface',lambda *_:surface),lab.leaf('eglDestroySurface',lambda *_:1)]
    try:
        assert lab.call(ptr('_ZL24w_eglCreateWindowSurfacePvS_S_PKi'),1,2,native,0)==surface
        cpu.mem_write(out+16,b'eglQuerySurface\0')
        assert lab.call(ptr('_ZL19w_eglGetProcAddressPKc'),out+16)==ptr('_ZL17w_eglQuerySurfacePvS_iPi')
        def check(s,attr,expected):
            u32(out,777)
            assert lab.call(lab.unity+0xb8210,1,s,attr,out)==success and lab.failure is None
            assert struct.unpack('<I',cpu.mem_read(out,4))[0]==expected
        for size in [(1280,720),(960,540)]:
            check(surface,0x3057,size[0]); check(surface,0x3056,size[1])
        check(surface+1,0x3057,0); check(surface,0x3028,0)
        raw=640; check(surface,0x3057,640)
        success=0; check(surface,0x3057,777)
        success,raw=1,0
        destroy=next(k for k in lab.symbols if 'w_eglDestroySurface' in k)
        assert lab.call(ptr(destroy),1,surface)==1
        check(surface,0x3057,0)
        print('PASS: Global Unity EGL import and dynamic lookup use NRO adapter; both window sizes, driver errors, other surfaces/attributes, and destruction verified with modeled Horizon/EGL.')
    finally:
        cpu.mem_write(layer+216,saved)
        for hook in hooks: cpu.hook_del(hook)
