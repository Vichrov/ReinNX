"""Optional CPU-only regression with a user's unmodified Global 3.7.1 libunity.so.

The Switch shims and game initializers are executable ARM64 from the inputs.
Horizon TLS, an empty wait queue, and the private VM alias calls are modeled.
The test also calls Unity JNI_OnLoad on the NRO JNI bridge. With --apk the original libil2cpp initializes until the first Horizon worker creation.
The optional --boot-workers replay runs the original worker and GC protocol with modeled
Horizon scheduling. Display presentation and hardware timing require a console.
"""
import argparse
from collections import deque
import hashlib
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_BLOCK, UC_QUERY_TIMEOUT
from unicorn.arm64_const import (UC_ARM64_REG_TPIDRRO_EL0, UC_ARM64_REG_TPIDR_EL0,
    UC_ARM64_REG_X30, UC_ARM64_REG_X20, UC_ARM64_REG_X3, UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2,
    UC_ARM64_REG_SP, UC_ARM64_REG_PC, UC_ARM64_REG_CPACR_EL1)

ROOT = Path(__file__).resolve().parents[1]
GAME_SHA = '3bc0bb2434171854839f9e4da00504f4ff413e0237ecea80b8a1cbbf6c8d3c9f'
MAIN_SHA = '8669eea83da6fc1048449035c8b3ee8d615761d4808ef61a6d634d32ad2431ca'
PAGE = 4096

def phdrs(data):
    start = struct.unpack_from('<Q', data, 32)[0]
    stride, count = struct.unpack_from('<HH', data, 54)
    return [struct.unpack_from('<IIQQQQQQ', data, start + stride*i) for i in range(count)]

def load_image(cpu, base, elf, dumped):
    mem = dumped.read_bytes()
    for kind, flags, _, va, _, _, size, _ in phdrs(elf):
        if kind != 1 or not size:
            continue
        lo, hi = va & -PAGE, (va + size + PAGE-1) & -PAGE
        perm = (4 if flags & 1 else 0) | (flags & 2) | (1 if flags & 4 else 0)
        cpu.mem_map(base + lo, hi-lo, perm)
        cpu.mem_write(base + va, mem[va:va+size])

def dynamic_exports(data):
    shoff=struct.unpack_from('<Q',data,40)[0]
    ent,count=struct.unpack_from('<HH',data,58)
    sections=[struct.unpack_from('<IIQQQQIIQQ',data,shoff+i*ent) for i in range(count)]
    table=next(sh for sh in sections if sh[1]==11)
    strings=sections[table[6]]
    names=data[strings[4]:strings[4]+strings[5]]
    out={}
    for off in range(table[4],table[4]+table[5],table[9]):
        index,info,visibility,section,value,length=struct.unpack_from('<IBBHQQ',data,off)
        if section and index and info>>4 in (1,2) and (visibility & 3) in (0,3):
            end=names.index(b'\0',index)
            out[names[index:end].decode()]=value
    return out

