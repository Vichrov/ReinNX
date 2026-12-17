"""ReinNX Setup. All input files stay on the user's computer."""
import os, sys, re, json, hashlib, subprocess, zipfile, shutil, tempfile, urllib.request, time
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT/'tools'),str(ROOT/'setup')]
import apk_input as prepare, bunker_profile, server_data
import seed, fastpack
MASTER='20240404193219.bin.e'
BUNKER='bunker-server-2.0.1-windows-x86_64.exe'
DEPS={BUNKER:('https://github.com/veritr1x/bunker/releases/download/v2.0.1/'+BUNKER,'487b85435ce4512407553d6ce6e9637f241f7e9fc31670f0f18464ff6598c336'),
      '7zr.exe':('https://www.7-zip.org/a/7zr.exe','256feca8e274e5da655e2a284fabafd9f554365eb164862089dacd4e8276d282')}
def sha(p):
    with p.open('rb') as f:return prepare.checksum(f)
def cache():
    p=Path(os.environ.get('LOCALAPPDATA') or Path.home()/'.cache')/'ReinNX'/'components'
    p.mkdir(parents=True,exist_ok=True)
    return p
def obtain(name,progress):
    url,digest=DEPS[name]; dest=cache()/name
    if dest.is_file() and sha(dest)==digest:return dest
    progress(6,'Downloading '+name)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        tmp=Path(tmp)/name
        with urllib.request.urlopen(url,timeout=60) as response,tmp.open('wb') as out:
            if not response.url.startswith('https://'):raise ValueError('Component download redirected to an insecure URL.')
            length=int(response.headers.get('Content-Length',0))
            while chunk:=response.read(1<<19):
                out.write(chunk)
                if out.tell()>80<<20:raise ValueError('Unexpected file size: '+name)
                progress(6+int(4*out.tell()/max(length,out.tell())),f'{name}   {out.tell()//1048576} MiB')
        if sha(tmp)!=digest:raise ValueError('SHA-256 mismatch. Refusing to run '+name)
        os.replace(tmp,dest)
    return dest

def extract(path,dest,progress):
    if path.is_dir():return path
    dest.mkdir()
    if path.suffix.lower()=='.zip':
        with zipfile.ZipFile(path) as z:
            seen=set()
            for i,f in enumerate(z.infolist()):
                if f.is_dir():continue
                nm=prepare.safe_name(f.filename)
                if nm.casefold() in seen:raise ValueError('Duplicate entry: '+nm)
                seen.add(nm.casefold())
                target=dest/nm;target.parent.mkdir(parents=True,exist_ok=True)
                with z.open(f) as a,target.open('xb') as b:shutil.copyfileobj(a,b,1<<20)
                if not i%250:progress(10+int(18*i/len(z.filelist)),f'Extracting ZIP   {i} / {len(z.filelist)}')
    elif path.suffix.lower()=='.7z':
        exe=obtain('7zr.exe',progress)
        progress(12,'Extracting 7z in compatibility mode')
        args=[str(exe),'x','-y','-aos','-bsp1','-sccUTF-8','-o'+str(dest),str(path)]
        with subprocess.Popen(args,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,stdin=subprocess.DEVNULL,
                              creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0)) as proc:
            tail=b'';seen=-1
            while chunk:=proc.stdout.read1(8192):
                block=tail[-5:]+chunk;tail=(tail+chunk)[-1024:]
                for percent in re.findall(rb'([0-9]{1,3})%',block):
                    n=int(percent)
                    if seen<n<=100:
                        seen=n;progress(12+int(16*n/100),f'7z compatibility mode · {n}%')
            if proc.wait():raise ValueError('7z error: '+tail[-450:].decode('utf-8','replace'))
    else:raise ValueError('Select a folder, ZIP or 7z containing Android assets.')
    return dest

