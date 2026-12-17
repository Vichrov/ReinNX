"""Read a 7z as one checked byte stream, producing Switch-sized parts directly.
7-Zip is the decoder. Never infer stream order without verifying entry CRCs.
"""
import contextlib, hashlib, json, os, re, shutil, subprocess, tempfile, time, zlib
from pathlib import Path
import apk_input as prepare, server_data
from apk_input import safe_name

class Unsupported(Exception):
    """Use directory extraction for a layout/decoder with no verified stream."""

CHUNK=1024*1024
CACHE='ReinParts-v1.json'
FLAGS=getattr(subprocess,'CREATE_NO_WINDOW',0)
def part(i):return f'part-{i:04d}.bin'

@contextlib.contextmanager
def command(args):
    with tempfile.TemporaryFile() as err:
        with subprocess.Popen([str(x) for x in args],stdin=subprocess.DEVNULL,
                  stdout=subprocess.PIPE,stderr=err,bufsize=CHUNK,creationflags=FLAGS) as child:
            try:
                yield child.stdout
                if child.wait():
                    err.seek(max(0,err.tell()-1024))
                    raise Unsupported('7z: '+err.read().decode('utf8','replace')[-400:])
            finally:
                if child.poll() is None:child.kill()

def catalog(exe,path):
    # -ba suppresses the archive-level record. Windows lists backslashes.
    entries=[];seen=set()
    with command([exe,'l','-slt','-ba','-sccUTF-8','-bd','-bsp0',path]) as stream:
        rec={}
        def add():
            if 'Path' not in rec or 'Size' not in rec:raise Unsupported('unexpected 7z listing format')
            if rec.get('Encrypted')=='+':raise ValueError('Password-protected archives are unsupported.')
            attr=rec.get('Attributes','')
            if rec.get('Symbolic Link') or rec.get('Hard Link') or rec.get('Anti')=='+' or re.search(r'(^| )l[rwx-]{9}',attr):
                raise ValueError('Links are unsupported in asset dumps.')
            if attr.startswith('D') or rec.get('Folder')=='+':return
            name=safe_name(rec['Path'].replace('\\','/'))
            if name in seen:raise ValueError('Duplicate 7z entry: '+name)
            seen.add(name)
            if not rec['Size'].isdecimal():raise Unsupported('invalid directory entry size')
            size=int(rec['Size'])
            crc=rec.get('CRC','')
            if size and not re.fullmatch('[a-fA-F0-9]{8}',crc):raise Unsupported('missing CRC for '+name)
            entries.append((name,size,int(crc or '0',16)))
        for raw in stream:
            try:line=raw.rstrip(b'\r\n').decode('utf8').removeprefix('\ufeff')
            except UnicodeError:raise Unsupported('unsupported 7z listing encoding')
            if not line:
                if rec:add();rec={}
            else:
                k,sep,v=line.partition(' = ')
                if not sep or k in rec:raise Unsupported('unexpected 7z listing entry')
                rec[k]=v
        if rec:add()
    if not entries:raise Unsupported('missing 7z file list')
    return entries

