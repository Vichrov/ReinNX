"""Inspect a trusted release build and run its worker on a host Python 3.11+.
Usage: python3 tests/test_setup_exe.py path/to/ReinNX-Setup.exe [game.apk]
This does not execute the Windows GUI. Only test binaries you built yourself.
"""
from pathlib import Path
import hashlib, json, os, re, struct, subprocess, sys, tempfile

def unpack(source, root):
    files=set()
    with source.open('rb') as f:
        assert f.read(2)==b'MZ'
        f.seek(60)
        f.seek(int.from_bytes(f.read(4),'little'))
        assert f.read(6)==b'PE\0\0\x64\x86'
        f.seek(-16,2)
        magic,pos=struct.unpack('<8sQ',f.read(16))
        assert magic==b'RNXPKG01'
        f.seek(0)
        launcher=f.read(pos)
        for text in ['Prepare your microSD','Android assets','Prepare files','Licenses','Export text','Build update','Build fonts','Restore English']:
            assert text.encode('utf-16le') in launcher
        assert 'RNX_RU'.encode('utf-16le') not in launcher
        while True:
            n,=struct.unpack('<I',f.read(4))
            if not n:break
            size,=struct.unpack('<I',f.read(4))
            assert 0<n<300 and size<=64000000
            name=f.read(n).decode()
            assert not name.startswith('/') and '..' not in name and not set(':\\').intersection(name)
            assert name.casefold() not in files
            files.add(name.casefold())
            out=root/name
            out.parent.mkdir(parents=True,exist_ok=True)
            data=f.read(size)
            assert len(data)==size
            if name.startswith(('setup/','tools/','vendor/')) and name.endswith('.py'):
                assert not re.search(r'[\u0400-\u04ff]',data.decode('utf-8')),name
            out.write_bytes(data)
        assert f.tell()+16==source.stat().st_size
    for part in ('locales/','ru-pack','localize.py','.apk','.nro','.rnp','.bin.e'):
        assert not any(part in name for name in files),part
    assert {'python.exe','python311.zip','notices.txt','tools/bin/rein-platform.exe','setup/worker.py','tools/bin/rein-master.exe','setup/languages.py','vendor/bunker/fonts/noto/notosans-400.ttf'}<=files
    print('PASS: x64 Setup, English labels, expected payload, translation helpers and fonts, no game or pretranslated pack.',flush=True)

def main():
    with tempfile.TemporaryDirectory() as work:
        root=Path(work)
        unpack(Path(sys.argv[1]),root)
        out=root/'SD test-\u00e9'
        env={k:v for k,v in os.environ.items() if not k.startswith('RNX_')}
        env.update(RNX_OUT=str(out),RNX_APK=str(root/'missing.apk'))
        cmd=[sys.executable,'-I','-S','-B','-X','utf8','-c',
             'import sys,runpy; sys.path[:0]=["setup","tools","."]; import engine,h2.connection; runpy.run_path("setup/worker.py",run_name="__main__")']
        def run():
            r=subprocess.run(cmd,cwd=root,env=env,capture_output=True,encoding='utf8')
            return r.returncode,r.stdout+r.stderr
        rc,log=run()
        assert rc==1 and 'Select an original Global 3.7.1 APK.' in log, log
        if len(sys.argv)<3:return
        env['RNX_APK']=str(Path(sys.argv[2]).resolve())
        for i in range(2):
            rc,log=run()
            assert rc==0 and 'APK prepared without server data' in log,log
            if i:assert 'No changes needed.' in log,log
        nx=out/'rein-nx'
        assert (nx/'bunker.rnp').is_file()
        state=json.loads((nx/'setup-state.json').read_text('utf8'))
        assert 'ru' not in state['key'] and not state.get('translated')
        with (nx/'content/base.apk').open('rb') as f:
            assert hashlib.file_digest(f,'sha256').hexdigest()==state['key']['apk']
        print('PASS: self-contained worker, error reporting, stock APK, Unicode path and repeat import.')

if __name__=='__main__':main()