def locate(root,master):
    try:rev=server_data.revision_folder(root)
    except ValueError:
        hits=[p.parent for p in root.rglob('list.bin') if p.parent.name in ('android','0') and 'ios' not in p.parts]
        if len(hits)!=1:raise ValueError('Expected one Android data set containing revisions/0/[android/]list.bin.')
        rev=hits[0]
    if master is None:
        files=list(root.rglob(MASTER))
        if len(files)!=1:raise ValueError('Select '+MASTER+' in the Master data field.')
        master=files[0]
    if not master.is_file() or master.name!=MASTER or not 0<master.stat().st_size<=64<<20:raise ValueError('Expected '+MASTER+' from the Global release.')
    return rev,master

def fingerprint(path):
    if not path:return None
    if path.is_file():return [path.stat().st_size,sha(path)]
    s=hashlib.sha256()
    for folder,dirs,files in os.walk(path,followlinks=False):
        dirs.sort()
        for name in sorted(files):
            p=Path(folder)/name
            if p.is_symlink():raise ValueError('Unexpected symbolic link: '+str(p))
            a=p.stat();s.update(f'{p.relative_to(path)}\0{a.st_size}\0{a.st_mtime_ns}\n'.encode())
    return s.hexdigest()
def inventory(folder,pool=None,progress=lambda *a:None,readback=False):
    result={};trusted=pool.trusted if pool else {}
    for p in folder.rglob('*'):
        if not p.is_file():continue
        rel=p.relative_to(folder).as_posix();st=p.stat()
        if p in trusted and not readback:
            size,mtime,digest=trusted[p]
            if (size,mtime)!=(st.st_size,st.st_mtime_ns):raise ValueError('Part changed during verification: '+rel)
        else:
            if pool and p in pool.expected:
                progress(92,'Reading back '+p.name)
            digest=sha(p)
            if pool and p in pool.expected and digest!=pool.expected[p]:
                raise ValueError('Readback failed for '+p.name)
        result[rel]=[st.st_size,digest]
        if len(result)%512==0:progress(93+min(5,len(result)//800),f'Checking output · {len(result):,} files')
    return result
def same(root,manifest,progress=lambda *a:None):
    total=sum(x[0] for x in manifest.values());done=0;last=0
    for name,(size,digest) in manifest.items():
        p=root/prepare.safe_name(name)
        if not p.is_file() or p.stat().st_size!=size or sha(p)!=digest:return False
        done+=size
        if time.monotonic()-last>0.6:
            last=time.monotonic()
            progress(12,f'Checking existing files · {done/2**30:.2f} / {total/2**30:.2f} GiB')
    return True

def input_hash(path,progress):
    if not path or not path.is_file():return fingerprint(path)
    st=path.stat();digest=hashlib.sha256();last=0
    with path.open('rb') as f:
        while buf:=f.read(4<<20):
            digest.update(buf)
            if time.monotonic()-last>0.6:
                last=time.monotonic()
                progress(4+int(5*f.tell()/max(1,st.st_size)),f'Checking archive SHA-256   {f.tell()/2**30:.2f} / {st.st_size/2**30:.2f} GiB')
    current=path.stat()
    if (st.st_size,st.st_mtime_ns)!=(current.st_size,current.st_mtime_ns):raise ValueError('The archive is changing. Wait for the download to finish.')
    return [st.st_size,digest.hexdigest()]

def publish(stage,nx):
    # Only replace managed outputs. Never touch save/, logs/, user settings or the LAN address.
    names=['content','bunker.rnp','setup-state.json']
    backup=stage.parent/'previous';backup.mkdir()
    moved=[];installed=[]
    try:
        for name in names:
            if (nx/name).exists():(nx/name).rename(backup/name);moved.append(name)
            (stage/name).rename(nx/name);installed.append(name)
    except BaseException:
        for name in reversed(installed):(nx/name).rename(stage/name)
        for name in reversed(moved):(backup/name).rename(nx/name)
        raise
def check_platform(rev):
    tool=ROOT/'tools/bin'/('rein-platform.exe' if os.name=='nt' else 'rein-platform-linux-amd64')
    result=subprocess.run([str(tool),'-check-platform','-revision',str(rev)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
    if result.returncode:raise ValueError('Android assets required. '+result.stdout[-300:].decode('utf8','replace'))

def update_only(folder,out,progress):
    # Earlier ReinNX already put the full Octo store on the card.
    # This directory is deliberately separate from a complete Setup build.
    master=folder/'master.bin.e';listing=folder/'list.bin'
    if not master.is_file() or not listing.is_file() or not 0<master.stat().st_size<=64<<20:
        raise ValueError('Profile updates require server/master.bin.e and server/list.bin.')
    # Only these two metadata files are needed on the PC. The existing card
    # supplies the index and bulk data at runtime.
    if not 0<listing.stat().st_size<=128<<20:
        raise ValueError('Invalid size for list.bin.')
    if not any(n==2 and isinstance(row,bytes) and dict(server_data.fields(row)).get(11)
               for n,row in server_data.fields(listing.read_bytes())):
        raise ValueError('No asset catalogue in list.bin.')
    target=out/'ReinUpdate/rein-nx/content/server'
    target.mkdir(parents=True,exist_ok=True)
    identity=sha(master)+sha(listing)+BUNKER
    targetfile=target/'player.seed';marker=out/'ReinUpdate/seed.sha256'
    progress(20,'Checking existing data')
    if not (targetfile.is_file() and marker.is_file() and marker.read_text('ascii')==identity+sha(targetfile)):
        with tempfile.TemporaryDirectory(dir=out) as name:
            temp=Path(name)
            exe=obtain(BUNKER,progress)
            progress(55,'Creating starter tables for an existing installation with Bunker')
            seed.build(exe,master,listing,temp,temp)
            os.replace(temp/'player.seed',targetfile)
            marker.write_text(identity+sha(targetfile),encoding='ascii')
    progress(100,'Update ready')
    return dict(offline=True,update=True)

def prepare_all(apk,out,dump=None,master=None,*,progress=lambda i,s:None,readback=False):
    apk=Path(apk).resolve();out=Path(out).resolve()
    dump=Path(dump).resolve() if dump else None
    master=Path(master).resolve() if master else None
    if not apk.is_file():raise ValueError('Select an original Global 3.7.1 APK.')
    if master and not dump:raise ValueError('Select an archive or asset folder to use master data.')
    if dump and dump.is_dir() and (out==dump or dump in out.parents):raise ValueError('Choose an output folder outside the input folder.')
    nx=out/'rein-nx';state=nx/'setup-state.json'
    if nx.is_symlink() or any((nx/p).is_symlink() for p in ('content','bunker.rnp','setup-state.json')):raise ValueError('Choose a separate folder without symbolic links.')
    progress(2,'Checking Global 3.7.1, build 152')
    if sha(apk)!=prepare.APK_SHA:raise ValueError('APK SHA-256 mismatch. Use the original, unmodified Global 3.7.1 APK (build 152).')
    if dump and dump.is_dir():
        for directory in (dump,dump/'server',dump/'content/server',dump/'rein-nx/content/server'):
            if (directory/'master.bin.e').is_file() and (directory/'list.bin').is_file():
                return update_only(directory,out,progress)
    if (nx/'content').exists() or (nx/'bunker.rnp').exists():
        if not state.is_file():raise ValueError('Existing files have no Setup marker. Choose a new folder such as ReinSD.')
    if master and (not master.is_file() or master.name!=MASTER or not 0<master.stat().st_size<=64<<20):
        raise ValueError('Select '+MASTER)
    progress(4,'Checking the inputs and archive')
    key=dict(schema=4,apk=prepare.APK_SHA,dump=input_hash(dump,progress),master=sha(master) if master else None,bunker=BUNKER)
    nx.mkdir(parents=True,exist_ok=True)
    if state.exists():
        info=json.loads(state.read_text('utf8'))
        if info.get('owner')!='ReinNX Setup':raise ValueError('This output folder does not belong to ReinNX Setup.')
        previous=dict(info.get('key') or {})
        if info.get('translated') or previous.pop('ru',None):
            raise ValueError('This folder contains a customized build. Choose a new output folder to keep it intact.')
        if previous==key and info.get('files'):
            progress(12,'Verifying existing output checksums')
            if same(nx,info['files'],progress):progress(100,'All output files verified. No changes needed.');return info
        if previous.get('dump') and not dump:raise ValueError('Select your Android assets or a new output folder to preserve existing server data.')
    with tempfile.TemporaryDirectory(dir=out,prefix='rein-build-') as name:
        work=Path(name);stage=work/'sd';content=stage/'content';content.mkdir(parents=True)
        pool=None
        if dump:
            root=work/'unpack'
            if dump.is_file() and dump.suffix.lower()=='.7z':
                exe=obtain('7zr.exe',progress)
                try:pool=fastpack.unpack(exe,dump,root,progress,master is not None)
                except fastpack.Unsupported as exc:
                    progress(12,'Switching to compatibility mode: '+str(exc)[:230])
                    if root.exists():shutil.rmtree(root)
                    root=extract(dump,root,progress)
            else:
                root=extract(dump,root,progress)
                if dump.is_dir() and (root/fastpack.CACHE).is_file():
                    pool=fastpack.Pool.restore(root,progress)
        try:
            if dump:
                rev,master=locate(root,master)
                check_platform(rev)
                backend=obtain(BUNKER,progress)
                progress(62 if pool else 30,'Validating master data and creating starter tables with Bunker 2.0.1')
                private=work/'bootstrap';private.mkdir()
                count=seed.build(backend,master,rev/'list.bin',work,private)
            progress(67 if pool else 38,'Extracting the APK and verifying ARM64 libraries')
            report=prepare.assemble([apk],content,work)
            if not report['exact_global_pair'] or not report['original_apk_sha_match']:raise ValueError('Damaged input libraries.')
            progress(80 if pool else 56,'Building the Bunker profile for Unity and IL2CPP')
            bunker_profile.make(content/'base.apk',stage/'bunker.rnp',source_hash=report['sha256']['base.apk'])
            if dump:
                progress(84 if pool else 64,'Verifying Octo objects and preparing FAT32 data files')
                dest=content/'server'
                last_notice=0
                def packed(n):
                    nonlocal last_notice
                    if time.monotonic()-last_notice<0.6:return
                    last_notice=time.monotonic()
                    start=84 if pool else 64
                    progress(start+int((90-start)*n/max(1,n+25000)),f'Checking list.bin   {n:,} objects')
                stats=server_data.stage_server(dest,rev,master,progress=packed,pool=pool)
                if not stats['objects'] or stats['missing']:
                    shutil.copyfile(dest/'missing.tsv',out/'missing.tsv')
                    raise ValueError(f"Missing or corrupt objects: {stats['missing']}. See {out/'missing.tsv'}")
                shutil.copyfile(private/'player.seed',dest/'player.seed')
                report.update(server=stats,tables=count)
            (content/'report.json').write_text(json.dumps(report,indent=2,ensure_ascii=False),encoding='utf8')
            progress(91,'Verifying the staged files')
            info=dict(owner='ReinNX Setup',key=key,files=inventory(stage,pool,progress,readback),offline=bool(dump))
            (stage/'setup-state.json').write_text(json.dumps(info,ensure_ascii=False),encoding='utf8')
            progress(99,'Installing verified files')
            publish(stage,nx)
        except Exception as exc:
            if dump and dump.is_file() and (work/'unpack').is_dir():
                saved=out/('ReinDump-'+work.name.split('rein-build-',1)[1])
                if not saved.exists():
                    if pool:pool.save()
                    (work/'unpack').rename(saved)
                    raise ValueError(f'{exc}  Extracted files saved. To retry, click Folder and select {saved}') from exc
            raise
    progress(100,'Done. Copy the rein-nx folder to the root of your microSD.')
    return info