def plan(entries):
    lists=[p for p,_,_ in entries if p=='list.bin' or p.endswith('/list.bin')]
    roots=[p[:-8] for p in lists if re.search(r'(^|/)(0|android)/list\.bin$',p) and '/ios/' not in '/'+p]
    zero=[x for x in roots if re.search(r'(^|/)revisions/0/(android/)?$',x)]
    if zero:roots=zero
    if not roots and len(lists)==1:roots=[lists[0][:-8]]
    if len(roots)>1:roots=[x for x in roots if x+'android/' not in roots]
    if len(roots)!=1:raise Unsupported('ambiguous Android folder')
    root=roots[0];prefixes=[root]
    if root.endswith('android/'):prefixes.append(root[:-8])
    # Revision 0 can have platform-specific files as well as a shared tree.
    # A specific Android file always wins, independent of solid block order.
    primary={p[len(root):] for p,_,_ in entries if p.startswith(root)}
    result=[];bulk=0;masters=0
    for name,size,crc in entries:
        local=None;key=None
        if name.split('/')[-1]=='20240404193219.bin.e':
            local='20240404193219.bin.e';masters+=1
        for i,prefix in enumerate(prefixes):
            if not name.startswith(prefix):continue
            tail=name[len(prefix):]
            if tail=='list.bin' and i==0:local='list.bin'
            if tail=='info.json':local='info.json' if i==0 else 'parent-info.json'
            if tail.startswith(('assetbundle/','resources/')) and not (i and tail in primary):
                if size>server_data.MAX_PART:raise ValueError('Object exceeds 1 GiB: '+tail)
                key=tail;bulk+=size
                if tail.startswith('assetbundle/text/en/'):local=tail
            break
        if local and size>server_data.MAX_PART:raise ValueError('File too large: '+local)
        result.append((key,local,size,crc))
    if masters>1:raise Unsupported('multiple master data files')
    # Keep the same first 64 small platform probes as the sorted Go directory walk.
    samples=sorted((k,i) for i,(k,_,n,_) in enumerate(result) if k and k.startswith('assetbundle/')
                    and k.endswith('.assetbundle') and n<=2*CHUNK)[:64]
    for k,i in samples:
        _,_,n,crc=result[i];result[i]=(k,k,n,crc)
    if not bulk:raise Unsupported('missing asset folders')
    return result,bulk

class Pool:
    def __init__(self,root):
        self.root=root
        self.entries={}
        self.parts=[]
        self.trusted={}
        self.expected={}
        self.by_digest=None
        self.folded=None
        self.restored=False
    def resolve(self,kind,rel,aliases,entry):
        expected=entry.get(10,b'').decode('ascii').lower()
        first=None
        for name in server_data.path_forms(rel):
            parent,_,base=name.rpartition('/')
            alias=aliases.get(base)
            candidates=[name]
            if alias and '/' not in alias and '\\' not in alias and alias not in ('.','..'):
                candidates.append((parent+'/' if parent else '')+alias)
            for x in candidates:
                lookup=kind+'/'+x
                rec=self.entries.get(lookup)
                if rec is None and os.name=='nt':
                    if self.folded is None:
                        self.folded={p.casefold():v for p,v in self.entries.items()}
                    rec=self.folded.get(lookup.casefold())
                if rec is None:continue
                if name==rel and first is None:first=rec
                if (expected and rec[3]==expected) or (not expected and name==rel):return rec
        if expected and not rel.isascii():
            if self.by_digest is None:
                self.by_digest={(name.rpartition('/')[0],r[3]):r for name,r in self.entries.items()}
            return self.by_digest.get(((kind+'/'+rel).rpartition('/')[0],expected),first)
        return first
    def install(self,dest):
        for i,(size,digest) in enumerate(self.parts):
            src=self.root/'blocks'/part(i);dst=dest/part(i)
            # Never link a user-selected recovery folder to the published output.
            if not self.restored:
                try:os.link(src,dst)
                except OSError:shutil.copyfile(src,dst)
            else:shutil.copyfile(src,dst)
            st=dst.stat()
            if st.st_size!=size:raise ValueError('Part size changed: '+dst.name)
            self.expected[dst]=digest
            if not self.restored and os.path.samefile(src,dst):
                self.trusted[dst]=(size,st.st_mtime_ns,digest)
    def save(self):
        # Recovery checkpoint only. Normal successful runs never serialize this map.
        index=self.root/CACHE
        with index.open('x',encoding='utf8') as f:
            json.dump([self.parts,self.entries],f,separators=(',',':'),ensure_ascii=False)
        with index.open('rb') as f:
            (self.root/(CACHE+'.sha256')).write_text(prepare.checksum(f),encoding='ascii')
    @classmethod
    def restore(cls,root,progress):
        pool=cls(root);pool.restored=True
        with (root/CACHE).open('rb') as f:
            if prepare.checksum(f)!=(root/(CACHE+'.sha256')).read_text('ascii').strip():
                raise ValueError('Invalid cache index. Select the original 7z archive.')
        pool.parts,pool.entries=json.loads((root/CACHE).read_text('utf8'))
        if not pool.parts or len(pool.parts)>10000:raise ValueError('Invalid part list.')
        for i,(size,digest) in enumerate(pool.parts):
            progress(12+int(i*40/len(pool.parts)),f'Checking cache  {i+1} / {len(pool.parts)}')
            p=root/'blocks'/part(i)
            if p.is_symlink() or p.stat().st_size!=size or size>server_data.MAX_PART:raise ValueError('Invalid part: '+p.name)
            with p.open('rb') as f:
                if prepare.checksum(f)!=digest:raise ValueError('Corrupt cache: '+p.name)
        for key,(i,offset,size,md5) in pool.entries.items():
            safe_name(key)
            if not (0<=i<len(pool.parts) and offset>=0 and size>=0 and offset+size<=pool.parts[i][0] and re.fullmatch('[a-f0-9]{32}',md5)):
                raise ValueError('Invalid cache record.')
        return pool

