"""Call the shipped JNI bridge with a modeled Horizon language service."""
import struct

def verify(lab,tag):
    funcs=lab.nro+lab.symbols['_ZL11g_jni_funcs']
    def jni(index,*args):
        fn,=struct.unpack('<Q',lab.cpu.mem_read(funcs+8*index,8))
        r=lab.call(fn,0,*args)
        assert not lab.failure
        return r
    pos=0x1001c000
    def text(s):
        nonlocal pos
        at=pos;data=s.encode()+b'\0';lab.cpu.mem_write(at,data);pos+=len(data);return at
    def language(out,*_):
        lab.cpu.mem_write(out,tag.encode().ljust(8,b'\0'))
        return 0
    hooks=[lab.leaf('setInitialize',lambda *_:0),lab.leaf('setGetSystemLanguage',language),lab.leaf('setExit',lambda *_:0)]
    try:
        cls=jni(6,text('java/util/Locale'))
        get=jni(113,cls,text('getDefault'),text('()Ljava/util/Locale;'))
        obj=jni(116,cls,get,0);assert jni(31,obj)==cls
        for method,value in zip(('getLanguage','getCountry'),(tag.split('-')[0],tag.partition('-')[2])):
            fn=jni(33,cls,text(method),text('()Ljava/lang/String;'))
            result=jni(36,obj,fn,0)
            assert bytes(lab.cpu.mem_read(result,len(value)+1))==value.encode()+b'\0'
        print('PASS: ARM64 JNI Locale returns Horizon language and region for',tag)
    finally:
        for h in hooks:lab.cpu.hook_del(h)
