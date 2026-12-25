"""Build the stand-alone Windows x64 GUI. ZIP/WHL inputs are pinned by SHA-256."""
import argparse,hashlib,io,json,os,struct,subprocess,tempfile,urllib.request,zipfile
from pathlib import Path
src=Path(__file__).resolve().parent
repo=src.parent
args=argparse.ArgumentParser()
args.add_argument('--cache',type=Path,default=Path.home()/'.cache/reinnx-build')
args.add_argument('--out',type=Path,default=Path('ReinNX-Setup.exe'))
opt=args.parse_args()
opt.cache.mkdir(parents=True,exist_ok=True)
files={}
def add(name,b):
    if name.endswith('/'):return
    assert 0<len(name.encode())<300 and '..' not in name and not set(':\\').intersection(name) and not name.startswith('/')
    assert len(b)<=64000000 and not name.lower().endswith(('.apk','.so','.rnp','.bin.e','.dat','.assetbundle'))
    assert name.lower() not in {a.lower() for a in files},name
    files[name]=b
def digest(b):return hashlib.sha256(b).hexdigest()
for file,(url,expected) in json.loads((src/'deps.json').read_text()).items():
    path=opt.cache/file
    if not path.exists():
        with urllib.request.urlopen(url,timeout=100) as response:data=response.read()
        if digest(data)!=expected:raise ValueError('Bad download: '+file)
        path.write_bytes(data)
    if digest(path.read_bytes())!=expected:raise ValueError('Corrupt build input: '+file)
    with zipfile.ZipFile(path) as z:
        for name in z.namelist():
            if name in ('python311._pth','pythonw.exe','python.cat') or name.endswith('/'):continue
            add(name,z.read(name))
add('python311._pth',b'python311.zip\r\n.\r\nsetup\r\ntools\r\n')
# Compile the indexed bundle helper and the server master-data adapter.
with tempfile.TemporaryDirectory() as work:
    helper=Path(work)/'rein-platform.exe'
    subprocess.run(['go','build','-mod=vendor','-trimpath','-buildvcs=false',
                    '-ldflags=-s -w','-o',helper,'.'],env=dict(os.environ,GOOS='windows',GOARCH='amd64',CGO_ENABLED='0'),
                    cwd=repo/'tools/bundles',check=True)
    add('tools/bin/rein-platform.exe',helper.read_bytes())
    helper=Path(work)/'rein-master.exe'
    subprocess.run(['go','build','-tags','nxtext','-mod=readonly','-trimpath','-buildvcs=false',
                    '-ldflags=-s -w','-o',helper,'./cmd/nxtext'],env=dict(os.environ,GOOS='windows',GOARCH='amd64',CGO_ENABLED='0'),
                    cwd=repo/'bunker',check=True)
    add('tools/bin/rein-master.exe',helper.read_bytes())
for glob in ['setup/languages.py','tools/patch_fonts.py','vendor/bunker/game_fonts.py',
             'vendor/bunker/coverage.json','vendor/bunker/fonts/noto/*','bunker/internal/bunkertext/en.json',
             'bunker/LICENSE.bunker','bunker/LICENSE.lunar','bunker/notices/**/*','setup/fastpack.py','setup/engine.py','setup/seed.py','setup/worker.py',
             'tools/apk_input.py','tools/server_data.py','tools/bunker_profile.py',
             'vendor/bunker/axml.py','vendor/bunker/game_patch.py',
             'vendor/lunar-tear/migrations/*.sql','vendor/bunker/LICENSE','vendor/lunar-tear/LICENSE',
             'notices/Go.txt','notices/OpenSSL.txt','tools/bundles/LICENSE-Bunker.txt',
             'tools/bundles/vendor/github.com/pierrec/lz4/v4/LICENSE']:
    paths=sorted(repo.glob(glob))
    if not paths:raise FileNotFoundError(glob)
    for path in paths:
        if path.is_file() and (not glob.startswith("bunker/notices") or any(key in str(path).lower() for key in ("go.txt","msgpack","tagparser","lz4"))):add(path.relative_to(repo).as_posix(),path.read_bytes())
notes=['ReinNX Setup 0.6.1  |  Credits and third-party notices',
'Android Horizon NX by Aaronateataco. Bunker by veritr1x. Lunar Tear by Walter-Sparrow.',
'CPython 3.11.9 embedded distribution, h2, hpack, hyperframe, Go, fontTools, Noto, msgpack, tagparser and pierrec/lz4.',
'Optional components downloaded separately: https://github.com/veritr1x/bunker/releases/tag/v2.0.1 and https://www.7-zip.org/license.txt',
(repo/'LICENSE').read_text(encoding='utf8'),(repo/'THIRD_PARTY.md').read_text(encoding='utf8')]
for name,body in files.items():
    if 'license' in name.lower() or name.endswith(('OFL.txt','Go.txt','OpenSSL.txt')):notes.extend([name,body.decode('utf-8','replace')])
add('notices.txt',('\n\n'.join(notes)).replace('\r\n','\n').replace('\n','\r\n').encode('utf-8-sig'))
with tempfile.TemporaryDirectory() as tmp:
    stub=Path(tmp)/'setup.exe'
    subprocess.run([os.environ.get('ZIG','zig'),'cc','-target','x86_64-windows-gnu','-Os','-municode','-Wl,--subsystem,windows','-s',src/'setup.c','-o',stub,'-luser32','-lcomdlg32','-lcomctl32','-lshell32','-lole32','-lgdi32'],check=True)
    opt.out.parent.mkdir(parents=True,exist_ok=True)
    with opt.out.open('wb') as f:
        f.write(stub.read_bytes());at=f.tell()
        for name,data in sorted(files.items()):
            raw=name.encode()
            f.write(struct.pack('<II',len(raw),len(data))+raw+data)
        f.write(struct.pack('<I8sQ',0,b'RNXPKG01',at))
# Re-read the on-disk overlay exactly as the launcher will.
with opt.out.open('rb') as f:
    assert f.read(2)==b'MZ';f.seek(60);pe=int.from_bytes(f.read(4),'little')
    f.seek(pe);assert f.read(6)==b'PE\x00\x00\x64\x86'
    f.seek(pe+24+68);assert f.read(2)==b'\x02\x00'
    f.seek(-16,2);magic,off=struct.unpack('<8sQ',f.read(16))
    assert magic==b'RNXPKG01';f.seek(off)
    for name,data in sorted(files.items()):
        n,l=struct.unpack('<II',f.read(8))
        assert f.read(n).decode()==name and f.read(l)==data
    assert f.read(4)==bytes(4)
print('Verified PE32+ Windows GUI x64, payload files:',len(files),'SHA256:',digest(opt.out.read_bytes()))