def unpack(exe,archive,root,progress,master_supplied=None):
    progress(11,'Reading the 7z file list')
    todo,bulk=plan(catalog(exe,archive))
    if master_supplied is False and not any(local=='20240404193219.bin.e' and 0<size<=64<<20 for key,local,size,crc in todo):
        raise ValueError('Master data is missing from this archive. Select 20240404193219.bin.e in the third field. Extraction has not started.')
    total=sum(x[2] for x in todo)
    extra=sum(x[2] for x in todo if x[1])
    if shutil.disk_usage(root.parent).free<bulk+extra:
        raise ValueError(f'The output drive needs at least {(bulk+extra)/2**30:.1f} GiB for assets plus space for the APK.')
    root.mkdir();blocks=root/'blocks';blocks.mkdir()
    pool=Pool(root);out=None
    progress(12,f'Streaming 7z · {len(todo):,} files · {total/2**30:.2f} GiB')
    start=time.monotonic();last=start;done=0
    def finish():
        if out is not None:
            out.close()
            pool.parts.append([used,sha.hexdigest()])
    try:
        with command([exe,'x','-so','-y','-bd','-bsp0','-bse2',archive]) as stream:
            for num,(key,local,size,crc) in enumerate(todo,1):
                if local=='20240404193219.bin.e' and master_supplied:local=None
                if key:
                    if out is None or used+size>server_data.MAX_PART:
                        finish();used=0;sha=hashlib.sha256()
                        out=(blocks/part(len(pool.parts))).open('xb',buffering=2*CHUNK)
                    md5=hashlib.md5();offset=used
                if local:
                    target=root/local;target.parent.mkdir(parents=True,exist_ok=True)
                actual=0;remain=size
                with (target.open('xb') if local else contextlib.nullcontext()) as copy:
                    while remain:
                        buf=stream.read(min(remain,CHUNK))
                        if not buf:raise Unsupported('7z stream ended early')
                        remain-=len(buf);done+=len(buf);actual=zlib.crc32(buf,actual)
                        if key:
                            out.write(buf);md5.update(buf);sha.update(buf);used+=len(buf)
                        if local:copy.write(buf)
                        now=time.monotonic()
                        if now-last>=0.65:
                            last=now;rate=done/max(.01,now-start)
                            eta=int((total-done)/max(1,rate))
                            tail=f'  ~{eta//60} min {eta%60:02d} s' if now-start>6 else ''
                            progress(12+int(48*done/total),f'7z to parts   {done/2**30:.2f} / {total/2**30:.2f} GiB   {rate/CHUNK:.1f} MiB/s{tail}')
                if actual!=crc:raise Unsupported(f'unexpected stream order or CRC at block {num}')
                if key:pool.entries[key]=(len(pool.parts),offset,size,md5.hexdigest())
            if stream.read(1):raise Unsupported('extra bytes in 7z stream')
        finish()
    finally:
        if out is not None:out.close()
    progress(60,f'CRC verified for {len(pool.entries):,} files in {len(pool.parts)} parts')
    return pool
