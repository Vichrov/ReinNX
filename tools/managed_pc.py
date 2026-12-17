"""Resolve libil2cpp.so+0x... in a log using the user's own pinned Global 3.7.1 pair.

python tools/managed_pc.py path/to/bunker-cache run.log
python tools/managed_pc.py path/to/game.apk 0x3637c14 0x4c338a8

A predecessor symbol is an estimate, never a recovered source line. This does
not infer a call stack from the name of the top-level Unity callback.
"""
import argparse
import bisect
import hashlib
from pathlib import Path
import re
import struct
import zipfile

STOCK=('ff5c66ad2fdaa957fa005f1957988b3277331abefcdedcdb0c82e59ba2e80522',
       '7ae75b594082b3a603a82f68d497d6c3aea30881b94496b2c11d8de71f8321d2')
BUNKER=('861ef3ba2c4f62877e98950ea92c4150965501a8112bd3b98d302abeda1f5bed',
        'd8d394028474cb70eab0be03f2adf5772d82a7bf76c29217ee14c676fd5f0cf0')

def read_pair(src):
    if src.is_dir():
        lib=(src/'libil2cpp.so').read_bytes()
        meta=(src/'global-metadata.dat').read_bytes()
    else:
        with zipfile.ZipFile(src) as z:
            names=('lib/arm64-v8a/libil2cpp.so','assets/bin/Data/Managed/Metadata/global-metadata.dat')
            if any(z.getinfo(n).file_size>150*1024*1024 for n in names):
                raise ValueError('unexpected APK layout')
            lib,meta=(z.read(n) for n in names)
    pair=tuple(hashlib.sha256(data).hexdigest() for data in (lib,meta))
    if pair not in (STOCK,BUNKER):
        raise ValueError('Unsupported or mismatched code and metadata. Expected Global 3.7.1 stock or pinned Bunker.')
    return lib,meta

def index(src):
    code,meta=read_pair(src)
    # This player uses IL2CPP metadata v24, 92-byte type and 32-byte method
    # definitions. The offsets below are specific to both hash-checked builds.
    def field(at,kind='I'):
        return struct.unpack_from('<'+kind,meta,at)[0]
    def table(i,width):
        off,n=struct.unpack_from('<II',meta,8+i*8)
        return range(off,off+n,width)
    def name(at):
        start=field(8+2*8)+field(at)
        return meta[start:meta.index(b'\0',start)].decode('utf-8','replace')
    def word(address):
        # PT_LOAD #2 has a 64 KiB VA bias.
        return struct.unpack_from('<Q',code,address-(65536 if address>=0x6ae79f0 else 0))[0]
    assemblies={name(i):(field(i+8),field(i+12)) for i in table(20,40)}
    modules={}
    rela=memoryview(code)[0x2e270:0x2e270+0x2098ed8]
    for at,kind,addend in struct.iter_unpack('<QQQ',rela):
        if kind!=1027 or not 0x5408660<=addend<0x5b5e000:continue
        n=code[addend:addend+176].split(b'\0',1)[0].decode('utf8','replace')
        if n in assemblies and 0<word(at+8)<200000 and 0x6ae79f0<word(at+16)<0x7986000:
            modules[n]=(word(at+16),word(at+8))
    methods=table(5,32)
    classes=table(19,92)
    result={}
    for assembly,(ptr,length) in modules.items():
        first,count=assemblies[assembly]
        for c in classes[first:first+count]:
            label='.'.join(filter(None,[name(c+4),name(c)]))
            start=field(c+40)
            for m in methods[start:start+field(c+68,'H')]:
                idx=(field(m+20)&0xffffff)-1
                if not 0<=idx<length:continue
                addr=word(ptr+8*idx)
                if 0x20cc620<=addr<0x5408660:
                    result.setdefault(addr,[]).append(label+'.'+name(m))
    return result

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path)
    parser.add_argument('address_or_log',nargs='+')
    args=parser.parse_args()
    names=index(args.source)
    keys=sorted(names)
    print(f'{len(keys)} method entry addresses. +offset is an estimate.')
    def describe(m):
        pc=int(m[1],16)
        i=bisect.bisect_right(keys,pc)-1
        if i<0 or pc-keys[i]>65536 or pc>=0x5408660:return m[0]+' [unknown]'
        base=keys[i]
        return m[0]+' ['+' | '.join(names[base][:3])+f'+0x{pc-base:x}]'
    for item in args.address_or_log:
        if re.fullmatch('0x[0-9a-fA-F]+',item):lines=['libil2cpp.so+'+item]
        else:lines=Path(item).read_text(encoding='utf8',errors='replace').splitlines()
        for line in lines:
            if re.search(r'MANAGED|COMPONENT|SCENE |RESOURCE |REFLECT |libil2cpp\.so\+0x',line):
                print(re.sub(r'libil2cpp\.so\+(0x[0-9a-fA-F]+)',describe,line))
if __name__=='__main__':main()
