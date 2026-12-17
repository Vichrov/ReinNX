"""Global JNI dispatch with a modeled Switch keyboard and Unity sinks."""
from unicorn.arm64_const import *

def verify(lab,call,text,args,cls):
    cpu=lab.cpu
    player=lab.call(lab.nro+lab.symbols['_Z14nxPlayerObjectv'])
    show=call(33,cls,text('showSoftInput'),text('(Ljava/lang/String;IZZZZLjava/lang/String;IZ)V'))
    hide=call(33,cls,text('hideSoftInput'),text('()V'))
    edit=call(33,cls,text('setSoftInputStr'),text('(Ljava/lang/String;)V'))
    pointer=lab.nro+lab.symbols['_ZL19keyboardPointerDown']
    pump=lab.nro+lab.symbols['nxKeyboardFrame']
    events=[]
    hooks=[]
    result='\u0422\u0435\u0441\u0442'
    def ret(c,n=0):
        c.reg_write(UC_ARM64_REG_X0,n)
        c.reg_write(UC_ARM64_REG_PC,c.reg_read(UC_ARM64_REG_X30))
    def keyboard(c,addr,size,user):
        initial=c.reg_read(UC_ARM64_REG_X0)
        assert bytes(c.mem_read(initial,4))==b'abc\0'
        assert c.reg_read(UC_ARM64_REG_X1)==10
        events.append('show')
        if result:c.mem_write(c.reg_read(UC_ARM64_REG_X2),result.encode()+b'\0')
        ret(c,0 if result else 1)
    hooks.append(lab.at(lab.nro+lab.symbols['nxShowKeyboard'],keyboard))
    def listen(key):
        def fn(c,addr,size,user):
            arg=c.reg_read(UC_ARM64_REG_X2)
            assert c.reg_read(UC_ARM64_REG_X1)==player
            if key=='text':
                raw=result.encode()+b'\0'
                assert bytes(c.mem_read(arg,len(raw)))==raw
            if key=='selection':assert arg==len(result) and not c.reg_read(UC_ARM64_REG_X3)
            events.append(str(arg) if key=='visible' else key)
            ret(c)
        return fn
    for offset,key in [(0x43a2e8,'visible'),(0x43a33c,'text'),(0x43a3ec,'selection'),(0x43a448,'cancel'),(0x43a50c,'close')]:
        hooks.append(lab.at(lab.unity+offset,listen(key)))
    try:
        def queue():
            initial=text('abc')
            call(63,player,show,args(initial,0,1,0,0,0,0,10,0))
            cpu.mem_write(initial,b'xyz\0')
        queue()
        call(63,player,hide,0)
        assert not lab.call(pump) and not events
        queue()
        cpu.mem_write(pointer,bytes([1]))
        assert not lab.call(pump) and not events
        cpu.mem_write(pointer,bytes([0]))
        assert not lab.call(pump) and not events
        call(63,player,edit,args(text('abc')))
        assert lab.call(pump)==1 and events==['1','show'],events
        call(61,player,edit,text(''))
        assert not lab.call(pump) and events==['1','show','text','selection'],events
        assert not lab.call(pump) and events==['1','show','text','selection','0','close'],events
        assert not lab.call(pump)
        events.clear()
        result=''
        import struct
        lab.stack-=64
        try:
            cpu.mem_write(lab.stack,struct.pack('<4Q',0,0,10,0))
            call(61,player,show,text('abc'),0,1,0,0)
        finally:lab.stack+=64
        assert not lab.call(pump) and not events
        assert lab.call(pump)==1 and events==['1','show','cancel','0','close'],events
        print('PASS: NRO keyboard copies JNI initial value, returns Cyrillic, selection, cancel and close exactly once.')
    finally:
        for h in hooks:cpu.hook_del(h)
    # Run the actual conversion used at nativeSetInputString+0x60; Unity's
    # allocator is live after initJni. Stop before the global UI state changes.
    import struct
    for value in ('Player','\u0422\u0435\u0441\u0442'):
        out=0x1001d980
        arg=call(167,text(value))
        lab.call(lab.unity+0x422a74,out,arg,budget=4000000)
        assert not lab.failure,lab.failure
        ptr,=struct.unpack('<Q',cpu.mem_read(out,8))
        data=value.encode()+bytes(1)
        assert ptr and bytes(cpu.mem_read(ptr,len(data)))==data
        lab.call(lab.unity+0x24c36c,ptr,1,lab.unity+0xf778e3,0x10b)
        call(23,arg)
    print('PASS: Global Unity nativeSetInputString UTF-8 conversion over actual NRO JNI, Latin and Cyrillic.')
