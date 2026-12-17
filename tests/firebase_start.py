"""Run Global Firebase initializers and JNI entry using the suite's relocated images."""
from pathlib import Path
import struct
import sys
from test_unity_ctors import Lab, load_image, phdrs, dynamic_exports

def main(folder, libs):
    symbols={v[2]:int(v[0],16) for line in (folder/'nm').read_text().splitlines() if len(v:=line.split())==3}
    nro,main,unity,il=[int(v,16) for v in (folder/'bases.txt').read_text().split()]
    lab=Lab(folder,(libs/'libunity.so').read_bytes(),symbols,nro,unity)
    base=int((folder/'firebase.base').read_text(),16)
    binary=(libs/'libFirebaseCppApp-9_6_0.so').read_bytes()
    load_image(lab.cpu,base,binary,folder/'firebase.mem')
    for name,args in [('_GLOBAL__sub_I__Z14nxPlayerObjectv',()),('_Z8jniSetupP11CompatLayer',(nro+symbols['_ZL5layer'],)),('_Z15jniSetUnityModeb',(1,))]:
        lab.call(nro+symbols[name],*args)
        assert not lab.failure
    for name in ['_GLOBAL__sub_I_g_sh_free_calls','_GLOBAL__sub_I__Z11nxTrackFileiPKc']:
        if name in symbols:lab.call(nro+symbols[name])
    dynamic=next(h for h in phdrs(binary) if h[0]==2)
    tags=dict(struct.iter_unpack('<QQ',binary[dynamic[2]:dynamic[2]+dynamic[5]]))
    entries=struct.unpack('<'+'Q'*(tags[27]//8),lab.cpu.mem_read(base+tags[25],tags[27]))
    for i,entry in enumerate(entries):
        lab.call(entry)
        assert not lab.failure,(i,lab.failure)
    print(f'PASS: all {len(entries)} original Firebase ARM64 constructors returned.')
    vm,=struct.unpack('<Q',lab.cpu.mem_read(nro+symbols['_ZL10g_vm_outer'],8))
    # PLT addresses of this hash-pinned Global Android DLL.
    assert lab.call(base+0x159990,0)==0o22
    assert lab.call(base+0x159990,0o22)==0
    assert lab.call(base+0x15ca40)&0xffffffff==0xffffffff
    err=lab.call(nro+symbols['__errno'])
    assert struct.unpack('<i',lab.cpu.mem_read(err,4))[0]==38
    assert lab.call(base+0x15ad40,-1,0,8)&0xffffffff==0xffffffff
    print('PASS: Firebase imports exchange the file creation mask and return Android ENOSYS for file notifications.')
    # Enter the real hook with the production JNI bridge.
    version=lab.call(base+dynamic_exports(binary)['JNI_OnLoad'],vm,0)
    assert not lab.failure and version in (0x10002,0x10004,0x10006),(lab.failure,hex(version))
    assert not lab.call(nro+symbols['_Z14nxJniExceptionv'])
    print(f'PASS: Firebase JNI_OnLoad returned {version:#x} without a pending JNI exception in the modeled runtime.')
if __name__=='__main__':main(*map(Path,sys.argv[1:]))
