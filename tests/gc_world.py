"""Original Global stop/scan/start ARM64 against linked NRO; only the Horizon scheduler is modeled."""
import struct
from unicorn.arm64_const import (UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_ARM64_REG_X1,
                                UC_ARM64_REG_X19, UC_ARM64_REG_TPIDRRO_EL0)


def verify(lab):
    cpu, il = lab.cpu, lab.il_base
    arena = 0x50000000
    cpu.mem_map(arena, 0x80000, 3)
    def put(addr, fmt, *values):
        cpu.mem_write(addr, struct.pack('<' + fmt, *values))
    def get(addr, fmt='Q'):
        return struct.unpack('<' + fmt, cpu.mem_read(addr, struct.calcsize('<' + fmt)))[0]
    def nro(name):
        return lab.nro + lab.symbols[name]
    def call(addr, *args):
        value = lab.call(addr, *args)
        assert not lab.failure, (lab.failure, hex(cpu.reg_read(UC_ARM64_REG_PC)))
        return value
    def bucket(t):
        h = ((t >> 8) ^ t) & 0xffffffff
        return il + 0x79a6b28 + 8*((h ^ (h >> 16)) & 255)
    main_tls = cpu.reg_read(UC_ARM64_REG_TPIDRRO_EL0)
    main = get(main_tls + 0x1e8)
    hints = nro('g_syscallHints')
    put(hints, 'Q', get(hints) | (3 << 50))
    call(nro('_ZN9gcthreads9configureEm'), il + 0x254d094)
    call(nro('_ZN9gcthreads13attachCurrentEv'))
    # Start with a collector thread and two Bionic identities on native stacks.
    cpu.mem_write(il + 0x79a6b28, bytes(256*8))
    def add_record(addr, tid, high):
        put(addr, 'QQQQBB6xQ', get(bucket(tid)), tid, 0, 0, 4 if tid==main else 0, 0, high)
        put(bucket(tid), 'Q', addr)
    add_record(arena, main, 0)
    put(il + 0x79a6ac0, 'Q', lab.stack + 16)
    put(il + 0x79a6b20, 'I', 1)
    put(il + 0x7984b38, 'I', 0)  # original eager stack marker reads each root immediately
    put(il + 0x7984e14, 'II', 30, 29)
    epoch_ptr, ack = il + 0x79a6b08, il + 0x7cb1e68
    put(epoch_ptr, 'QQ', 0, 0)
    put(ack, 'IIII', 0, 0, 0, 0)
    tasks = {}
    for i in range(2):
        tid, tls, rec = arena + 0x1000*(i+1), arena + 0x10000*(i+1), arena + 0x100*(i+1)
        low, handle = arena + 0x40000 + i*0x10000, 0x60 + i
        sp, high = low+0x8000, low+0x9000
        put(tls+0x1e0,'IIQQQ', 0x21545624, handle, tid, tls+0x3000, tls+0x4000)
        put(tid, 'I12xQQ', handle, low, high-low)
        cpu.reg_write(UC_ARM64_REG_TPIDRRO_EL0, tls)
        call(nro('_ZN9gcthreads13attachCurrentEv'))
        add_record(rec, tid, high)
        saved = bytes((x*7+i)&255 for x in range(0x320))
        cpu.mem_write(sp-0x320, saved)
        tasks[handle] = dict(tid=tid, tls=tls, rec=rec, sp=sp, high=high, saved=saved, paused=False)
    cpu.reg_write(UC_ARM64_REG_TPIDRRO_EL0, main_tls)
    order = sorted(tasks, key=lambda h:bucket(tasks[h]['tid']))
    events = []
    fault_handle = None
    def activity(handle, paused, _):
        t = tasks[handle]
        assert bool(paused) != t['paused']
        events.append(('stop' if paused else 'start', handle))
        if not paused:
            assert bytes(cpu.mem_read(t['sp']-0x320,0x320)) == t['saved']
        t['paused'] = bool(paused)
        return 0
    def dump(dst, handle, _):
        t = tasks[handle]
        assert t['paused']
        events.append(('dump',handle))
        if fault_handle == handle: return 0x1234
        # These are values returned by the modeled kernel context service.
        ctx = bytearray(0x320)
        struct.pack_into('<Q',ctx,7*8,0x733000+handle)
        struct.pack_into('<Q',ctx,19*8,0x755000+handle)
        struct.pack_into('<QQ',ctx,248,t['sp'],il+0x25b25cc)
        struct.pack_into('<Q',ctx,272+31*16+8,0x788000+handle)
        cpu.mem_write(dst,bytes(ctx))
        return 0
    lab.leaf('svcSetThreadActivity',activity)
    lab.leaf('svcGetThreadContext3',dump)
    # Observe the actual machine instruction which loads root candidates.
    expected = {}
    reads = set()
    for handle,t in tasks.items():
        sp=t['sp']
        put(sp+72,'Q',0x799000+handle)
        for pos,mark in [(sp-0x320+56,0x733000), (sp-0x320+152,0x755000),
                         (sp-0x320+272+31*16+8,0x788000), (sp+72,0x799000)]:
            expected[pos] = mark+handle
    def root_load(cpu, pc, size, data):
        addr=cpu.reg_read(UC_ARM64_REG_X19)
        if addr in expected:
            assert get(addr)==expected[addr] and all(t['paused'] for t in tasks.values())
            reads.add(addr)
    lab.at(il+0x25afb14,root_load)
    for cycle,retry in enumerate((1,0,1),start=1):
        events.clear(); reads.clear()
        put(il+0x7984e10,'I',retry)
        call(il+0x25aad50)
        assert events==[op for h in order for op in [('stop',h),('dump',h)]],events
        assert get(epoch_ptr)==cycle*2 and get(ack,'I')==0
        for t in tasks.values():
            assert t['paused'] and get(t['rec']+16)==2*cycle and get(t['rec']+24)==t['sp']-0x320
            assert not call(nro('_ZN9gcthreads19beginWatchdogSampleEP6Thread'),t['tid'])
        call(il+0x25b25cc)
        assert reads==set(expected), (reads,set(expected))
        call(il+0x25aae3c)
        assert events[-2:]==[('start',h) for h in order] and get(ack,'I')==0
        for t in tasks.values():
            assert not t['paused'] and get(t['rec']+16)==(cycle*2|retry) and get(t['rec']+24)==0
            assert call(nro('_ZN9gcthreads19beginWatchdogSampleEP6Thread'),t['tid'])==1
            call(nro('_ZN9gcthreads17endWatchdogSampleEv'))
    print('PASS: original IL2CPP stopped, scanned and restarted two modeled Horizon workers over three GC epochs with both acknowledgement modes.')
    print('PASS: original ARM64 root scanner read x7, x19, SIMD v31 and a live stack word on each worker; stack bytes were restored before resume.')
    # Same original send site as the hardware abort. Fail the second capture
    # after one successful pause and intercept the errno before the guest aborts.
    put(epoch_ptr,'QQ',8,1)
    lab.at(il+0x25b2d1c,lambda cpu,*_:cpu.emu_stop())
    def send(handle):
        cpu.reg_write(UC_ARM64_REG_X0,tasks[handle]['tid'])
        cpu.reg_write(UC_ARM64_REG_X1,30)
        cpu.reg_write(UC_ARM64_REG_SP,lab.stack)
        cpu.emu_start(il+0x25b2d18,lab.stop,timeout=3000000,count=2000000)
        assert not lab.failure and cpu.reg_read(UC_ARM64_REG_PC)==il+0x25b2d1c
        return cpu.reg_read(UC_ARM64_REG_X0)&0xffffffff
    assert send(order[0])==0 and get(ack,'I')==1
    fault_handle=order[1]
    assert send(fault_handle)==5 and get(ack,'I')==0
    assert not any(t['paused'] for t in tasks.values())
    for t in tasks.values():
        assert get(t['rec']+16)==7 and get(t['rec']+24)==0
        cpu.reg_write(UC_ARM64_REG_TPIDRRO_EL0,t['tls'])
        call(nro('_ZN9gcthreads13detachCurrentEv'))
    cpu.reg_write(UC_ARM64_REG_TPIDRRO_EL0,main_tls)
    print('PASS: failed context capture returned EIO without acknowledging that worker and resumed both workers before returning.')
