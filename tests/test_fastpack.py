"""Portable 7-Zip integration. Pass a 7zz executable and optionally a missing.tsv."""
from pathlib import Path
import sys, tempfile, subprocess, hashlib, os, unicodedata, shutil
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'setup'))
import engine,fastpack,server_data
from test_tools import field, entry, revision
exe=Path(sys.argv[1]).resolve()
names=[l.split('\t')[2] for l in Path(sys.argv[2]).read_text().splitlines()] if len(sys.argv)>2 else ['2d/bg/ch２_hall.assetbundle','audio/holograｍnoise.assetbundle']
def quiet(*a):pass
def fails(fn,*args):
    try:fn(*args)
    except (fastpack.Unsupported,ValueError):return
    raise AssertionError('bad input accepted')
def verify(out,expected):
    data=(out/'objects.idx').read_bytes()
    records=list(server_data.RECORD.iter_unpack(data))
    assert len(records)==len(expected)
    for k,i,start,n in records:
        raw=(out/fastpack.part(i)).read_bytes()[start:start+n]
        assert raw==expected[k.rstrip(b'\0')]
with tempfile.TemporaryDirectory() as d:
    base=Path(d);src=base/'archive';rev=src/'revisions/0/android';rev.parent.mkdir(parents=True)
    revision(rev)
    contents=bytearray((rev/'list.bin').read_bytes())
    ref={b'assetbundle|fixture-ID':(rev/'assetbundle/text/en/fixture.assetbundle').read_bytes(),b'resources|sample-ID':b'0123456789'}
    for i,rel in enumerate(names):
        raw=hashlib.sha256(str(i).encode()).digest()*25
        ident=str(i).encode();ref[b'assetbundle|'+ident]=raw
        contents+=field(2,entry(rel[:-12].replace('/',')'),raw,ident))
        file=rev/'assetbundle'/unicodedata.normalize('NFKC',rel)
        file.parent.mkdir(parents=True,exist_ok=True);file.write_bytes(raw)
    (rev/'list.bin').write_bytes(contents)
    (rev.parent/'resources').mkdir();(rev/'resources/sample.bin').rename(rev.parent/'resources/sample.bin')
    (rev/'unrelated').write_text('ignored');(rev/'empty').touch()
    (rev.parent/'info.json').write_text('[]')
    arc=base/'test.7z'
    subprocess.run([exe,'a','-bd','-bso0','-ms=4k',arc,'revisions'],cwd=src,check=True)
    with patch.object(server_data,'MAX_PART',max(4096,len(contents)+1)):
        pool=fastpack.unpack(exe,arc,base/'stream',quiet)
        out=base/'out';stats=server_data.stage_server(out,pool.root,None,pool=pool)
        assert not stats['missing'];verify(out,ref)
        assert engine.inventory(out,pool)==engine.inventory(out,pool,readback=True)
        assert engine.same(out,engine.inventory(out,pool))
        assert not (pool.root/'unrelated').exists()
        print('PASS: multi-block 7z, split parts, shared paths, empty file,',len(names),'Unicode paths, MD5, SHA-256 and exact indexed bytes')
        pool.save();restored=fastpack.Pool.restore(pool.root,quiet)
        with patch.object(os,'link',side_effect=AssertionError):
            server_data.stage_server(base/'retry',restored.root,None,pool=restored)
        verify(base/'retry',ref)
        assert not os.path.samefile(base/'retry'/fastpack.part(0),out/fastpack.part(0))
        with (out/fastpack.part(0)).open('r+b') as f:f.write(bytes([f.read(1)[0]^255]))
        fails(engine.inventory,out,pool,quiet,True)
        fails(fastpack.Pool.restore,pool.root,quiet)
        print('PASS: saved extraction, verified retry and rejection of changed part')
    # A bad CRC may not silently change boundaries in the index.
    listing=fastpack.catalog(exe,arc)
    wrong=[(path,n,c^1 if n else c) for path,n,c in listing]
    with patch.object(fastpack,'catalog',return_value=wrong):
        fails(fastpack.unpack,exe,arc,base/'wrong',quiet)
    apk=base/'test.apk';apk.write_bytes(b'fake')
    dest=base/'result'
    with patch.object(engine.prepare,'APK_SHA',engine.sha(apk)),patch.object(engine,'obtain',return_value=exe):
        try:engine.prepare_all(apk,dest,arc)
        except ValueError as exc:assert 'has not started' in str(exc)
        else:raise AssertionError
        assert not list(dest.glob('ReinDump-*'))
        master=base/engine.MASTER;master.write_bytes(b'fake master')
        try:
            with patch.object(engine.seed,'build',side_effect=ValueError('bad master')):
                engine.prepare_all(apk,dest,arc,master)
        except ValueError as exc:assert 'ReinDump-' in str(exc),exc
        else:raise AssertionError
        saved,=dest.glob('ReinDump-*')
        engine.check_platform(saved)
        retried=fastpack.Pool.restore(saved,quiet)
        server_data.stage_server(base/'saved',saved,None,pool=retried);verify(base/'saved',ref)
        with patch.object(fastpack,'unpack',side_effect=fastpack.Unsupported('test')):
            try:engine.prepare_all(apk,base/'fallback',arc)
            except ValueError as exc:assert 'ReinDump-' in str(exc),exc
            else:raise AssertionError
            fallback,=(base/'fallback').glob('ReinDump-*')
            assert (fallback/'revisions/0/android/list.bin').read_bytes()==contents
    print('PASS: CRC rejection, early master check, retained work after seed error, fallback extraction')
