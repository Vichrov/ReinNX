"""Compare ARM64 JNI across two previous release folders and the local build.
Pass --help for inputs. Requires the same lab environment as test_unity_ctors.py.
"""
import argparse
from test_unity_ctors import Lab,ROOT,Path
import os,subprocess,tempfile,struct
def test(snapshot,location,label):
    elf=location/'symbols/rein-nx.elf' if label!='0.3.0' else ROOT/'build/rein-nx.elf'
    nro=location/'microsd/switch/rein-nx/rein-nx.nro' if label!='0.3.0' else ROOT/'build/rein-nx.nro'
    unity=opts.unity.resolve()
    nm=subprocess.check_output([Path(os.environ['DEVKITA64'])/'bin/aarch64-none-elf-nm',elf],text=True)
    symbols={x[2]:int(x[0],16) for line in nm.splitlines() if len(x:=line.split())==3}
    with tempfile.TemporaryDirectory() as t:
        p=Path(t)
        subprocess.run(['python',ROOT/'tests/nro_payload.py',elf,nro,p/'payload.elf'],check=True)
        bases=subprocess.check_output([os.environ['QEMU_AARCH64'],snapshot,p/'payload.elf',format(symbols['_Z11shimResolvePKc'],'x'),format(symbols['_Z19shimResolveFallbackPKc'],'x'),unity,p/'nro.mem',p/'unity.mem'],text=True,timeout=30)
        n,u=(int(v,16) for v in bases.split())
        lab=Lab(p,unity.read_bytes(),symbols,n,u)
        jni_static=next(x for x in ('_GLOBAL__sub_I__Z14nxPlayerObjectv','_GLOBAL__sub_I__Z19jniUserDefaultsSaveb') if x in symbols)
        for name,params in [(jni_static,()),('_Z8jniSetupP11CompatLayer',(n+symbols['_ZL5layer'],)),('_Z15jniSetUnityModeb',(1,))]:
            lab.call(n+symbols[name],*params)
            assert not lab.failure
        s=0x1001b000
        def string(x):
            nonlocal s
            a=s;v=x.encode()+b'\0';lab.cpu.mem_write(a,v);s+=len(v);return a
        def args(*values):
            lab.cpu.mem_write(0x1001d000,struct.pack('<'+'Q'*len(values),*values));return 0x1001d000
        def call(slot,*values):
            addr=struct.unpack('<Q',lab.cpu.mem_read(n+symbols['_ZL11g_jni_funcs']+slot*8,8))[0]
            rc=lab.call(addr,0,*values)
            assert not lab.failure
            return rc
        path=string('sdmc:/rein-nx/save')
        lab.cpu.mem_write(n+symbols['_ZL5layer']+32,struct.pack('<QQ',path,path))
        helper=call(6,string('com/unity3d/player/ReflectionHelper'))
        unity=call(6,string('com/unity3d/player/UnityPlayer'))
        act=call(145,unity,call(144,unity,string('currentActivity'),string('')))
        obj=call(31,act)
        method=call(113,helper,string('getMethodID'),string('(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Method;'))
        constructor=call(113,helper,string('getConstructorID'),string('(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/reflect/Constructor;'))
        def lookup(c,name,sig):return call(7,call(116,helper,method,args(c,string(name),string(sig),0)))
        files=lookup(obj,'getFilesDir','()Ljava/lang/Object;')
        service=lookup(obj,'getSystemService','(Ljava/lang/String;)Ljava/lang/Object;')
        adjust=call(6,string('com/adjust/sdk/AdjustEvent'))
        ctor=call(7,call(116,helper,constructor,args(adjust,string('(Ljava/lang/String;)V'))))
        ok=False
        if files:
            f=call(36,act,files,0)
            canonical=lookup(call(31,f),'getCanonicalPath','()Ljava/lang/String;')
            result=call(36,f,canonical,0)
            ok=bytes(lab.cpu.mem_read(result,19))==b'sdmc:/rein-nx/save\0'
        print(label,'currentActivity:',bool(act),'getFilesDir id:',bool(files),'canonical path:',ok,'getSystemService id:',bool(service),'AdjustEvent constructor id:',bool(ctor))
        if label=='0.3.0':assert all([act,files,service,ok,ctor])
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('unity',type=Path)
parser.add_argument('prior',type=Path,help='ReinNX 0.1.21 package directory')
parser.add_argument('glm',type=Path,help='ReinNX 0.2.0 package directory')
opts=parser.parse_args()
from test_unity_ctors import GAME_SHA
import hashlib
assert hashlib.sha256(opts.unity.read_bytes()).hexdigest()==GAME_SHA
with tempfile.TemporaryDirectory() as t:
    snapshot=Path(t)/'snapshot'
    subprocess.run([os.environ['ZIG'],'c++','-target','aarch64-linux-musl','-static','-std=c++17','-O1','native/image.cpp','tests/map_linux.cpp','tests/ctor_images.cpp','-o',snapshot],cwd=ROOT,check=True)
    for d,l in [(opts.prior,'0.1.21'),(opts.glm,'0.2.0'),(ROOT,'0.3.0')]:test(snapshot,Path(d),l)
