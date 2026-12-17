"""Read the NRO segment table, NACP and mounted RomFS file table from a built binary."""
from pathlib import Path
import hashlib
import struct
import sys
def verify(path,romfs=None):
    data=path.read_bytes()
    if data[16:20]!=b"NRO0":raise ValueError("NRO0 header missing")
    size=struct.unpack_from("<I",data,24)[0];segments=list(struct.iter_unpack("<II",data[32:56]))
    assert segments[0][0]==0 and all(n and a+n<=size for a,n in segments)
    assert all(segments[i][0]+segments[i][1]<=segments[i+1][0] for i in range(2))
    assert data[size:size+4]==b"ASET"
    entries=list(struct.iter_unpack("<QQ",data[size+8:size+56]))
    assert all(length and off>=56 and size+off+length<=len(data) for off,length in entries)
    off,n=entries[1];control=data[size+off:size+off+n];title=control.split(b"\0",1)[0].decode()
    version=control[0x3060:0x3070].split(b"\0",1)[0].decode()
    expected=(Path(__file__).resolve().parents[1]/"VERSION").read_text().strip()
    assert version==expected and "Re[in]carnation" in title
    off,n=entries[2];rom=memoryview(data)[size+off:size+off+n]
    hdr,dh,dhs,dm,dms,fh,fhs,fm,fms,content=struct.unpack_from("<10Q",rom)
    assert hdr==80 and max(dm+dms,fm+fms)<=len(rom) and content<=len(rom)
    names={};seen=set()
    def walk(at,prefix):
        assert at not in seen;seen.add(at)
        parent,sib,child,file,hashlink,nlen=struct.unpack_from("<6I",rom,dm+at)
        name=bytes(rom[dm+at+24:dm+at+24+nlen]).decode()
        path=prefix+name+"/" if name else ""
        while file!=0xffffffff:
            par,next_,start,size,_,nlen=struct.unpack_from("<IIQQII",rom,fm+file)
            fname=bytes(rom[fm+file+32:fm+file+32+nlen]).decode()
            assert par==at and content+start+size<=len(rom)
            names[path+fname]=hashlib.sha256(rom[content+start:content+start+size]).hexdigest()
            file=next_
        while child!=0xffffffff:child=walk(child,path)
        return sib
    walk(0,"")
    required={"rnx.apb","probe/libprobe_base.so","probe/libprobe_plugin.so","probe/libprobe_tls.so"}
    assert set(names)==required
    for name in sorted(names):
        orig=(romfs or Path(__file__).resolve().parents[1]/"romfs")/name
        assert hashlib.sha256(orig.read_bytes()).hexdigest()==names[name]
    return f"{title} {version}; {len(data)} bytes; NRO/ASET/NACP OK, {len(names)} RomFS files byte-verified; sha256 {hashlib.sha256(data).hexdigest()}"
if __name__=="__main__":print(verify(Path(sys.argv[1]),Path(sys.argv[2]) if len(sys.argv)>2 else None))
