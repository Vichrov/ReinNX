"""Usage: python3 tests/test_setup_pipeline.py /path/to/your/game.apk
Linux x86_64, C++17, OpenSSL headers, h2. Synthetic master, player and archive.
"""
from pathlib import Path
import tempfile,sys,json,subprocess,hashlib,zipfile,os
from unittest.mock import patch
rootdir=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(rootdir/'setup'))
import engine,seed
from test_tools import revision
def simulate(exe,master,listing,temp,target):
    # Synthetic starter data only; all other preparation uses the production code.
    name=seed.msg(1,seed.msg(1,'IUser'))
    def fixture(port,path,request=b'',session=''):
        if path.endswith('/Check'):return b'\x08\x01'
        if path.endswith('/GetLatestMasterDataVersion'):return seed.msg(1,'20240404193219_100')
        if path.endswith('/RegisterUser'):return b'\x08\x2a'+seed.msg(2,'person')
        if path.endswith('/Auth'):return seed.msg(1,'token')+b'\x20\x2a'
        if path.endswith(('/GameStart','/GetHeaderNotification')):return b''
        if path.endswith('/GetUserDataNameV2'):return name
        if path.endswith('/GetUserData'):return seed.msg(1,seed.msg(1,'IUser')+seed.msg(2,'[{"userId":42}]'))
        raise AssertionError(path)
    with patch.object(seed,'rpc',fixture):return seed.project(1111,target)
if len(sys.argv)!=2:raise SystemExit(__doc__)
with tempfile.TemporaryDirectory() as work:
    checker=Path(work)/'acceptprofile'
    subprocess.run(['c++','-std=c++17','-O2',rootdir/'tests/acceptprofile.cpp',rootdir/'native/bunker_profile.cpp','-lcrypto','-o',checker],check=True)
    root=Path(work);d=revision(root/'android');dest=root/'SD-\u00e9'
    (d/engine.MASTER).write_bytes(b'fake master')
    archive=root/'dump.zip'
    with zipfile.ZipFile(archive,'w') as z:
        for f in d.rglob('*'):
            if f.is_file():z.write(f,'assets/revisions/0/android/'+f.relative_to(d).as_posix())
    seven=os.getenv('TEST_7Z')
    if seven:
        archive=root/'test.7z'
        subprocess.run([seven,'a','-bd','-bso0',str(archive),'android'],cwd=root,check=True)
    with patch.object(engine,'obtain',return_value=seven or 'skipped'),patch.object(seed,'build',simulate):
        info=engine.prepare_all(sys.argv[1],dest,archive,progress=print)
    nx=dest/'rein-nx'; c=nx/'content'
    if seven:
        assert (c/'server/part-0000.bin').exists() and not (c/'server/part-0001.bin').exists()
        assert engine.same(nx,info['files'])
        from server_data import RECORD,fields
        index={k.rstrip(b'\0'):(i,off,n) for k,i,off,n in RECORD.iter_unpack((c/'server/objects.idx').read_bytes())}
        for tag,item in fields((c/'server/list.bin').read_bytes()):
            if tag not in (2,4):continue
            row=dict(fields(item))
            i,off,n=index[(b'assetbundle|' if tag==2 else b'resources|')+row[11]]
            payload=(c/f'server/part-{i:04d}.bin').read_bytes()[off:off+n]
            assert hashlib.md5(payload).hexdigest()==row[10].decode()
            assert i==0
    assert info['offline'] and engine.sha(c/'base.apk')==engine.prepare.APK_SHA
    assert (c/'server/player.seed').read_bytes().startswith(b'RNXSEED1')
    report=json.loads((c/'report.json').read_text())
    assert report['server']['objects']==2 and report['server']['missing']==0 and report['tables']==1
    assert b'\r' not in (c/'verify.tsv').read_bytes()
    for line in (c/'verify.tsv').read_text().splitlines()[1:]:
        digest,sub=line.split('\t');assert engine.sha(c/sub)==digest
    subprocess.run([checker,nx],check=True)
    with zipfile.ZipFile(nx/'bunker-cache/base.apk') as z:
        for n,digest in [(engine.prepare.IL,engine.bunker_profile.IL_HASH),(engine.prepare.META,engine.bunker_profile.META_HASH)]:
            with z.open(n) as member:assert engine.prepare.checksum(member)==digest
    print('PASS: Global APK + synthetic Android archive, unmodified APK bytes, two Octo objects, synthetic seed, native C++ profile unpack and cached APK libil2cpp & metadata hashes.')
