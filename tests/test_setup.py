"""Portable engine checks, no proprietary files committed. Pass a local original Global APK for full import."""
import sys, tempfile, shutil, zipfile, os, json
from pathlib import Path
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'setup'))
import engine
from test_tools import revision, archive
def ignored(*args):pass
def bad(fn,*args):
    try:fn(*args)
    except ValueError:return
    raise AssertionError('unsafe input accepted')
with tempfile.TemporaryDirectory() as work:
    root=Path(work)
    # Component cache hits must be verified before an executable can run.
    with patch.object(engine,'cache',lambda:root),patch.object(engine.urllib.request,'urlopen',side_effect=AssertionError):
        (root/'x').write_bytes(b'local')
        with patch.dict(engine.DEPS,{'x':('https://invalid.invalid',engine.sha(root/'x'))}):assert engine.obtain('x',ignored)==root/'x'
    archive(root/'bad.zip',{'../bad':b'no'})
    bad(engine.extract,root/'bad.zip',root/'extract',ignored)
    bad(engine.prepare_all,root/'bad.zip',root/'out')
    rev=revision(root/'android');engine.check_platform(rev)
    obj=rev/'assetbundle/text/en/fixture.assetbundle'
    obj.write_bytes(b'not a Unity asset')
    bad(engine.check_platform,rev)
    print('PASS: cached component, rejected ZIP traversal, bad APK, Android bundle detected, invalid bundle rejected.')
    if len(sys.argv)>1:
        apk=Path(sys.argv[1]);out=root/'SD Image-\u00e9'
        info=engine.prepare_all(apk,out,progress=print)
        save=out/'rein-nx/save';save.mkdir();(save/'test').write_bytes(b'unmodified')
        with patch.object(engine.prepare,'assemble',side_effect=AssertionError):
            assert engine.prepare_all(apk,out,progress=print)==info
        assert (save/'test').read_bytes()==b'unmodified'
        # Older Setup builds stored an optional language-pack hash under "ru".
        # Reuse stock data, but do not replace a customized build in place.
        state=out/'rein-nx/setup-state.json'
        old=json.loads(state.read_text('utf8'))
        old['key']['ru']=None
        old['translated']=False
        state.write_text(json.dumps(old),'utf8')
        with patch.object(engine.prepare,'assemble',side_effect=AssertionError):
            assert engine.prepare_all(apk,out)==old
            old['key']['ru']='a'*64
            old['translated']=True
            state.write_text(json.dumps(old),'utf8')
            bad(engine.prepare_all,apk,out)
        assert json.loads(state.read_text('utf8'))==old
        assert (save/'test').read_bytes()==b'unmodified'
        print('PASS: reuse old stock output and refuse in-place replacement of a customized build.')
        src=root/'server';src.mkdir()
        (src/'master.bin.e').write_bytes(b'test');(src/'list.bin').write_bytes(b'test')
        bad(engine.prepare_all,apk,out,src)
        shutil.copyfile(rev/'list.bin',src/'list.bin')
        def dummy(exe,m,l,work,dest):(dest/'player.seed').write_bytes(b'synthetic')
        with patch.object(engine,'obtain',return_value='no server'),patch.object(engine.seed,'build',dummy):
            assert engine.prepare_all(apk,out,src)['update']
        assert len(list((out/'ReinUpdate/rein-nx').rglob('*.*')))==1
        with patch.object(engine,'obtain',side_effect=AssertionError):
            assert engine.prepare_all(apk,out,src)['update']
        assert (out/'ReinUpdate/rein-nx/content/server/player.seed').read_bytes()==b'synthetic'
        assert (save/'test').read_bytes()==b'unmodified'
        print('PASS: Global APK',len(info['files']),'files, repeated run, saves preserved. Update-only mode tested with synthetic seed.')
