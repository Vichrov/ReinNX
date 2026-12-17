"""Call the built Switch RAM filesystem callbacks on real serialized APK entries.
Only the newlib device registration operation is replaced by a capture callback.
"""
import os
from pathlib import Path
import struct
import re
import subprocess
import sys
import tempfile
import zipfile
from test_unity_ctors import Lab,ROOT,GAME_SHA
from unicorn.arm64_const import UC_ARM64_REG_X8
import hashlib

def verify(lab,apk,log=None):
    cpu=lab.cpu
    def u64(a):return struct.unpack('<Q',cpu.mem_read(a,8))[0]
    def invoke(pc,*args):
        r=lab.call(pc,*args)
        assert not lab.failure,lab.failure
        return r
    ops=[]
    lab.leaf('AddDevice',lambda table,*_:ops.append(table) or 3)
    def sym(name):return lab.nro+lab.symbols[name]
    invoke(sym('_GLOBAL__sub_I__ZN8ramfiles5mountEv'))
    assert invoke(sym('_ZN8ramfiles5mountEv'))==1
    table=ops[0]
    assert bytes(cpu.mem_read(u64(table),7))==b'rnxmem\0'
    assert u64(table+8)==16
    def cb(i,*args):return invoke(u64(table+16+8*i),0x1001e000,*args)
    txt,vec,h1,h2,st=0x1001e100,0x1001e200,0x1001e300,0x1001e400,0x1001e500
    source=0x10030000
    dest=0x10060000
    total=0
    with zipfile.ZipFile(apk) as z:
        if log:
            names=['assets/'+n for n in re.findall(r'APK asset (bin/Data/[a-f0-9]{32}) size=',Path(log).read_text(errors='replace'))]
        else:
            names=[o.filename for o in z.infolist() if re.fullmatch('assets/bin/Data/[a-f0-9]{32}',o.filename) and 0<o.file_size<=131072][:256]
        assert names
        for i,name in enumerate(names):
            data=z.read(name)
            assert 0<len(data)<=131072
            cpu.mem_write(source,data)
            cpu.mem_write(vec,struct.pack('<QQQ',source,source+len(data),source+len(data)))
            cpu.reg_write(UC_ARM64_REG_X8,txt)
            invoke(sym('_ZN8ramfiles7publishB5cxx11EOSt6vectorIhSaIhEE'),vec)
            path=u64(txt)
            assert bytes(cpu.mem_read(path,u64(txt+8)))==f'rnxmem:/{i}'.encode()
            assert cb(0,h1,path,1)&0xffffffff==0xffffffff
            assert cb(0,h1,path,0)==0 and cb(0,h2,path,0)==0
            assert cb(5,h1,st)==0 and u64(st+16)==len(data)
            assert cb(3,h1,dest,len(data)+1)==len(data)
            assert bytes(cpu.mem_read(dest,len(data)))==data
            assert cb(3,h1,dest,len(data))==0
            assert cb(4,h1,2**64-4,2)==len(data)-4
            assert cb(3,h1,dest,8)==4 and bytes(cpu.mem_read(dest,4))==data[-4:]
            assert cb(3,h2,dest,4)==4 and bytes(cpu.mem_read(dest,4))==data[:4]
            assert cb(4,h2,2**64-1,0)==2**64-1
            assert cb(1,h1)==0 and cb(1,h2)==0
            total+=len(data)
            source+=len(data)
            if source+131072>0x10060000:
                # The NRO owns prior buffers. Use a fresh region in the test arena.
                source=0x40000000+total
        print(f'PASS: NRO ARM64 RAM device {len(names)} real Unity entries, {total} bytes. Registration modeled. Read-only, re-open, independent offsets, seek, stat and EOF verified.')

def main():
    apk,unity=map(Path,sys.argv[1:3])
    game=unity.read_bytes()
    assert hashlib.sha256(game).hexdigest()==GAME_SHA
    elf=ROOT/'build/rein-nx.elf'
    nm=subprocess.check_output([Path(os.environ['DEVKITA64'])/'bin/aarch64-none-elf-nm',elf],text=True)
    symbols={x[2]:int(x[0],16) for line in nm.splitlines() if len(x:=line.split())==3}
    with tempfile.TemporaryDirectory() as t:
        p=Path(t)
        subprocess.run([sys.executable,ROOT/'tests/nro_payload.py',elf,elf.with_suffix('.nro'),p/'payload.elf'],check=True)
        subprocess.run([os.environ['ZIG'],'c++','-target','aarch64-linux-musl','-static','-std=c++17','-O1','native/image.cpp','tests/map_linux.cpp','tests/ctor_images.cpp','-o',p/'snapshot'],cwd=ROOT,check=True)
        bases=subprocess.check_output([os.environ['QEMU_AARCH64'],p/'snapshot',p/'payload.elf',format(symbols['_Z11shimResolvePKc'],'x'),format(symbols['_Z19shimResolveFallbackPKc'],'x'),unity,p/'nro.mem',p/'unity.mem'],text=True,timeout=30)
        lab=Lab(p,game,symbols,*(int(v,16) for v in bases.split()))
        verify(lab,apk,sys.argv[3] if len(sys.argv)>3 else None)
if __name__=='__main__':main()
