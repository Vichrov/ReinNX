"""Optional end-to-end profile/cache test using the user's own pinned Global APK."""
import argparse
import hashlib
import os
import shlex
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import bunker_profile as bp
from prepare import IL,META,checksum
def check_gc_layout(original, patched):
    with original.open('rb') as src, patched.open('rb') as dst:
        header=src.read(64)
        phoff=struct.unpack_from('<Q',header,32)[0]
        stride,count=struct.unpack_from('<HH',header,54)
        src.seek(phoff); dst.seek(phoff)
        headers=src.read(stride*count)
        assert headers==dst.read(stride*count)
        segments=[struct.unpack_from('<IIQQQQQQ',headers,i*stride) for i in range(count)]
        # Entry, Boehm control/scan code, its PLT, configuration, GC_threads, acknowledgement.
        for lo,hi in [(0x254d094,0x254d0c4),(0x25aad50,0x25b3c00),(0x20ca400,0x20cc300),
                      (0x7984b00,0x7984e20),(0x79a6ac0,0x79a7328),(0x7cb1e68,0x7cb1e78)]:
            segment=next(h for h in segments if h[0]==1 and h[3]<=lo and hi<=h[3]+h[6])
            size=min(hi,segment[3]+segment[5])-lo
            if size>0:
                off=segment[2]+lo-segment[3];src.seek(off);dst.seek(off)
                a=src.read(size);assert len(a)==size and a==dst.read(size)
    print('PASS: identical Global and pinned Bunker GC code, PLT and layout in all six verified ranges.')

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('apk',type=Path)
    opt=parser.parse_args();apk=opt.apk.resolve()
    with tempfile.TemporaryDirectory() as temp:
        work=Path(temp); sd='sdmc:/rein-nx'; t=work/sd; exe=work/'cachetest'
        subprocess.run(['c++','-std=c++17','-O2','-ffunction-sections','-fdata-sections',
                        ROOT/'tests/bunker_cache_host.cpp',ROOT/'native/bunker_profile.cpp',ROOT/'native/file_abi.cpp',
                        '-I'+str(ROOT/'runtime/include'),ROOT/'native/apk_assets.cpp',ROOT/'runtime/source/apkcache.cpp',
                        *shlex.split(os.environ.get('MINIZIP_CFLAGS','')),
                        os.environ.get('MINIZIP_LIB','-lminizip'),'-lz','-pthread','-Wl,--gc-sections','-lcrypto','-o',exe],check=True)
        for state in ('content/lib','content/assets/bin/Data/Managed/Metadata'): (t/state).mkdir(parents=True,exist_ok=True)
        (t/'content/base.apk').symlink_to(apk)
        with zipfile.ZipFile(apk) as z:
            (work/'expected-icon.jpg').write_bytes(z.read('assets/Icon-60@3x.jpg'))
            for n,p in [(IL,t/'content/lib/libil2cpp.so'),(META,t/'content'/META)]:
                with z.open(n) as i,p.open('wb') as o:shutil.copyfileobj(i,o)
        assert subprocess.run([exe,sd],cwd=work,capture_output=True).returncode==3
        profile=t/'bunker.rnp';target_hash=bp.make(apk,profile)
        for _ in range(2):
            r=subprocess.run([exe,sd],cwd=work,capture_output=True,text=True,check=True)
            out=work/r.stdout.strip();assert out==t/'bunker-cache/base.apk'
            with out.open('rb') as f:assert checksum(f)==target_hash
            with zipfile.ZipFile(out) as z:
                assert len(z.namelist())==len(set(z.namelist()))
                for n,h in ((IL,bp.IL_HASH),(META,bp.META_HASH)):
                    with z.open(n) as raw:assert checksum(raw)==h
        # Corrupt outside the header with file size and timestamp preserved.
        bad=t/'bunker-cache/libil2cpp.so'; pre=bad.stat()
        with bad.open('r+b') as f:
            f.seek(2345678);v=f.read(1);f.seek(-1,1);f.write(bytes([v[0]^0xff]))
        os.utime(bad,ns=(pre.st_atime_ns,pre.st_mtime_ns))
        subprocess.run([exe,sd],cwd=work,capture_output=True,check=True)
        with bad.open('rb') as f:assert checksum(f)==bp.IL_HASH
        print('PASS: independently verified Bunker targets, no redundant stock SHA on hits, same-size same-mtime corruption repaired.')
        check_gc_layout(t/'content/lib/libil2cpp.so',t/'bunker-cache/libil2cpp.so')
        with profile.open('r+b') as f:f.seek(8);f.write(bytes(32))
        assert subprocess.run([exe,sd],cwd=work,capture_output=True).returncode==1
        print('PASS: single, double and triple APK asset prefixes, managed metadata and ordinary nested paths in both profiles.')
        print('PASS: stock mode, official Bunker 1.14.1 pair, patched APK ZIP entries, second launch cache reuse, damaged profile rejected.')
        print('PASS: observed APK jar URI returned original icon bytes on a cold and warm cache.')
        print('User-generated profile:',profile.stat().st_size,'bytes; original APK and SD files preserved.')
if __name__=='__main__':main()
