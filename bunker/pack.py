"""Pack only our locally built, static AArch64 Go image. No Android game bytes."""
import struct,sys,io,re
from pathlib import Path
from elftools.elf.elffile import ELFFile
elf=ELFFile(io.BytesIO(Path(sys.argv[1]).read_bytes()))
assert elf['e_machine']=='EM_AARCH64' and elf['e_type']=='ET_DYN'
segs=[s for s in elf.iter_segments() if s['p_type']=='PT_LOAD']
assert [s['p_flags'] for s in segs]==[5,4,6,6]
gate=(max(s['p_vaddr']+s['p_memsz'] for s in segs)+4095)&~4095
data=bytearray(gate)
for s in segs:
    p=s['p_vaddr'];data[p:p+s['p_filesz']]=s.data()
relocs=[]
for sec in elf.iter_sections():
    if sec['sh_type']!='SHT_RELA':continue
    for r in sec.iter_relocations():
        assert r['r_info_type']==1027 and r['r_info_sym']==0
        p=r['r_offset'];a=r['r_addend']
        assert p+8<=gate and 0<=a<gate
        struct.pack_into('<Q',data,p,a)
        relocs.append(p)
text=elf.get_section_by_name('.text')
calls=[]
for m in re.finditer(b'\x01\x00\x00\xd4',text.data()):
    p=text['sh_addr']+m.start()
    if p%4:continue
    calls.append(p)
assert 1<len(calls)<=512
h=[0x31425041,gate+((len(calls)*64+4095)&~4095),elf['e_entry'],segs[1]['p_vaddr'],segs[2]['p_vaddr'],gate,len(relocs),len(calls)]
Path(sys.argv[2]).write_bytes(struct.pack('<8I',*h)+data+struct.pack('<%dI'%(len(relocs)+len(calls)),*relocs,*calls))
print('APB image',h)
