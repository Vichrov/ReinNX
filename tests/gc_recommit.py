"""Exercise the compiled Switch VM, including modeled kernel rejections."""
def verify(lab):
    def call(name,*args):
        result=lab.call(lab.nro+lab.symbols[name],*args)
        assert not lab.failure
        return result
    page=4096
    def mapping(ptr,size,prot,flags):
        return call('_Z6nxMmapPvmiiil',ptr,size,prot,flags,0xffffffffffffffff,0)
    def protect(ptr,size,prot):
        return call('_Z10nxMprotectPvmi',ptr,size,prot)&0xffffffff
    def unmap(ptr,size):
        assert not call('_Z8nxMunmapPvm',ptr,size)
    saved=len(lab.aliases)
    a=mapping(0,page*4,3,0x22)
    assert a in lab.aliases
    b=a+page
    src=lab.aliases[b]
    lab.cpu.mem_write(a,b'X'*(4*page))
    assert mapping(b,page*2,0,0x32)==b
    assert lab.aliases[b]==src
    assert any(lo<=b<=hi and not perm for lo,hi,perm in lab.cpu.mem_regions())
    assert protect(b,page,3)==0 and lab.aliases[b]==src
    assert bytes(lab.cpu.mem_read(a,2*page))==b'X'*page+bytes(page)
    assert bytes(lab.cpu.mem_read(a+page*3,page))==b'X'*page
    # Second page remains parked until final unmap.
    for _ in range(8):
        lab.cpu.mem_write(b,b'Y'*page)
        assert mapping(b,page,0,0x32)==b
        assert protect(b,page,3)==0 and lab.aliases[b]==src
        assert not any(lab.cpu.mem_read(b,page))
    lab.reject_gc_park=True
    assert mapping(b,page,0,0x32)==b and b not in lab.aliases
    lab.reject_gc_park=False
    lab.fail_gc_map=1
    assert protect(b,page,3)==0 and lab.aliases[b]!=lab.rejected_source
    assert not any(lab.cpu.mem_read(b,page))
    unmap(a,page*4)
    assert len(lab.aliases)==saved
    a=mapping(0,page,0,0x22)
    lab.fail_gc_map=2
    assert protect(a,page,3)==0xffffffff and not lab.fail_gc_map and a not in lab.aliases
    assert protect(a,page,3)==0
    unmap(a,page)
    assert len(lab.aliases)==saved
    print('PASS: NRO GC park, split, repeated zeroing, adjacent bytes, unmap, fallback, 0xce01 retry and double failure.')
    # Global 3.7.1: original GC allocation, discard and recommit via PLT.
    il=lab.il_base
    assert not call('nxConfigureGc',il,0x25b2558)
    assert call('nxConfigureGc',il,0x25b255c)==1
    state={}
    for off,value,width in [(0x79a62d0,page,8),(0x79a6ae0,0,4),(0x79a6b00,0,8),(0x7a9fa20,0,8)]:
        state[off]=bytes(lab.cpu.mem_read(il+off,width))
        lab.cpu.mem_write(il+off,value.to_bytes(width,'little'))
    lab.fail_gc_map=1
    a=lab.call(il+0x25b2500,5*page)
    assert not lab.failure and lab.heap<=a<lab.heap+lab.heap_size and a not in lab.aliases and lab.fail_gc_map==1,hex(a)
    lab.cpu.mem_write(a,b'X'*(5*page))
    for _ in range(8):
        lab.call(il+0x25a8b38,a+page,page*3)
        assert not lab.failure and any(lo<=a+page<=hi and not perm for lo,hi,perm in lab.cpu.mem_regions())
        lab.call(il+0x25a8e08,a+page,page*3)
        assert not lab.failure and bytes(lab.cpu.mem_read(a,5*page))==b'X'*page+bytes(page*3)+b'X'*page
        lab.cpu.mem_write(a+page,b'Y'*(3*page))
    assert protect(a+page,page,0)==0 and protect(a+page,page,3)==0 and bytes(lab.cpu.mem_read(a+page,page))==b'Y'*page
    assert lab.fail_gc_map==1
    lab.fail_gc_map=0
    unmap(a,page*5)
    assert len(lab.aliases)==saved
    for off,value in state.items():lab.cpu.mem_write(il+off,value)
    print('PASS: original IL2CPP GC allocator, 8 x 12 KiB discard/recommit, adjacent bytes, normal mprotect, no alias calls.')
