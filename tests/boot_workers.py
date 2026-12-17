"""Cooperative Horizon service model for the first IL2CPP finalizer/GC startup cycle.

Only thread services and the separate loader's Bionic TLS allocation are provided
here. libnx's thread entry, the NRO trampoline and the original game execute.
"""
from collections import defaultdict, deque
import struct
import time
from unicorn import arm64_const as arm


def replay(lab, render, render_args):
    cpu=lab.cpu
    lab.failure=None
    def reg(i):
        return getattr(arm,f'UC_ARM64_REG_X{i}')
    pc, sp, lr=arm.UC_ARM64_REG_PC, arm.UC_ARM64_REG_SP, reg(30)
    def read(addr):
        return struct.unpack('<I',cpu.mem_read(addr,4))[0]
    def put(addr,value):
        cpu.mem_write(addr,struct.pack('<I',value))
    def ret(result=0):
        cpu.reg_write(reg(0),result); cpu.reg_write(pc,cpu.reg_read(lr))
    def install(name,fn):
        lab.at(lab.nro+lab.symbols[name],lambda cpu,*_:fn())
    for name in ('svcCreateThread','svcStartThread','svcWaitSynchronization'):
        cpu.hook_del(lab.service_boundaries[name])
    cpu.hook_del(lab.empty_wake)

    main=0x40; active=main
    tasks={main:dict(state='ready',ctx=cpu.context_save(),paused=False)}
    waiting=defaultdict(deque)
    locks=defaultdict(deque)
    switches=pauses=resumes=0
    now=0
    def describe(address):
        if lab.il_base <= address < lab.il_base + 0x7d00000: return f'IL2CPP+{address-lab.il_base:#x}'
        if lab.unity <= address < lab.unity + 0x1400000: return f'Unity+{address-lab.unity:#x}'
        return lab.describe(address)
    def report_threads():
        for h,t in tasks.items():
            c=t['ctx']
            print(f'  thread={h:#x} state={t["state"]} pc={describe(c.reg_read(pc))} lr={describe(c.reg_read(lr))}'
                  f' slices={t.get("slices",0)} wait={t.get("last_wait","-")}',flush=True)

    def guest_wait(cpu,*_):
        if active!=main:return
        t=tasks[main]
        caller=cpu.reg_read(lr)
        top=cpu.reg_read(sp)
        calls=[]
        for (address,) in struct.iter_unpack('<Q',cpu.mem_read(top,min(2048,lab.stack+16-top))):
            if lab.unity<=address<lab.unity+0xe00000 or lab.il_base<=address<lab.il_base+0x5b00000:
                ins=struct.unpack('<I',cpu.mem_read(address-4,4))[0]
                if ins>>26==0x25 or (ins&0xfffffc1f)==0xd63f0000:
                    calls.append(describe(address))
        if t.get('guest_wait')!=caller:
            print('Main wait at',describe(caller),'possible return addresses:',calls[:12],flush=True)
        t['guest_wait']=caller
    lab.at(lab.nro+lab.symbols['_ZL12pt_cond_waitPvS_'],guest_wait)
    def trace_create(cpu,*_):
        caller=cpu.reg_read(lr)
        func=cpu.reg_read(reg(2))
        def returned(cpu,*_):
            rc=cpu.reg_read(reg(0))&0xffffffff
            if rc:print('Thread creation failed:',rc,'from',describe(caller),'entry',describe(func),flush=True)
        if caller not in seen_creates:
            seen_creates.add(caller);lab.at(caller,returned)
    seen_creates=set()
    create_symbol=next(k for k in lab.symbols if k.startswith('_ZL9pt_create'))
    lab.at(lab.nro+lab.symbols[create_symbol],trace_create)
    def unlock(mutex):
        queue=locks[mutex]
        if queue:
            t=queue.popleft()
            put(mutex,t|(0x40000000 if queue else 0))
            tasks[t]['state']='ready'
        else:
            put(mutex,0)
    def acquire(t,mutex):
        owner=read(mutex)
        if not owner:
            put(mutex,t); tasks[t]['state']='ready'
        else:
            put(mutex,owner|0x40000000)
            locks[mutex].append(t); tasks[t]['state']='lock'
    def create():
        handle=main+len(tasks)
        dst,entry,arg,stack=(cpu.reg_read(reg(i)) for i in range(4))
        ctx=cpu.context_save()
        tls=0x62000000+handle*0x2000
        cpu.mem_map(tls,0x2000,3)
        for i in range(31): ctx.reg_write(reg(i),0)
        ctx.reg_write(pc,entry); ctx.reg_write(sp,stack); ctx.reg_write(reg(0),arg)
        ctx.reg_write(arm.UC_ARM64_REG_TPIDRRO_EL0,tls); ctx.reg_write(arm.UC_ARM64_REG_TPIDR_EL0,0)
        tasks[handle]=dict(state='new',ctx=ctx,paused=False,tls=tls)
        put(dst,handle); ret()
    def start():
        t=tasks[cpu.reg_read(reg(0))]; assert t['state']=='new'
        t['state']='ready'; ret()
    def cond_wait():
        m,key,tid,ns=(cpu.reg_read(reg(i)) for i in range(4))
        assert active==tid and (read(m)&~0x40000000)==tid
        tasks[tid]['last_wait']=(hex(key),hex(m),hex(ns))
        unlock(m); waiting[key].append(tid)
        tasks[tid].update(state='cond',mutex=m,key=key,expires=None if ns>>63 else now+ns)
        ret(); cpu.emu_stop()
    def wake():
        key,count=cpu.reg_read(reg(0)),cpu.reg_read(reg(1))&0xffffffff
        q=waiting[key]
        for _ in range(min(count,len(q))):
            handle=q.popleft()
            acquire(handle,tasks[handle]['mutex'])
        ret()
    def arb_lock():
        owner,m,tid=(cpu.reg_read(reg(i)) for i in range(3))
        assert tid==active
        if read(m)==(owner|0x40000000):
            tasks[tid]['state']='lock';locks[m].append(tid)
        ret()
        if tasks[tid]['state']=='lock':cpu.emu_stop()
    def activity():
        nonlocal pauses,resumes
        h,mode=cpu.reg_read(reg(0)),cpu.reg_read(reg(1))
        t=tasks[h]; assert t['paused']!=bool(mode) and h!=active
        t['paused']=bool(mode)
        if mode: pauses+=1
        else: resumes+=1
        ret()
    def dump():
        dst,h=cpu.reg_read(reg(0)),cpu.reg_read(reg(1))
        t=tasks[h]; assert t['paused']
        c=t['ctx']; data=bytearray(0x320)
        for i in range(31):
            struct.pack_into('<Q',data,8*i,c.reg_read(reg(i)))
        struct.pack_into('<QQ',data,248,c.reg_read(sp),c.reg_read(pc))
        for i in range(32):
            val=c.reg_read(getattr(arm,f'UC_ARM64_REG_Q{i}'))
            data[272+16*i:288+16*i]=val.to_bytes(16,'little')
        struct.pack_into('<Q',data,792,c.reg_read(arm.UC_ARM64_REG_TPIDR_EL0))
        if t['state'] in ('cond','lock'):data[:19*8]=bytes(19*8)
        cpu.mem_write(dst,bytes(data)); ret()
    def tls_install():
        # The static linker resides in the separate snapshot process, just as
        # for dlsym in the CPU lab. These APK libraries contain no PT_TLS.
        tls=tasks[active]['tls']+0x1000
        cpu.mem_write(tls,struct.pack('<6Q',tls,0,0,0,0,0x6ab7eb13a327c400))
        cpu.reg_write(arm.UC_ARM64_REG_TPIDR_EL0,tls)
        cpu.reg_write(pc,lab.nro+lab.symbols['_ZN9gcthreads13attachCurrentEv'])
    def wait_handles():
        n,timeout=cpu.reg_read(reg(2)),cpu.reg_read(reg(3))
        if n==1 and timeout==0:
            addr=cpu.reg_read(reg(1));handle=read(addr)
            if handle in tasks and tasks[handle]['state']=='exit':
                put(cpu.reg_read(reg(0)),0); ret()
            elif handle in tasks:ret(0xea01)
            else:lab.failure=('unmodeled wait handle',hex(handle));cpu.emu_stop()
        else:lab.failure=('requires real wait handles',n,timeout);cpu.emu_stop()
    def exiting():
        tasks[active]['state']='exit';cpu.emu_stop()
    for symbol,fn in [('svcCreateThread',create),('svcStartThread',start),
                      ('svcWaitProcessWideKeyAtomic',cond_wait),('svcSignalProcessWideKey',wake),
                      ('svcArbitrateLock',arb_lock),('svcArbitrateUnlock',lambda:(unlock(cpu.reg_read(reg(0))),ret())),
                      ('svcSetThreadActivity',activity),('svcGetThreadContext3',dump),
                      ('svcWaitSynchronization',wait_handles),('svcExitThread',exiting),
                      ('_Z23androidTlsInstallThreadv',tls_install)]:
        install(symbol,fn)
    trace=[]
    def observe(label):
        def hit(*_):
            if label not in trace: print('Original worker replay:',label,flush=True)
            if label not in trace:trace.append(label)
        return hit
    for rva,label in [(0x2556a94,'worker entry'),(0x25aad50,'stop world'),(0x25b25cc,'root scan'),
                      (0x25b25d0,'scan body'),(0x25aae3c,'start world')]:
        lab.at(lab.il_base+rva,observe(label))
    def text_at(ptr):
        if not ptr:return ''
        try:return bytes(cpu.mem_read(ptr,512)).split(bytes(1),1)[0].decode('utf-8','replace')
        except Exception:return ''
    def unity_string(ptr):
        if not ptr:return ''
        indirect=struct.unpack('<Q',cpu.mem_read(ptr,8))[0]
        return text_at(indirect if indirect else ptr+8)
    def settings_lookup(*_):
        print('Unity manager lookup:',repr(unity_string(cpu.reg_read(reg(0)))),'index',cpu.reg_read(reg(1))&0xffffffff)
    lab.at(lab.unity+0x25c09c,settings_lookup)
    def instance(*_):
        print('Unity manager instance ID:',hex(cpu.reg_read(reg(0))&0xffffffff))
    lab.at(lab.unity+0x25c0c0,instance)
    def engine_ready(*_):
        if cpu.reg_read(reg(0))&1:
            print('PASS: original Unity loaded PlayerSettings and PlayerInitEngineNoGraphics returned true.',flush=True)
    lab.at(lab.unity+0x424e98,engine_ready)
    attempted=set()
    def file_call(name):
        def hit(*_):
            if not domain_done:return
            path=text_at(cpu.reg_read(reg(0)))
            if path and ('globalgamemanager' in path.lower() or 'bin/data' in path.lower() or '.apk' in path.lower()):
                key=(name,path)
                if key not in attempted and len(attempted)<60:
                    attempted.add(key);print('Unity file request',name,repr(path),flush=True)
        return hit
    for prefix in ('_ZL9stub_open','_ZL8sh_fopen','_ZL10stub_fopen','_ZN7guestfs4path','_ZN7guestfs8readPath'):
        sym=next((k for k in lab.symbols if k.startswith(prefix)),None)
        if sym:lab.at(lab.nro+lab.symbols[sym],file_call(prefix))
    engine_formats=set()
    def show_internal_log(*_):
        if not domain_done:return
        msg=text_at(cpu.reg_read(reg(0))).strip()
        if not any(w in msg.lower() for w in ('file','load','settings','serialization','serialize','corrupt','stream','error')):return
        if msg in engine_formats or len(engine_formats)>32:return
        engine_formats.add(msg)
        strings=[]
        for i in range(1,4):
            candidate=text_at(cpu.reg_read(reg(i)))
            if candidate and candidate[:160].isprintable():strings.append(candidate[:160])
        print('Unity engine log',repr(msg[:200]),strings)
    def show_engine_error(*_):
        show_internal_log()
        addr=cpu.reg_read(lr)-lab.unity
        if addr in (0x31d464,0x31d480,0x31d450):
            print('Original Unity pre-graphics:',text_at(cpu.reg_read(reg(0))).strip(),
                  text_at(cpu.reg_read(reg(1))) if addr!=0x31d464 else '',flush=True)
    alert=None
    def dialog(*_):
        nonlocal alert
        alert=(text_at(cpu.reg_read(reg(0))),text_at(cpu.reg_read(reg(1))))
        if domain_done:cpu.emu_stop()
    lab.at(lab.unity+0x83ebdc,show_engine_error)
    lab.at(lab.unity+0x43bc08,dialog)
    # End after the original restart waiter consumed its last token, or after
    # the no-retry restart returned to its actual IL2CPP caller.
    original_return=[]
    def restart_enter(*_):
        if not original_return:
            original_return.append(cpu.reg_read(lr))
            lab.at(original_return[0],lambda *_:cpu.emu_stop() if not progressed and resumes and not any(t['paused'] for t in tasks.values()) else None)
    lab.at(lab.il_base+0x25aae3c,restart_enter)
    progressed=domain_done=False
    renders=0
    def domain_completed(*_):
        if active==main and not domain_done:
            cpu.emu_stop()
    if lab.workers!='gc': lab.at(lab.domain_return,domain_completed)
    deadline=time.monotonic()+(240 if lab.workers!='gc' else 120)
    while time.monotonic()<deadline and switches<16000:
        ready=False
        for handle,t in list(tasks.items()):
            if t['paused'] or t['state']!='ready':continue
            ready=True; active=handle; switches+=1; now+=1000000
            t['slices']=t.get('slices',0)+1
            cpu.context_restore(t['ctx'])
            cpu.emu_start(cpu.reg_read(pc),lab.stop,count=150000,timeout=3000000)
            t['ctx']=cpu.context_save()
            if domain_done and alert and lab.workers=='render':
                names=sorted({p.name for p,_ in lab.fs.files_opened if 'Managed' not in p.parts})
                print('Files opened outside Managed:', ', '.join(names)[:1200])
                print('BOUNDARY after IL2CPP: original Unity dialog',repr(alert),flush=True)
                return
            if lab.failure:
                if lab.workers=='render' and domain_done and lab.failure[0]=='requires real service':
                    print('BOUNDARY after IL2CPP:', lab.failure[1], 'on thread',hex(handle),
                          'caller',lab.describe(cpu.reg_read(lr)),flush=True)
                    return
                raise RuntimeError(('worker service boundary',lab.failure,hex(cpu.reg_read(pc)),trace[-8:]))
            if not progressed and original_return and cpu.reg_read(pc)==original_return[0] and resumes:
                assert 'scan body' in trace and pauses==resumes and not any(w['paused'] for w in tasks.values())
                print(f'PASS: original game startup created {len(tasks)-1} worker(s), completed its own GC stop / root scan / restart and returned to IL2CPP. Kernel scheduling modeled; native presentation untested.')
                progressed=True
                if lab.workers=='gc':return
            if lab.workers!='gc' and not domain_done and cpu.reg_read(pc)==lab.domain_return and handle==main:
                value=cpu.reg_read(reg(0))
                assert progressed and value, ('il2cpp_init failed',value)
                print(f'PASS: original il2cpp_init returned {value:#x} to Unity after {resumes} worker resumes. No game frame measured.')
                domain_done=True
                if lab.workers=='domain':return
            if cpu.reg_read(pc)==lab.stop:
                assert handle==main and domain_done
                renders+=1
                keep=cpu.reg_read(reg(0))&255
                if not keep or renders==3:
                    print(f'BOUNDARY: nativeRender returned {keep} after {renders} call(s); display output requires hardware.')
                    return
                for i,arg in enumerate(render_args):t['ctx'].reg_write(reg(i),arg)
                t['ctx'].reg_write(sp,lab.stack); t['ctx'].reg_write(lr,lab.stop); t['ctx'].reg_write(pc,render)
        if not ready:
            timed=[t['expires'] for t in tasks.values() if t['state']=='cond' and t['expires'] is not None and not t['paused']]
            if not timed:
                raise RuntimeError(('all workers blocked',[(h,t['state'],hex(t['ctx'].reg_read(pc))) for h,t in tasks.items()],trace))
            now=max(now,min(timed))
        for h,t in tasks.items():
            if t['state']=='cond' and t['expires'] is not None and t['expires']<=now:
                waiting[t['key']].remove(h);t['state']='ready';t['ctx'].reg_write(reg(0),0xea01)
    report_threads()
    if lab.workers=='render' and domain_done:
        print(f'BOUNDARY after IL2CPP: scheduler observation limit, {switches} dispatches, {renders} returned nativeRender calls. No EGL presentation observed.')
        return
    raise RuntimeError(('worker replay budget exhausted',trace[-8:]))
