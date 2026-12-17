"""Regressions for the ReflectionHelper and String calls observed on Switch."""
import struct

def verify(lab):
    cpu=lab.cpu
    functions=lab.nro+lab.symbols['_ZL11g_jni_funcs']
    def call(slot,*args):
        address,=struct.unpack('<Q',cpu.mem_read(functions+slot*8,8))
        result=lab.call(address,0,*args,budget=18000000 if slot==96 else 2000000)
        assert not lab.failure
        return result
    at=0x1001a000
    def text(s):
        nonlocal at
        start=at
        data=s.encode()+b'\0'
        assert at+len(data)<=0x1001d000, "JNI text overlaps argument buffer"
        cpu.mem_write(start,data);at+=len(data);return start
    def args(*values):
        cpu.mem_write(0x1001d000,struct.pack('<'+'Q'*len(values),*values));return 0x1001d000
    cls=call(6,text('com/unity3d/player/UnityPlayer'))
    helper=call(6,text('com/unity3d/player/ReflectionHelper'))
    lookup=call(113,helper,text('getFieldID'),text('(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Field;'))
    sig=call(113,helper,text('getFieldSignature'),text('(Ljava/lang/reflect/Field;)Ljava/lang/String;'))
    name=text('currentActivity')
    reflected=call(116,helper,lookup,args(cls,name,text(''),1))
    assert reflected
    descriptor=call(116,helper,sig,args(reflected))
    assert bytes(cpu.mem_read(descriptor,23))==b'Landroid/app/Activity;\0'
    field=call(144,cls,name,descriptor)
    assert field==call(8,reflected)
    expected=lab.call(lab.nro+lab.symbols['_Z16nxActivityObjectv'])
    assert call(145,cls,field)==expected!=0
    assert not call(116,helper,lookup,args(cls,name,text('I'),1))
    string=call(6,text('java/lang/String'))
    get=call(33,string,text('getBytes'),text('(Ljava/lang/String;)[B'))
    ctor=call(33,string,text('<init>'),text('([BLjava/lang/String;)V'))
    charset=text('UTF-8')
    data='\u0410\x00😀'.encode('utf-8')
    raw=call(176,len(data))
    cpu.mem_write(raw+4,data)
    result=call(30,string,ctor,args(raw,charset))
    assert result
    encoded=call(36,result,get,args(charset))
    assert call(171,encoded)==len(data)
    assert bytes(cpu.mem_read(encoded+4,len(data)))==data
    print('PASS: ARM64 NRO resolves reflected currentActivity to the actual host Activity; Java UTF-8 byte-array roundtrip includes Cyrillic, NUL and a supplementary character.')
    method=call(113,helper,text('getMethodID'),text('(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Method;'))
    new=call(113,helper,text('getConstructorID'),text('(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/reflect/Constructor;'))
    def lookup(c,n,s,static=0):
        m=call(116,helper,method,args(c,text(n),text(s),static))
        if not m:return 0
        mid=call(7,m)
        assert mid and call(9,c,mid,static)==m,(n,s)
        return mid
    zone=call(6,text('java/util/TimeZone'))
    getter=lookup(zone,'getDefault','()Ljava/lang/Object;',1)
    assert getter and not lookup(zone,'getDefault','()Ljava/lang/Object;',0)
    z=call(116,zone,getter,0)
    assert z and call(31,z)==zone
    get_id=lookup(zone,'getID','()Ljava/lang/String;')
    assert get_id
    reads=[]
    def tz(ptr,*_):
        reads.append(ptr)
        cpu.mem_write(ptr,b'Europe/Moscow'+bytes(23))
        return 0
    hook=lab.leaf('timeGetDeviceLocationName',tz)
    for i in range(2):
        result=call(36,z,get_id,0)
        assert bytes(cpu.mem_read(result,14))==b'Europe/Moscow\0'
    cpu.hook_del(hook)
    assert len(reads)==1
    print('PASS: ARM64 reflected TimeZone.getDefault -> getID, Horizon IANA zone, cached, wrong static flag rejected.')
    import json
    lilium=call(6,text('com/nekolaboratory/Lilium/Lilium'))
    iface=call(6,text('com/nekolaboratory/Lilium/DefaultAttestCallback'))
    assert lilium and iface and lilium!=iface
    ctor=call(116,helper,new,args(lilium,text('()V')))
    assert ctor
    inst=call(30,lilium,call(7,ctor),0)
    assert inst and call(31,inst)==lilium
    factory=call(113,helper,text('newProxyInstance'),text('(JLjava/lang/Class;)Ljava/lang/Object;'))
    proxy=call(116,helper,factory,args(0x342,iface))
    assert proxy and call(31,proxy)==iface
    desc='(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Lcom/nekolaboratory/Lilium/DefaultAttestCallback;)V'
    attest=lookup(lilium,'attest',desc)
    assert attest and not lookup(lilium,'attest',desc,1)
    poll=lab.nro+lab.symbols['nxPollLilium']
    out=0x1001d100
    assert not lab.call(poll,out)
    values=[text('123"45'),text('private'),text('cbt'),proxy]
    call(63,inst,attest,args(*values[:3],inst))
    assert not lab.call(poll,out)
    for slot in (63,61):
        if slot==63:call(slot,inst,attest,args(*values))
        else:call(slot,inst,attest,*values)
        assert lab.call(poll,out)==1,slot
        data=bytes(cpu.mem_read(out,1540))
        assert struct.unpack_from('<I',data)[0]==0x342
        assert json.loads(data[4:].split(b'\0')[0])==dict(package_name='com.square_enix.android_googleplay.nierspww',user_id='123"45',ver='2.8.2',atn=None,atn_error='ATTEST_UNEXPECTED_ERROR')
        assert not lab.call(poll,out)
    print('PASS: ARM64 Lilium reflection, proxy identity, invalid listener rejection, A/V single-delivery offline JSON.')
    if getattr(lab,"fs",None) and "nxPollLilium" in lab.symbols:
        from octo_jni import verify as verify_octo
        verify_octo(lab,call,text,args,lookup)
    def bill(name):return call(6,text('com/android/billingclient/api/'+name))
    bc=bill('BillingClient')
    make=lookup(bc,'newBuilder','(Landroid.app.Activity;)Ljava/lang/Object;',1)
    assert make and not call(116,bc,make,args(0))
    b=call(116,bc,make,args(expected))
    bb=call(31,b)
    assert b and bb==bill('BillingClient$Builder')
    build=lookup(bb,'build','()Ljava/lang/Object;')
    enable=lookup(bb,'enablePendingPurchases','()Ljava/lang/Object;')
    listen=lookup(bb,'setListener','(Lcom.android.billingclient.api.PurchasesUpdatedListener;)Ljava/lang/Object;')
    updates=call(116,helper,factory,args(0x350,bill('PurchasesUpdatedListener')))
    state=call(116,helper,factory,args(0x361,bill('BillingClientStateListener')))
    assert updates and state and listen and enable and build
    assert not call(36,b,listen,args(state))
    assert call(36,b,listen,args(updates))==b and not call(36,b,build,0)
    assert call(34,b,enable)==b
    client=call(36,b,build,0)
    assert client and call(31,client)==bc
    get=lookup(bc,'getConnectionState','()I')
    ready=lookup(bc,'isReady','()Z')
    start=lookup(bc,'startConnection','(Lcom.android.billingclient.api.BillingClientStateListener;)V')
    end=lookup(bc,'endConnection','()V')
    assert get and ready and start and end
    pump=lab.nro+lab.symbols['nxPollBilling']
    assert not call(39,client,ready,0) and not call(51,client,get,0)
    for slot in (63,61):
        call(slot,client,start,args(state) if slot==63 else state)
        assert call(51,client,get,0)==1
        assert lab.call(pump)==0x361 and not lab.call(pump)
        assert not call(51,client,get,0)
    call(63,client,start,args(state))
    call(63,client,end,0)
    assert call(51,client,get,0)==3 and not lab.call(pump)
    result=lab.call(lab.nro+lab.symbols['nxBillingResult'])
    res=call(31,result)
    assert res==bill('BillingResult') and call(51,result,lookup(res,'getResponseCode','()I'),0)==3
    msg=call(36,result,lookup(res,'getDebugMessage','()Ljava/lang/String;'),0)
    assert b'unavailable' in bytes(cpu.mem_read(msg,42))
    print('PASS: ARM64 BillingClient reflection, builder, A/V callbacks, retry, cancellation, unavailable (3).')
    if getattr(lab,'fs',None):
        stat=call(6,text('android/os/StatFs'))
        ctor_id=call(7,call(116,helper,new,args(stat,text('(Ljava/lang/String;)V'))))
        blocks=lookup(stat,'getAvailableBlocksLong','()J')
        size=lookup(stat,'getBlockSizeLong','()J')
        available=lookup(stat,'getAvailableBytes','()J')
        assert stat and ctor_id and blocks and size and available
        raw=text('/data/user/0/com.square_enix.android_googleplay.nierspww')
        lab.fs.capacity_test=(87<<30, (12<<30)+8192)
        snap=call(30,stat,ctor_id,args(raw))
        assert lab.fs.last_volume=='sdmc:/rein-nx/save'
        lab.fs.capacity_test=(87<<30,0)
        assert call(54,snap,blocks,0)*call(54,snap,size,0)==(12<<30)+8192
        assert call(52,snap,available)==(12<<30)+8192
        empty=call(28,stat,ctor_id,raw)
        assert call(52,empty,available)==0 and call(52,empty,size)==4096
        del lab.fs.capacity_test
        real=call(30,stat,ctor_id,args(raw))
        assert call(54,real,available,0)>0
        print('PASS: ARM64 StatFs Android path to SD, 12 GiB + 8 KiB, snapshot, zero remaining and real volume.')
    from keyboard_jni import verify as test_keyboard
    test_keyboard(lab,call,text,args,cls)
    activity=call(31,expected)
    fil=call(6,text('java/io/File'))
    assert fil and fil!=activity
    assert not lookup(activity,'getFilesDir','()I')
    assert not lookup(activity,'getFilesDir','()Ljava/io/File;',1)
    assert not lookup(fil,'getFilesDir','()Ljava/io/File;')
    assert not lookup(activity,'getExternalFilesDir','(I)Ljava/lang/Object;')
    assert not lookup(activity,'getExternalFilesDir','()Ljava/lang/Object;',1)
    cfg=call(6,text('com/adjust/sdk/AdjustConfig'))
    assert call(116,helper,new,args(cfg,text('(Landroid.app.Activity;Ljava/lang/String;Ljava/lang/String;Z)V')))
    assert lookup(call(6,text('com/adjust/sdk/Adjust')),'trackEvent','(Lcom.adjust.sdk.AdjustEvent;)V',1)
    assert lookup(call(6,text('android/media/AudioManager')),'requestAudioFocus','(Landroid.media.AudioManager$OnAudioFocusChangeListener;II)I')
    for n,s in [('getExternalFilesDir','()Ljava/lang/Object;'),('getFilesDir','()Ljava/lang/Object;'),('getExternalFilesDir','(Ljava/lang/Object;)Ljava/lang/Object;')]:
        mid=lookup(activity,n,s)
        assert mid
        obj=call(36,expected,mid,args(0))
        assert obj and call(31,obj)==fil
        path=call(36,obj,lookup(fil,'getCanonicalPath','()Ljava/lang/String;'),0)
        assert path and call(31,path)==string
        expect=b'/data/user/0/com.square_enix.android_googleplay.nierspww\0'
        assert bytes(cpu.mem_read(path,len(expect)))==expect
        if call(31,fil):
            nm=call(36,fil,lookup(call(31,fil),'getName','()Ljava/lang/String;'),0)
            assert bytes(cpu.mem_read(nm,13))==b'java.io.File\0'
    env=call(6,text('android/os/Environment'))
    get_state=lookup(env,'getExternalStorageState','()Ljava/lang/String;',1)
    state=call(116,env,get_state,0)
    mounted_field=call(116,helper,call(113,helper,text('getFieldID'),text('(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Field;')),args(env,text('MEDIA_MOUNTED'),text(''),1))
    assert state==call(145,env,call(8,mounted_field))!=0
    assert bytes(cpu.mem_read(state,8))==b'mounted\0'
    direct=call(229,0x1001c000,0)
    assert direct and call(230,direct)==0x1001c000 and call(231,direct)==0
    assert not call(229,0x1001c000,0x80000000)
    ctor=call(7,call(116,helper,new,args(fil,text('(Ljava/lang/String;)V'))))
    fileobj=call(30,fil,ctor,args(text('sdmc:/rein-nx/save')))
    ptr=call(36,fileobj,lookup(fil,'getCanonicalPath','()Ljava/lang/String;'),0)
    assert bytes(cpu.mem_read(ptr,19))==b'sdmc:/rein-nx/save\0'
    adj=call(6,text('com/adjust/sdk/AdjustEvent'))
    assert not call(116,helper,new,args(adj,text('(I)V')))
    init=call(7,call(116,helper,new,args(adj,text('(Ljava/lang/String;)V'))))
    assert init!=ctor and call(31,call(30,adj,init,args(text('local'))))==adj
    am=call(6,text('android/media/AudioManager'))
    audio=call(36,expected,lookup(activity,'getSystemService','(Ljava/lang/String;)Ljava/lang/Object;'),args(text('audio')))
    assert audio and call(31,audio)==am
    prop=lookup(am,'getProperty','(Ljava/lang/String;)Ljava/lang/String;')
    it=call(6,text('java/lang/Integer'))
    parse=lookup(it,'parseInt','(Ljava/lang/String;)I',1)
    for k,v in [('PROPERTY_OUTPUT_SAMPLE_RATE',48000),('PROPERTY_OUTPUT_FRAMES_PER_BUFFER',1024)]:
        key=call(145,am,call(144,am,text(k),text('Ljava/lang/String;')))
        val=call(36,audio,prop,args(key))
        assert val and call(131,it,parse,args(val))==v
    proxy=call(113,helper,text('newProxyInstance'),text('(JLjava/lang/Class;)Ljava/lang/Object;'))
    listener=call(6,text('android/media/AudioManager$OnAudioFocusChangeListener'))
    focus=call(116,helper,proxy,args(99,listener))
    take=lookup(am,'requestAudioFocus','(Landroid/media/AudioManager$OnAudioFocusChangeListener;II)I')
    give=lookup(am,'abandonAudioFocus','(Landroid/media/AudioManager$OnAudioFocusChangeListener;)I')
    assert focus and call(31,focus)==listener
    assert call(51,audio,take,args(focus,3,1))==1
    assert call(51,audio,give,args(focus))==1
    assert call(51,audio,give,args(focus))==0
    devices=lookup(am,'getDevices','(I)[Landroid/media/AudioDeviceInfo;')
    assert call(171,call(36,audio,devices,args(1)))==0
    out=call(36,audio,devices,args(2))
    assert call(171,out)==1
    dev=call(173,out,0)
    assert call(51,dev,lookup(call(31,dev),'getType','()I'),0)==2
    print('PASS: ARM64 reflected activity -> File path, null external type, invalid signatures rejected, offline event, real JNI audio array and properties.')
    # Actual FMOD validation branch from the hash-checked Global Unity player.
    # Run both the 0.2.0 zero-property case and the NRO's new JNI answers.
    from unicorn.arm64_const import (UC_ARM64_REG_X19,UC_ARM64_REG_X20,UC_ARM64_REG_X21,
        UC_ARM64_REG_X29,UC_ARM64_REG_PC)
    saved=cpu.context_save()
    try:
        base=0x10060000
        frame=base+0x1000
        cpu.mem_write(frame+16,bytes(8))
        for rate,frames,stop in [(0,0,0xb3cfac),(48000,0,0xb3cfac),(48000,1024,0xb3cfb8)]:
            cpu.mem_write(base+1016,struct.pack('<I4xI',frames,rate))
            for reg,v in [(UC_ARM64_REG_X19,base),(UC_ARM64_REG_X20,4),(UC_ARM64_REG_X21,512),(UC_ARM64_REG_X29,frame)]:
                cpu.reg_write(reg,v)
            cpu.emu_start(lab.unity+0xb3cf5c,lab.unity+stop,timeout=500000,count=18)
            assert cpu.reg_read(UC_ARM64_REG_PC)==lab.unity+stop
        print('PASS: actual Global FMOD branch rejects either zero property and reaches PCM configuration at 48000/1024 for a modeled DSP queue.')
    finally:cpu.context_restore(saved)
    # Replay the 0.3.0 fault condition on the NRO code, without an SD mount.
    mkdir=lab.nro+lab.symbols['_ZN7guestfs12_GLOBAL__N_1L7makeDirEPKcj']
    slot=lab.fs.sd_slot
    saved_slot=bytes(cpu.mem_read(slot,8))
    cpu.mem_write(slot,bytes(8))
    try:
        cpu.mem_write(0x1001c000,b'/sdmc:/rein-nx/save/check\0')
        assert lab.call(mkdir,0x1001c000,0o755)&0xffffffff==0xffffffff
        ptr=lab.call(lab.nro+lab.symbols['__errno'])
        assert struct.unpack('<i',cpu.mem_read(ptr,4))[0]==19
    finally:cpu.mem_write(slot,saved_slot)
    assert lab.call(mkdir,0x1001c000,0o755)==0
    assert (lab.fs.root/'rein-nx/save/check').is_dir()
    print('PASS: ARM64 mkdir returned ENODEV with no SD, then created /sdmc:/rein-nx/save/check after remount.')
    motion=call(6,text('android/view/MotionEvent'))
    obtain=call(113,motion,text('obtain'),text('(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;'))
    source=call(33,motion,text('getSource'),text('()I'))
    action=call(33,motion,text('getAction'),text('()I'))
    recycle=call(33,motion,text('recycle'),text('()V'))
    event=lab.nro+lab.symbols['_ZL6events']
    for i in range(72):
        cpu.mem_write(event,struct.pack('<iff4xqqII?7x',i%3,480.,480.,100,125,0,1,False))
        copy=call(116,motion,obtain,args(event)) if i%2 else call(114,motion,obtain,event)
        assert copy and copy!=event and call(32,copy,motion)
        assert call(21,copy)==copy
        call(23,copy)
        cpu.mem_write(event,struct.pack('<i',-1))
        assert call(51,copy,source,0)==0x1002 and call(51,copy,action,0)==i%3
        assert struct.unpack('<iff4xqq',cpu.mem_read(copy,32))==(i%3,480.,480.,100,125)
        call(63,copy,recycle,0)
        call(22,copy)
        call(23,event)
    print('PASS: 72 MotionEvent copies across V and A variants, global retention, immutable coordinates/times, source/action, recycle and pool reuse.')
    # Modeled native callback omits DeleteLocalRef like a Java native frame.
    from unicorn.arm64_const import UC_ARM64_REG_X0,UC_ARM64_REG_X2
    invoked=[]
    def inject(cpu,pc,size,user):
        invoked.append(pc)
        cpu.reg_write(UC_ARM64_REG_X0,cpu.reg_read(UC_ARM64_REG_X2))
        cpu.reg_write(UC_ARM64_REG_PC,lab.nro+lab.symbols['_ZL12obtainMotionPv'])
    hook=lab.at(lab.unity+0x43a118,inject)
    try:
        for i in range(80):
            cpu.mem_write(0x1001c000,struct.pack('<iff4xqq',i%2,300.,200.,123,124))
            lab.call(lab.nro+lab.symbols['_Z15nxInjectPointerRK9NxPointer'],0x1001c000)
            assert not lab.failure
        assert len(invoked)==80
        for i in range(32):
            assert bytes(cpu.mem_read(event+i*48+32,8))==bytes(8)
        print('PASS: 80 NRO input frames with implicit local cleanup, modeled Unity callback, no retained slots.')
    finally:cpu.hook_del(hook)
