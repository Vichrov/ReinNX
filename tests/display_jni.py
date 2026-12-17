"""Exercise the display chain through the shipped ARM64 JNI function table."""
import struct

def verify(lab):
    layer=lab.nro+lab.symbols['_ZL5layer']
    funcs=lab.nro+lab.symbols['_ZL11g_jni_funcs']
    def word(addr):return struct.unpack('<Q',lab.cpu.mem_read(addr,8))[0]
    def jni(index,*args):return lab.call(word(funcs+8*index),0,*args)
    pos=0x1001c000
    def text(value):
        nonlocal pos
        address=pos;data=value.encode()+bytes(1)
        lab.cpu.mem_write(address,data);pos+=len(data)
        return address
    def method(cls,name,sig):return jni(33,cls,text(name),text(sig))
    def field(cls,name,sig):return jni(94,cls,text(name),text(sig))
    arg=0x1001d000
    def argument(v):
        lab.cpu.mem_write(arg,struct.pack('<Q',v));return arg
    act=jni(6,text('android/app/Activity'))
    host=lab.call(lab.nro+lab.symbols['_Z16nxActivityObjectv'])
    context=jni(6,text('android/content/Context'))
    service=jni(145,context,jni(144,context,text('DISPLAY_SERVICE'),text('Ljava/lang/String;')))
    assert service and bytes(lab.cpu.mem_read(service,8))==b'display\0'
    dm=jni(36,host,method(act,'getSystemService','(Ljava/lang/String;)Ljava/lang/Object;'),argument(service))
    mgr=jni(31,dm)
    screen=jni(36,dm,method(mgr,'getDisplay','(I)Landroid/view/Display;'),argument(0))
    assert screen and jni(31,screen)==jni(6,text('android/view/Display'))
    cls=jni(31,screen);metrics=jni(6,text('android/util/DisplayMetrics'))
    obj=jni(30,metrics,method(metrics,'<init>','()V'),0)
    assert obj
    saved=bytes(lab.cpu.mem_read(layer+224,8))
    for w,h in [(1280,720),(960,540)]:
        lab.cpu.mem_write(layer+224,struct.pack('<ii',w,h))
        jni(63,screen,method(cls,'getRealMetrics','(Landroid/util/DisplayMetrics;)V'),argument(obj))
        assert jni(100,obj,field(metrics,'widthPixels','I'))==w
        assert jni(100,obj,field(metrics,'heightPixels','I'))==h
        assert jni(49,screen,method(cls,'getWidth','()I'))==w
        assert jni(49,screen,method(cls,'getHeight','()I'))==h
    lab.cpu.mem_write(layer+224,saved)
    print('PASS: NRO JNI display and DisplayMetrics report actual 1280x720 and 960x540 windows.')