class Lab:
    def __init__(self, path, game, symbols, nro, unity):
        self.cpu = cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.nro, self.unity, self.symbols = nro, unity, symbols
        self.rng = random.Random(151)
        self.aliases = {}
        self.peak = self.largest = self.keys = 0
        self.failure = None
        self.returns = set()
        load_image(cpu, nro, (path/'payload.elf').read_bytes(), path/'nro.mem')
        load_image(cpu, unity, game, path/'unity.mem')
        d = next(h for h in phdrs(game) if h[0] == 2)
        tags = dict(struct.iter_unpack('<QQ', game[d[2]:d[2]+d[5]]))
        count = tags[27] // 8
        self.ctors = struct.unpack('<' + 'Q'*count, cpu.mem_read(unity + tags[25], count*8))
        assert len(self.ctors) == 417 and self.ctors[123] == unity + 0xc38f4

        tls, soft, bionic = 0x10000000, 0x10001000, 0x10018000
        self.stack, self.stop = tls + 0x200000 - 16, 0x20000000
        self.heap, self.heap_size = 0x30000000, 384 << 20
        self.stack_va, self.stack_va_size = 0x200000000, 2 << 30
        self.aslr, self.aslr_size = 0x400000000, 64 << 30
        cpu.mem_map(tls, 2 << 20, 3); cpu.mem_map(self.stop, PAGE, 5)
        cpu.mem_map(self.heap, self.heap_size, 3)
        cpu.mem_write(tls + 0x1e0, struct.pack('<IIQQQ', 0x21545624, 0x40, tls+0x10000, tls+0x11000, soft))
        cpu.reg_write(UC_ARM64_REG_TPIDRRO_EL0, tls); cpu.reg_write(UC_ARM64_REG_TPIDR_EL0, bionic)
        cpu.reg_write(UC_ARM64_REG_CPACR_EL1, 3 << 20)
        def word(addr, value): cpu.mem_write(addr, struct.pack('<Q', value))
        if 'g_mainThreadHandle' in symbols: cpu.mem_write(nro+symbols['g_mainThreadHandle'],struct.pack('<I',0x40))
        word(bionic, bionic); word(bionic+40, 0x1234abcdfe00)
        align = struct.unpack('<Q', cpu.mem_read(nro+symbols['__tls_align'], 8))[0]
        td = symbols['__tdata_lma']; td_end = symbols['__tdata_lma_end']
        cpu.mem_write(soft+max(16, align), bytes(cpu.mem_read(nro+td, td_end-td)))
        word(nro+symbols['fake_heap_start'], self.heap); word(nro+symbols['fake_heap_end'], self.heap+self.heap_size)
        word(nro+symbols['g_StackRegion'], self.stack_va)
        word(nro+symbols['g_StackRegion']+8, self.stack_va+self.stack_va_size)
        word(nro+symbols['g_AslrRegion'],self.aslr);word(nro+symbols['g_AslrRegion']+8,self.aslr+self.aslr_size)
        if 'g_processHandle' in symbols:cpu.mem_write(nro+symbols['g_processHandle'],struct.pack('<I',0x581fa))
        self.leaf('__libnx_virtmem_rng', lambda *_: self.rng.getrandbits(64))
        self.leaf('svcQueryMemory', self.query)
        self.leaf('svcMapMemory', self.map_alias)
        self.leaf('svcUnmapMemory', self.unmap_alias)
        self.leaf('svcSetMemoryPermission', self.permission)
        def process_call(name,fn):
            def invoke(cpu,addr,size,data):
                proc,dst,arg,extra=(cpu.reg_read(r) for r in (UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X2,UC_ARM64_REG_X3))
                assert proc==0x581fa
                cpu.reg_write(UC_ARM64_REG_X0,fn(dst,arg,extra))
                cpu.reg_write(UC_ARM64_REG_PC,cpu.reg_read(UC_ARM64_REG_X30))
            self.at(nro+symbols[name],invoke)
        process_call('svcMapProcessCodeMemory',self.map_alias)
        process_call('svcUnmapProcessCodeMemory',self.unmap_alias)
        process_call('svcSetProcessMemoryPermission',self.permission)
        self.empty_wake = self.leaf('svcSignalProcessWideKey', lambda *_: 0)  # one thread, no waiters
        cpu.hook_add(UC_HOOK_INTR, self.interrupt)
        def request(*_): self.largest = max(self.largest, cpu.reg_read(UC_ARM64_REG_X0))
        for k in ('virtmemFindStack','virtmemFindCodeMemory'):
            if k in symbols:self.at(nro+symbols[k],request)
        key_symbol = next(k for k in ('_ZN9guestkeys6createEPiPFvPvE', '_ZL13pt_key_createPiPFvPvE') if k in symbols)
        self.at(nro+symbols[key_symbol], self.key_entry)

    def at(self, address, fn): return self.cpu.hook_add(UC_HOOK_CODE, fn, begin=address, end=address)

    def leaf(self, name, fn):
        def run(cpu, addr, size, data):
            value = fn(*(cpu.reg_read(r) for r in (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2)))
            cpu.reg_write(UC_ARM64_REG_X0, value)
            cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_X30))
        return self.at(self.nro+self.symbols[name], run)

    def query(self, info, page_info, address):
        lo, hi, kind = 0, 1 << 48, 0
        for a,b,perms in sorted(self.cpu.mem_regions()):
            if a <= address <= b:
                lo, hi, kind = a, b+1, (5 if self.heap <= address < self.heap+self.heap_size else 1)
                break
            if b < address: lo = b+1
            elif a > address:
                hi = a
                break
        self.cpu.mem_write(info, struct.pack('<QQIIIIII', lo, hi-lo, kind, 0, 0, 0, 0, 0))
        self.cpu.mem_write(page_info, bytes(4))
        return 0

    def map_alias(self, dst, src, n):
        if getattr(self,"fail_gc_map",0):
            self.fail_gc_map-=1
            self.rejected_source=src
            return 0xce01
        assert n and not (dst | src | n) % PAGE
        assert self.stack_va <= dst <= self.stack_va+self.stack_va_size-n or self.aslr <= dst <= self.aslr+self.aslr_size-n
        assert self.heap <= src <= self.heap+self.heap_size-n
        self.cpu.mem_map(dst,n,3); self.cpu.mem_write(dst,bytes(self.cpu.mem_read(src,n)))
        self.cpu.mem_protect(src,n,0)
        if self.aslr <= dst < self.aslr+self.aslr_size: self.cpu.mem_protect(dst,n,0)
        for i in range(0,n,PAGE):
            assert dst+i not in self.aliases
            self.aliases[dst+i] = src+i
        self.peak = max(self.peak,len(self.aliases)*PAGE)
        return 0

    def unmap_alias(self, dst, src, n):
        assert all(self.aliases[dst+i] == src+i for i in range(0,n,PAGE))
        self.cpu.mem_protect(src,n,3); self.cpu.mem_write(src,bytes(self.cpu.mem_read(dst,n)))
        self.cpu.mem_unmap(dst,n)
        for i in range(0,n,PAGE): del self.aliases[dst+i]
        return 0

    def permission(self, dst, n, prot):
        if not prot and getattr(self,"reject_gc_park",False):return 0xd801
        assert prot in (0,1,3) and n and not (dst % PAGE or n % PAGE)
        if self.heap <= dst <= self.heap+self.heap_size-n:
            assert not any(dst <= src < dst+n for src in self.aliases.values())
        else:
            assert all(dst+i in self.aliases for i in range(0,n,PAGE))
        self.cpu.mem_protect(dst,n,prot)
        return 0

    def interrupt(self, cpu, number, data):
        pc=cpu.reg_read(UC_ARM64_REG_PC)
        instr=struct.unpack('<I',cpu.mem_read(pc-4,4))[0]
        if instr & 0xffe0001f == 0xd4000001:
            self.failure = ('SVC',hex((instr >> 5) & 0xffff),self.describe(pc-4))
        else:
            self.failure = ('interrupt',number,hex(instr),self.describe(pc))
        cpu.emu_stop()

    def describe(self, address):
        if self.nro<=address<self.nro+(24<<20):
            offset=address-self.nro
            delta,label=min((offset-v,n) for n,v in self.symbols.items() if v<=offset)
            return f'NRO:{label}+{delta:#x}'
        if hasattr(self,'il_base') and self.il_base<=address<self.il_base+len(self.il_elf):return f'IL2CPP+{address-self.il_base:#x}'
        return f'PC {address:#x}, Unity offset {address-self.unity:#x}'

    def key_entry(self, cpu, addr, size, data):
        self.keys += 1
        lr = cpu.reg_read(UC_ARM64_REG_X30)
        if lr in self.returns: return
        self.returns.add(lr)
        def returned(cpu, addr, size, data):
            rc = cpu.reg_read(UC_ARM64_REG_X0) & 0xffffffff
            if rc:
                self.failure = ('pthread_key_create', rc)
                cpu.emu_stop()
        self.at(lr, returned)

    def call(self, addr, *args, budget=2000000):
        from unicorn.arm64_const import UC_ARM64_REG_X4,UC_ARM64_REG_X5,UC_ARM64_REG_X6,UC_ARM64_REG_X7
        assert len(args)<=8
        for reg, value in zip((UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X2,UC_ARM64_REG_X3,UC_ARM64_REG_X4,UC_ARM64_REG_X5,UC_ARM64_REG_X6,UC_ARM64_REG_X7),args):
            self.cpu.reg_write(reg,value)
        self.cpu.reg_write(UC_ARM64_REG_SP,self.stack); self.cpu.reg_write(UC_ARM64_REG_X30,self.stop)
        timeout = 300 if budget>300000000 else 75 if budget>100000000 else 30 if budget>2000000 else 3
        self.cpu.emu_start(addr,self.stop,timeout=timeout*1000000,count=budget)
        if not self.failure and self.cpu.reg_read(UC_ARM64_REG_PC) != self.stop:
            limit=f'{timeout}s' if self.cpu.query(UC_QUERY_TIMEOUT) else f'{budget} instructions'
            raise RuntimeError(f'ARM64 CPU test exceeded {limit} at {self.describe(self.cpu.reg_read(UC_ARM64_REG_PC))}')
        return self.cpu.reg_read(UC_ARM64_REG_X0)

    def verify_loopback_assets(self):
        # Exercise the actual Switch Android imports and count calls below
        # newlib against the simulated SD, including failed stat/open attempts.
        import re
        from unittest.mock import patch
        name,buf=0x10019900,0x10019b00
        def put(raw):
            self.cpu.mem_write(name,raw.encode()+bytes(1))
            return name
        def resolve(symbol):
            pc=self.call(self.nro+self.symbols['_Z11shimResolvePKc'],put(symbol))
            assert pc and not self.failure
            return pc
        fs=self.fs
        check=resolve("stat")
        files=[i for i in fs.package.infolist() if re.fullmatch('assets/bin/Data/[0-9a-f]{32}',i.filename)]
        assert files
        probes=0
        with patch.object(fs,'path',wraps=fs.path) as hits:
            for info in files[::251]:
                p='sdmc:/rein-nx/content/'+info.filename
                for ext in ('.res','.resS','.resG'):
                    assert info.filename+ext not in fs.package.NameToInfo
                    assert self.call(check,put(p+ext),buf)&0xffffffff==0xffffffff
                    assert not self.failure
                    probes+=1
            assert hits.call_count==0,("missing path reached SD",hits.call_count)
            p='sdmc:/rein-nx/content/'+files[0].filename
            for _ in range(2):
                assert self.call(check,put(p),buf)==0 and not self.failure
                assert struct.unpack('<Q',self.cpu.mem_read(buf+48,8))[0]==files[0].file_size
            assert hits.call_count==1,("duplicate real file stat",hits.call_count)
        print(f'PASS: NRO stat over {probes} Global sidecar paths, 0 SD probes. Two positive stats used one SD lookup.')
        slot=self.nro+self.symbols['_ZN8loopback5slotsE']
        saved=bytes(self.cpu.mem_read(slot,4))
        try:
            self.cpu.mem_write(slot,struct.pack('<i',37))
            for symbol in ('close','shutdown'):
                assert self.call(resolve(symbol),37,2)&0xffffffff==0xffffffff and not self.failure
                assert struct.unpack('<i',self.cpu.mem_read(0x10011000,4))[0]==9
        finally:
            self.cpu.mem_write(slot,saved)
        print('PASS: NRO resolved guest close and shutdown protect local listener with EBADF.')

    def verify(self, before, extra=None):
        for i in range(2):
            self.cpu.reg_write(UC_ARM64_REG_X0,0)
            self.call(self.nro + self.symbols['threadTlsAlloc'])
            assert self.cpu.reg_read(UC_ARM64_REG_X0) == i and self.failure is None
        # Initialize the JNI translation unit and its VM tables as on Switch.
        for name in ('_GLOBAL__sub_I__Z11nxTrackFileiPKc','_GLOBAL__sub_I_g_sh_free_calls','_GLOBAL__sub_I__Z8gamePathv'):
            if name in self.symbols:
                self.call(self.nro+self.symbols[name])
                assert not self.failure
        for prefix in ('_GLOBAL__sub_I__ZN9apkassets9configure','_GLOBAL__sub_I__ZN6bunker4open','_GLOBAL__sub_I__ZN8apkcache10setApkPath'):
            for symbol in self.symbols:
                if symbol.startswith(prefix):self.call(self.nro+self.symbols[symbol])
        jni_static=next(x for x in ('_GLOBAL__sub_I__Z14nxPlayerObjectv','_GLOBAL__sub_I__Z19jniUserDefaultsSaveb') if x in self.symbols)
        for symbol, args in [(jni_static,()),
                             ('_Z8jniSetupP11CompatLayer',(self.nro+self.symbols['_ZL5layer'],)),
                             ('_Z15jniSetUnityModeb',(1,))]:
            self.call(self.nro+self.symbols[symbol],*args)
            assert self.failure is None
        vm = struct.unpack('<Q',self.cpu.mem_read(self.nro+self.symbols['_ZL10g_vm_outer'],8))[0]
        # Populate exactly the three actually linked boot mappings for this CPU test.
        register='_Z23nxRegisterNativeLibraryPKcS0_'
        if extra and register in self.symbols:
            for file in ('libmain.so','libunity.so','libil2cpp.so'):
                n, path=0x10019100,0x10019170
                self.cpu.mem_write(n,file.encode()+bytes(1))
                self.cpu.mem_write(path,('sdmc:/rein-nx/content/lib/'+file).encode()+bytes(1))
                self.call(self.nro+self.symbols[register],n,path)
        if getattr(self,'fs',None):
            layer=self.nro+self.symbols['_ZL5layer']
            conf=0x10019400
            for i,raw in enumerate((b'sdmc:/rein-nx/content/base.apk', b'sdmc:/rein-nx/apk-cache',
                                    b'/data/user/0/com.square_enix.android_googleplay.nierspww', b'sdmc:/rein-nx/content')):
                self.cpu.mem_write(conf+i*96,raw+b'\0')
            self.cpu.mem_write(layer+240,b'sdmc:/rein-nx/content/assets\0')
            self.cpu.mem_write(layer+32,struct.pack('<QQ',conf+192,conf+192))
            self.cpu.mem_write(layer+72,bytes(8))
            self.cpu.mem_write(layer+48,struct.pack('<I',26))
            self.call(self.nro+self.symbols['_ZN9apkassets9configureEPKcS1_'],conf,conf+96)
            if '_ZN11processstat7prepareEv' in self.symbols:
                # Match libnx's main-thread descriptor to this actual emulated stack.
                self.cpu.mem_write(0x10010000+16,struct.pack('<QQ',0x10100000,0x100000))
                self.call(self.nro+self.symbols['_ZN11processstat7prepareEv'])
                main_thread='_Z19nxSetGameMainThreadv'
                if main_thread in self.symbols:self.call(self.nro+self.symbols[main_thread])
                fields=(self.fs.root/'rein-nx/apk-cache/process.stat').read_text().split()
                assert int(fields[27])==0x10200000
            restore='_ZN9apkassets14restoreManagedEPKc'
            if restore in self.symbols:
                assetpath=layer+240
                assert self.call(self.nro+self.symbols[restore],assetpath,budget=250000000)==1
                folder=self.fs.root/'rein-nx/content/assets/bin/Data/Managed'
                expected=[i for i in self.fs.package.namelist() if i.startswith('assets/bin/Data/Managed/') and not i.endswith('/')]
                for name in expected:
                    assert (folder/name.removeprefix('assets/bin/Data/Managed/')).read_bytes()==self.fs.package.read(name)
                print(f'PASS: NRO recovered the incomplete SD Managed tree; {len(expected)} packaged files verified.')
                if '_ZN8loopback5slotsE' in self.symbols:
                    self.verify_loopback_assets()
            if '_ZL10pt_getattrPvP9GuestAttr' in self.symbols:
                attr=0x10019800
                assert self.call(self.nro+self.symbols['_ZL10pt_getattrPvP9GuestAttr'],0x10010000,attr)==0
                assert struct.unpack('<QQ',self.cpu.mem_read(attr+8,16))==(0x10100000,0x100000)
                print('PASS: Bionic pthread_getattr_np returned the stack bounds of the test thread.')
            self.scanned_config=False
            def scanner(cpu,addr,size,data):
                # JNI Scanner.next() returns the same UTF-8 bytes that Unity consumes.
                self.scanner_call=True
            new_scanner=self.symbols.get('_ZL10newScannerPv')
            if new_scanner:self.at(self.nro+new_scanner,scanner)
            def got_text(cpu,addr,size,data):
                p=cpu.reg_read(UC_ARM64_REG_X1)
                if p and getattr(self,'scanner_call',False):
                    try: value=bytes(cpu.mem_read(p,len(self.fs.boot)+1))
                    except Exception: return
                    if value==self.fs.boot+b'\0':self.scanned_config=True
            self.at(self.nro+self.symbols['_ZL19s_GetStringUTFCharsPPPvS_Ph'],got_text)
        if extra:
            main, il, il_elf = extra
            self.il_base,self.il_elf=il,il_elf
            assert self.call(main+0x91c,vm,0) == 0x10006 and not self.failure
            print('PASS: original libmain JNI_OnLoad returned 0x10006 and registered NativeLoader.')
        for i, entry in enumerate(self.ctors):
            assert entry not in (0, 2**64-1)
            self.call(entry)
            if self.failure:
                if before and i == 123 and self.keys == 11 and self.failure == ('pthread_key_create',11):
                    print('Verified prior build: 123 constructors returned; ctor 123, guest key 11, EAGAIN (11).')
                    return
                raise RuntimeError(f'constructor {i}: {self.failure}')
        assert not before and self.keys == 20 and self.largest == 0x1ffff000 and self.peak == 1 << 20
        print(f'PASS: {len(self.ctors)} original Unity constructors returned, {self.keys} guest keys.')
        print(f'Largest VM reservation {self.largest} bytes; peak backing of those reservations {self.peak} bytes.')
        vm = struct.unpack('<Q',self.cpu.mem_read(self.nro+self.symbols['_ZL10g_vm_outer'],8))[0]
        # Export RVA from this SHA-pinned ELF. Verify the four registered targets
        # resolved through the production JNI bridge against the pinned release.
        if extra:
            # The host-side group lives in a separate process. Bridge only its
            # two prelinked ELF lookups; the APK NativeLoader and the NRO JNI
            # registration, public dlopen/dlsym shims and game hook execute.
            directory=0x10019200; handle=0x10019300
            self.cpu.mem_write(directory,b'sdmc:/rein-nx/content/lib\0')
            def string_at(p): return bytes(self.cpu.mem_read(p,128)).split(b'\0')[0]
            seen=[]
            def resolve_handle(path,*_):
                assert string_at(path)==b'sdmc:/rein-nx/content/lib/libunity.so'
                seen.append('open');return handle
            def resolve_symbol(h,s,*_):
                assert h==handle and string_at(s)==b'JNI_OnLoad'
                seen.append('lookup');return self.unity+0x43a950
            dlopen_hook=self.leaf('_Z9elfDlopenPKc',resolve_handle)
            dlsym_hook=self.leaf('_ZNK8LoadedSo7findSymEPKc',resolve_symbol)
            assert self.call(self.nro+self.symbols['_Z17nxLoadUnityPlayerPKc'],directory)==1
            self.cpu.hook_del(dlopen_hook); self.cpu.hook_del(dlsym_hook)
            assert not self.failure and seen==['open','lookup']
            print('PASS: original libmain NativeLoader.load opened the linked Unity and returned true.')
        else:
            assert self.call(self.unity+0x43a950,vm,0)==0x10006 and not self.failure
        assert self.call(self.nro+self.symbols['_Z14nxJniExceptionv']) == 0 and not self.failure
        entries = [('initJni','(Landroid/content/Context;)V',0x439db0),('nativeRender','()Z',0x43a0c4),
                   ('nativeRecreateGfxState','(ILandroid/view/Surface;)V',0x43a014),
                   ('nativeSendSurfaceChangedEvent','()V',0x43a078)]
        name_buf, sig_buf = 0x10019000, 0x10019050
        for method, signature, rva in entries:
            self.cpu.mem_write(name_buf,method.encode()+bytes(1))
            self.cpu.mem_write(sig_buf,signature.encode()+bytes(1))
            assert self.call(self.nro+self.symbols['_Z12nxFindNativePKcS0_'],name_buf,sig_buf) == self.unity+rva
            assert self.failure is None
        print('PASS: Unity JNI registration, no pending JNI exception, four player method addresses verified.')
        if extra:
            main, il, il_elf = extra
            d = next(h for h in phdrs(il_elf) if h[0] == 2)
            tags = dict(struct.iter_unpack('<QQ',il_elf[d[2]:d[2]+d[5]]))
            n = tags[27] // 8
            for i, (entry,) in enumerate(struct.iter_unpack('<Q', self.cpu.mem_read(il + tags[25], n*8))):
                try: self.call(entry)
                except Exception as e: raise RuntimeError(f'libil2cpp constructor {i}, PC {self.cpu.reg_read(UC_ARM64_REG_PC):x}') from e
                assert not self.failure, (i,self.failure)
            assert n == 9
            print(f'PASS: all {n} original IL2CPP constructors returned. libmain has no ELF constructors.')


    def player_init(self):
        env_addr = self.symbols['_ZL11g_jni_outer']
        env = struct.unpack('<Q', self.cpu.mem_read(self.nro+env_addr,8))[0]
        try:
            self.call(self.unity+0x439db0,env,self.nro+self.symbols['_ZL11unityPlayer'],self.nro+self.symbols['_ZL12hostActivity'],budget=60000000)
        except Exception as e:
            pc=self.cpu.reg_read(UC_ARM64_REG_PC); lr=self.cpu.reg_read(UC_ARM64_REG_X30)
            near=lambda a: min(((a-self.nro-v,n) for n,v in self.symbols.items() if self.nro+v<=a),default=(0,'??'))
            print('initJni diagnostic',str(e),f'pc={pc:#x} lr={lr:#x} nro={self.nro:#x} unity={self.unity:#x}',near(pc),near(lr))
            raise
        if self.failure: raise RuntimeError(f'initJni stopped at modeled service {self.failure}')
        assert not self.call(self.nro+self.symbols['_Z14nxJniExceptionv'])
        print('PASS: original Unity initJni returned, no pending JNI exception.')

    def surface_probe(self):
        env=struct.unpack('<Q',self.cpu.mem_read(self.nro+self.symbols['_ZL11g_jni_outer'],8))[0]
        player=self.nro+self.symbols['_ZL11unityPlayer']; surface=self.nro+self.symbols['_ZL11hostSurface']
        operations=deque(maxlen=32)
        returned=set()
        for api in ('_Z6nxMmapPvmiiil','_Z10nxMprotectPvmi','_Z8nxMunmapPvm'):
            if api not in self.symbols:continue
            def entry(cpu,addr,size,user,n=api):
                lr=cpu.reg_read(UC_ARM64_REG_X30)
                arg=[hex(cpu.reg_read(r)) for r in (UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X2,UC_ARM64_REG_X3)]
                operations.append((n,*arg,self.describe(lr)))
                if lr not in returned:
                    returned.add(lr)
                    self.at(lr,lambda cpu,*_:operations.append(('return',hex(cpu.reg_read(UC_ARM64_REG_X0)))))
            self.at(self.nro+self.symbols[api],entry)
        def c_string(pointer, size=384):
            if pointer==0:return ''
            try: raw=bytes(self.cpu.mem_read(pointer,size))
            except Exception:return '<unmapped>'
            return raw.split(b'\0',1)[0].decode('utf-8','replace')
        def java_call(cpu,addr,size,user):
            method=c_string(cpu.reg_read(UC_ARM64_REG_X2),80)
            if method not in ('findLibrary','setTitle','setMessage'):return
            va=cpu.reg_read(UC_ARM64_REG_X3)
            stack,top,_,offset,_=struct.unpack('<QQQii',cpu.mem_read(va,32))
            arg=struct.unpack('<Q',cpu.mem_read(top+offset if offset<0 else stack,8))[0]
            print('JNI',method,repr(c_string(arg)))
        self.at(self.nro+self.symbols['_ZL19s_CallObjectMethodVPPPvS_S_St9__va_list'],java_call)
        def dl_open(cpu,addr,size,user):
            print('Guest dlopen',repr(c_string(cpu.reg_read(UC_ARM64_REG_X0))))
        self.at(self.nro+self.symbols['_ZL11fake_dlopenPKci'],dl_open)
        resolver='_Z23nxRegisterNativeLibraryPKcS0_'
        if resolver in self.symbols:
            il_handle=0x10019320
            exported=dynamic_exports(self.il_elf)
            self.loaded_il=False
            self.il_lookups=set()
            self.il_calls=[]
            def load_dependency(path,*_):
                name=c_string(path)
                if name=='sdmc:/rein-nx/content/lib/libil2cpp.so':
                    self.loaded_il=True
                    return il_handle
                print('Unavailable in CPU fixture:',repr(name))
                return 0
            def find_export(handle,sym,*_):
                assert handle==il_handle
                name=c_string(sym)
                value=exported.get(name,0)
                if value:self.il_lookups.add(name)
                else:print('Missing in original ELF:',name)
                return self.il_base+value if value else 0
            self.leaf('_Z9elfDlopenPKc',load_dependency)
            self.leaf('_ZNK8LoadedSo7findSymEPKc',find_export)
            for name in ('il2cpp_init','il2cpp_set_data_dir','il2cpp_set_config_dir','il2cpp_set_temp_dir'):
                if name not in exported:continue
                def entered(cpu,addr,sz,user,n=name):
                    self.il_calls.append(n)
                    if n=='il2cpp_init': self.domain_return=cpu.reg_read(UC_ARM64_REG_X30)
                    print('Original IL2CPP call',n,repr(c_string(cpu.reg_read(UC_ARM64_REG_X0))))
                self.at(self.il_base+exported[name],entered)
        if getattr(self,'il_base',0) and '_Z5nxDupi' in self.symbols and getattr(self,'fs',None):
            def loaded_metadata(cpu,*_):
                address=cpu.reg_read(UC_ARM64_REG_X0)
                assert address, 'original IL2CPP metadata loader returned null'
                metadata=self.fs.package.read('assets/bin/Data/Managed/Metadata/global-metadata.dat')
                assert hashlib.sha256(cpu.mem_read(address,len(metadata))).digest()==hashlib.sha256(metadata).digest()
                self.mapped_metadata=True
                print('PASS: original IL2CPP returned the mapped metadata and every byte matches the APK.')
            self.at(self.il_base+0x257ef7c,loaded_metadata)
        if os.environ.get('REIN_TRACE_BOOT'):
            def trace_utf(cpu,*_):
                print("NewStringUTF",repr(c_string(cpu.reg_read(UC_ARM64_REG_X1))))
            def trace_wide(cpu,*_):
                p=cpu.reg_read(UC_ARM64_REG_X1);n=min(800,cpu.reg_read(UC_ARM64_REG_X2))
                print("NewString",repr(bytes(cpu.mem_read(p,2*n)).decode("utf-16-le","replace")))
            self.at(self.nro+self.symbols['_ZL14s_NewStringUTFPPPvPKc'],trace_utf)
            self.at(self.nro+self.symbols['_ZL11s_NewStringPPPvPKti'],trace_wide)
            def android_msg(cpu,addr,sz,user):
                fmt=c_string(cpu.reg_read(UC_ARM64_REG_X2))
                print('Android log',repr(c_string(cpu.reg_read(UC_ARM64_REG_X3)) if fmt.strip()=='%s' else fmt))
            self.at(self.nro+self.symbols['_ZL17android_log_printiPKcS0_z'],android_msg)
            for sym,reg in (('_ZL11stub_statfsPKcPv',UC_ARM64_REG_X0),('_open_r',UC_ARM64_REG_X1),
                            ('_stat_r',UC_ARM64_REG_X1),('mkdir',UC_ARM64_REG_X0)):
                if sym in self.symbols:
                    self.at(self.nro+self.symbols[sym],lambda cpu,*_,s=sym,r=reg:print(s,repr(c_string(cpu.reg_read(r)))))
        logged_waits=set()
        def waiting(cpu,addr,size,user):
            self.waiter=self.describe(cpu.reg_read(UC_ARM64_REG_X30))
            from unicorn.arm64_const import UC_ARM64_REG_X29
            fp=cpu.reg_read(UC_ARM64_REG_X29)
            frames=[]
            while fp and len(frames)<20:
                try: fp,lr=struct.unpack('<QQ',self.cpu.mem_read(fp,16))
                except Exception:break
                frames.append(self.describe(lr))
            identity=(self.waiter,tuple(frames))
            if identity in logged_waits:return
            logged_waits.add(identity)
            print('Wait chain',self.waiter,*frames,sep=' | ')
            print('IL lookups',len(getattr(self,'il_lookups',[])),sorted(getattr(self,'il_lookups',[]))[:6])
        self.at(self.nro+self.symbols['_ZL12pt_cond_waitPvS_'],waiting)
        def info(cpu,addr,size,user):
            dst,kind,process,sub=[cpu.reg_read(r) for r in (UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X2,UC_ARM64_REG_X3)]
            # APP CPU cores and memory quota observed in the Switch log.
            values={0:7,6:3343908864,7:3339825152,12:self.aslr,13:self.aslr_size,14:self.stack_va,15:self.stack_va_size}
            if kind==11 and sub<4: values[kind]=self.rng.getrandbits(64)
            if kind not in values or (kind!=11 and sub):
                self.failure=('requires Horizon GetInfo',kind,sub,self.describe(cpu.reg_read(UC_ARM64_REG_X30)))
                cpu.emu_stop();return
            cpu.mem_write(dst,struct.pack('<Q',values[kind]))
            cpu.reg_write(UC_ARM64_REG_X0,0);cpu.reg_write(UC_ARM64_REG_PC,cpu.reg_read(UC_ARM64_REG_X30))
        self.at(self.nro+self.symbols['svcGetInfo'],info)
        def exiting(cpu,addr,sz,user):
            raise RuntimeError(f"Guest exit code={cpu.reg_read(UC_ARM64_REG_X0)} from {self.describe(cpu.reg_read(UC_ARM64_REG_X30))}")
        self.at(self.nro+self.symbols['_ZL7sh_exiti'],exiting)
        self.service_boundaries = {}
        for symbol in ('svcSendSyncRequest','svcCreateThread','svcStartThread','eglCreateContext','eglSwapBuffers','svcWaitSynchronization'):
            if symbol not in self.symbols: continue
            def stop(cpu,addr,size,data,s=symbol):
                self.failure=('requires real service',s)
                cpu.emu_stop()
            self.service_boundaries[symbol] = self.at(self.nro+self.symbols[symbol],stop)
        for name,sig,argv in [('nativeRecreateGfxState','(ILandroid/view/Surface;)V',(env,player,0,surface)),
                              ('nativeSendSurfaceChangedEvent','()V',(env,player)),
                              ('nativeResume','()V',(env,player)),
                              ('nativeFocusChanged','(Z)V',(env,player,1)),
                              ('nativeRender','()Z',(env,player))]:
            a,b=0x10019000,0x10019050
            self.cpu.mem_write(a,name.encode()+bytes(1));self.cpu.mem_write(b,sig.encode()+bytes(1))
            fn=self.call(self.nro+self.symbols['_Z12nxFindNativePKcS0_'],a,b)
            if not fn: print('Unregistered:',name);continue
            if name=='nativeRender':
                history=deque(maxlen=32)
                if os.environ.get('REIN_TRACE_BLOCKS'):
                    self.cpu.hook_add(UC_HOOK_BLOCK,lambda cpu,pc,size,user:history.append(pc))
            try: ret=self.call(fn,*argv,budget=1200000000 if name=='nativeRender' else 60000000)
            except Exception as e:
                pc=self.cpu.reg_read(UC_ARM64_REG_PC);lr=self.cpu.reg_read(UC_ARM64_REG_X30)
                def label(ad):
                    dif=ad-self.nro
                    if 0 <= dif < (32<<20):
                        return min((dif-v,n) for n,v in self.symbols.items() if v<=dif)
                    return f'unity offset {ad-self.unity:#x}'
                print(f'{name}: PC {self.describe(pc)} LR {self.describe(lr)}: {e}')
                from unicorn.arm64_const import UC_ARM64_REG_X10, UC_ARM64_REG_X19
                if hasattr(self, 'il_base'):
                    from unicorn.arm64_const import UC_ARM64_REG_X21, UC_ARM64_REG_X29
                    print('Fault args:',[self.describe(v) if self.il_base <= v < self.il_base+len(self.il_elf) else hex(v)
                          for v in (self.cpu.reg_read(r) for r in (UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X21))])
                    fp=self.cpu.reg_read(UC_ARM64_REG_X29)
                    for _ in range(12):
                        try: fp,lr=struct.unpack('<QQ',self.cpu.mem_read(fp,16))
                        except Exception: break
                        print('Frame',self.describe(lr))
                print('Registers X10,X19:', [hex(self.cpu.reg_read(r)) for r in (UC_ARM64_REG_X10,UC_ARM64_REG_X19)])
                print('VM call trace:',list(operations));raise
            if self.failure:
                if self.failure[:2]==('SVC','0x1c'):
                    timeout=self.cpu.reg_read(UC_ARM64_REG_X3)
                    lr=self.describe(self.cpu.reg_read(UC_ARM64_REG_X30))
                    print(f'Horizon condition wait, timeout_ns={timeout:#x}, caller={lr}, guest={getattr(self,"waiter",None)}')
                if self.failure[0]=='SVC' and self.failure[1]=='0x26':
                    x0,x1,x2=[self.cpu.reg_read(r) for r in (UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X2)]
                    code=bytes(self.cpu.mem_read(x1,min(8,x2))).hex() if x1 and 0 < x2 < 64 else ''
                    print(f'svcBreak reason={x0:#x} payload={code} entry LR={self.describe(self.cpu.reg_read(UC_ARM64_REG_X30))}')
                    if name=='nativeRender':
                        print('Recent ARM64 blocks:',list(dict.fromkeys(self.describe(v) for v in history))[-12:])
                    raise RuntimeError('Guest or runtime abort; inspect the ARM64 trace')
                if resolver in self.symbols:
                    assert self.loaded_il and 'il2cpp_init' in self.il_lookups,(self.loaded_il,len(self.il_lookups))
                    assert self.failure[:2]!=('SVC','0x1c') or '0x310e54' not in getattr(self,'waiter','')
                    if getattr(self,'fs',None):
                        assert name=='nativeRender' and self.failure==('requires real service','svcCreateThread'), self.failure
                        assert set(('il2cpp_set_config_dir','il2cpp_set_data_dir','il2cpp_init'))<=set(self.il_calls)
                        metadata=self.fs.root/'rein-nx/save/il2cpp/Metadata/global-metadata.dat'
                        assert hashlib.sha256(metadata.read_bytes()).hexdigest()==self.metadata_sha
                        assert (metadata,0) in self.fs.files_opened
                        if any(p.name=='process.stat' and not mode for p,mode in self.fs.files_opened):
                            print('PASS: guest GC read the startstack record derived from the runtime stack.')
                        print('PASS: original IL2CPP opened the installed metadata; complete copy matches the original SHA-256.')
                    print(f'PASS: original Unity obtained {len(self.il_lookups)} distinct exports from libil2cpp.so, including il2cpp_init.')
                print(f'BOUNDARY {name}: {self.failure}. No presentation claimed.')
                if self.failure==('requires real service','svcCreateThread') and getattr(self,'fs',None):
                    if getattr(self,'workers',False):
                        from boot_workers import replay
                        self.fs.mount_prepared_assets()
                        replay(self,fn,argv)
                        return
                    # Isolate the exact manufacturer getter from the console backtrace.
                    self.failure=None
                    ptr=self.call(self.unity+0x417e8c)
                    manufacturer=c_string(ptr) if ptr else None
                    print('Original Unity manufacturer getter:',repr(manufacturer))
                    if '_ZL10buildClass' in self.symbols:
                        assert manufacturer=='Nintendo' and self.failure is None
                        result=self.call(self.nro+self.symbols['strcasecmp'],ptr,self.unity+0xed9487)
                        assert result & 0xffffffff and self.failure is None
                        print('PASS: original getter and the comparison at Unity+0x4237d0 returned.')
                    else:assert ptr==0
                    if any('guestfutex' in symbol for symbol in self.symbols):
                        # Run the two private-futex call sites in the original worker
                        # code, including its resolved syscall PLT, to their return PCs.
                        word = 0x1001e000
                        self.cpu.mem_write(word, struct.pack('<I', 17))
                        for begin, end, expected in ((0x2a8528, 0x2a8540, 0),
                                                     (0x2ad4f4, 0x2ad510, (1 << 64) - 1)):
                            self.cpu.reg_write(UC_ARM64_REG_SP, self.stack)
                            self.cpu.reg_write(UC_ARM64_REG_X1, word)
                            self.cpu.reg_write(UC_ARM64_REG_X20, word)
                            self.cpu.reg_write(UC_ARM64_REG_X3, 1)
                            self.cpu.emu_start(self.unity + begin, self.unity + end, timeout=3000000, count=2000000)
                            assert self.failure is None and self.cpu.reg_read(UC_ARM64_REG_PC) == self.unity + end
                            assert self.cpu.reg_read(UC_ARM64_REG_X0) == expected
                        errptr = self.call(self.nro + self.symbols['__errno'])
                        assert struct.unpack('<i', self.cpu.mem_read(errptr, 4))[0] == 11
                        print('PASS: original Unity FUTEX_WAKE_PRIVATE and WAIT_PRIVATE sites returned 0 and EAGAIN via the NRO.')
                    if '_ZN8guestsem4initEPNS_3SemEij' in self.symbols:
                        from unicorn.arm64_const import UC_ARM64_REG_X21
                        word=0x1001e000
                        init=self.nro+self.symbols['_ZN8guestsem4initEPNS_3SemEij']
                        # Fixture wall clock is 2s. Each deadline passed by the
                        # original IL2CPP GC caller is 1s, already expired.
                        def wall(clock, out, *_):
                            self.cpu.mem_write(out,struct.pack('<qq',2,0)); return 0
                        self.leaf('clock_gettime',wall)
                        for count in (1,0):
                            assert self.call(init,word,0,count)==0
                            sp=self.stack-256
                            self.cpu.mem_write(sp,struct.pack('<qq',1,0))
                            self.cpu.reg_write(UC_ARM64_REG_SP,sp)
                            self.cpu.reg_write(UC_ARM64_REG_X21,word)
                            self.cpu.emu_start(self.il_base+0x25b2dfc,self.il_base+0x25b2e08,timeout=3000000,count=2000000)
                            assert self.failure is None and self.cpu.reg_read(UC_ARM64_REG_PC)==self.il_base+0x25b2e08
                            assert self.cpu.reg_read(UC_ARM64_REG_X0)&0xffffffff==(0 if count else 0xffffffff)
                            if not count:
                                ptr=self.call(self.nro+self.symbols['__errno'])
                                assert struct.unpack('<i',self.cpu.mem_read(ptr,4))[0]==110
                        print('PASS: actual IL2CPP semaphore call consumed a token and returned Android ETIMEDOUT for an empty semaphore.')
                    if '_ZN9gcthreads9configureEm' in self.symbols:
                        from gc_world import verify as verify_gc_world
                        verify_gc_world(self)
                        from il2cpp_vector import verify as verify_vector
                        verify_vector(self)
                        from display_jni import verify as verify_display
                        verify_display(self)
                        from activity_jni import verify as verify_activity
                        verify_activity(self)
                        from gc_recommit import verify as verify_gc_recommit
                        verify_gc_recommit(self)
                        from egl_window_size import verify as verify_window_size
                        verify_window_size(self)
                return
            assert not self.call(self.nro+self.symbols['_Z14nxJniExceptionv'])
            print(f'RETURN {name}'+(f' = {ret & 255}' if name=='nativeRender' else ''))

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--unity', type=Path, required=True)
    parser.add_argument('--libraries', type=Path, help='directory with all original APK arm64-v8a libraries')
    parser.add_argument('--apk',type=Path,help='mount a real base APK in a temporary SD filesystem for the player test')
    parser.add_argument('--audit-output', type=Path)
    parser.add_argument('--bunker',action='store_true',help='Use the pinned Global Bunker library and matching patched APK from bunker-cache')
    parser.add_argument('--boot-workers',nargs='?',const='gc',choices=('gc','domain','render'),
                        help='continue the original worker to a GC restart, il2cpp_init return or the first graphics/service boundary')
    parser.add_argument('--player-init',action='store_true')
    parser.add_argument('--surface-probe',action='store_true')
    parser.add_argument('--build', type=Path, default=ROOT/'build')
    parser.add_argument('--prior-012', action='store_true', help='expect the 0.1.2 key allocation failure')
    args = parser.parse_args()
    unity, build = args.unity.resolve(), args.build.resolve()
    il_hash='ff5c66ad2fdaa957fa005f1957988b3277331abefcdedcdb0c82e59ba2e80522'
    meta_hash='7ae75b594082b3a603a82f68d497d6c3aea30881b94496b2c11d8de71f8321d2'
    if args.bunker:
        if not (args.apk and args.libraries):parser.error('Bunker requires its patched base.apk and 15 libraries')
        il_hash='861ef3ba2c4f62877e98950ea92c4150965501a8112bd3b98d302abeda1f5bed'
        meta_hash='d8d394028474cb70eab0be03f2adf5772d82a7bf76c29217ee14c676fd5f0cf0'
        import zipfile
        with zipfile.ZipFile(args.apk) as z:
            for n,want in [('lib/arm64-v8a/libil2cpp.so',il_hash),('assets/bin/Data/Managed/Metadata/global-metadata.dat',meta_hash)]:
                with z.open(n) as f: assert hashlib.file_digest(f,'sha256').hexdigest()==want
        print('BUNKER ABI: using hash-verified patched Global code and matching metadata in the CPU lab.')
    game = unity.read_bytes()
    if hashlib.sha256(game).hexdigest() != GAME_SHA: parser.error('expected original Global 3.7.1 libunity.so')
    sdk = Path(os.environ.get('DEVKITPRO','/opt/devkitpro'))
    nm_tool = Path(os.environ.get('DEVKITA64',sdk/'devkitA64'))/'bin/aarch64-none-elf-nm'
    elf = build/'rein-nx.elf'
    nm_text = subprocess.check_output([nm_tool,elf],text=True)
    symbols = {x[2]:int(x[0],16) for line in nm_text.splitlines() if len(x:=line.split()) == 3}
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp); payload = p/'payload.elf'
        subprocess.run([sys.executable,ROOT/'tests/nro_payload.py',elf,build/'rein-nx.nro',payload],check=True)
        subprocess.run([os.environ.get('ZIG','zig'),'c++','-target','aarch64-linux-musl','-static','-std=c++17','-O1',
                        'native/image.cpp','tests/map_linux.cpp','tests/ctor_images.cpp','-o',p/'snapshot'],cwd=ROOT,check=True)
        r = symbols['_Z11shimResolvePKc']; f = symbols['_Z19shimResolveFallbackPKc']
        if args.libraries:
            libs = args.libraries.resolve()
            for name,digest in [('libil2cpp.so',il_hash),
                                ('libmain.so',MAIN_SHA),('libunity.so',GAME_SHA)]:
                with (libs/name).open('rb') as src: assert hashlib.file_digest(src,'sha256').hexdigest() == digest
            cmd=[os.environ.get('QEMU_AARCH64','qemu-aarch64'),p/'snapshot',payload,f'{r:x}',f'{f:x}',
                 '--suite',p,*sorted(libs.glob('*.so'))]
            result=subprocess.run(cmd,timeout=120)
            if args.audit_output: args.audit_output.write_bytes((p/'audit.txt').read_bytes())
            result.check_returncode()
            nro,main,u,il=(int(x,16) for x in (p/'bases.txt').read_text().split())
            (p/'libunity.so.mem').rename(p/'unity.mem')
            lab=Lab(p,game,symbols,nro,u)
            il_elf=(libs/'libil2cpp.so').read_bytes()
            load_image(lab.cpu,main,(libs/'libmain.so').read_bytes(),p/'libmain.so.mem')
            load_image(lab.cpu,il,il_elf,p/'libil2cpp.so.mem')
            print('ARM64 APK laboratory: original three linked boot libraries, simulated Horizon services.')
            if args.apk:
                from horizon_files import FileServices
                lab.fs=FileServices(lab,p/'sd',args.apk.resolve(),libs)
            lab.metadata_sha=meta_hash
            lab.workers=args.boot_workers
            if args.boot_workers:
                if not args.apk or not args.surface_probe: parser.error('--boot-workers requires --apk and --surface-probe')
                addr=nro+symbols['g_syscallHints']
                lab.cpu.mem_write(addr,struct.pack('<Q',3<<50))
                lab.call(nro+symbols['_ZN9gcthreads9configureEm'],il+0x254d094)
                lab.call(nro+symbols['_ZN9gcthreads13attachCurrentEv'])
            try:
                lab.verify(False,(main,il,il_elf))
                if args.bunker and "nxTraceTitle" in symbols:
                    from title_trace import verify as verify_title
                    verify_title(lab,il)
                if args.player_init or args.surface_probe:
                    lab.player_init()
                    if args.apk:
                        assert lab.scanned_config,'original Unity did not read expected boot.config via Java'
                        print(f'PASS: original Unity received all {len(lab.fs.boot)} boot.config bytes through JNI Scanner.')
                if args.surface_probe: lab.surface_probe()
            finally:
                if args.apk: lab.fs.shutdown()
            return
        bases = subprocess.check_output([os.environ.get('QEMU_AARCH64','qemu-aarch64'),p/'snapshot',payload,
                                         f'{r:x}',f'{f:x}',unity,p/'nro.mem',p/'unity.mem'],text=True,timeout=20)
        nro, u = (int(x,16) for x in bases.split())
        print('Global 3.7.1 ARM64 CPU lab; two preoccupied native TLS keys, modeled Horizon services.')
        Lab(p,game,symbols,nro,u).verify(args.prior_012)

if __name__ == '__main__': main()
