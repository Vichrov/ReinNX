"""Optional argv[1] = missing.tsv. All object payloads generated locally."""
import sys,tempfile,unicodedata,zipfile,importlib.util
from pathlib import Path
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'setup'))
import engine
from test_tools import field,entry,revision
data=engine.server_data
if len(sys.argv)>2:
    spec=importlib.util.spec_from_file_location('previous',sys.argv[2])
    data=importlib.util.module_from_spec(spec);spec.loader.exec_module(data)
names=['2d/bg/ch２_hall.assetbundle','audio/holograｍnoise.assetbundle','test/ch５_anim.assetbundle']
if len(sys.argv)>1:names=[row.split('\t')[2] for row in Path(sys.argv[1]).read_text().splitlines()]
with tempfile.TemporaryDirectory() as t:
    root=Path(t)
    for mode in ['ascii','latin1','cp1252','cp1251','unknown','original','corrupt','absent']:
        rev=root/mode;rev.mkdir()
        catalog=bytearray();payloads=[]
        for i,rel in enumerate(names):
            raw=(str(i).encode()+b'-')*300
            payloads.append(raw)
            catalog+=field(2,entry(rel[:-12].replace('/',')'),raw,str(i).encode()))
            if mode=='absent':continue
            if mode in ('latin1','cp1252','cp1251'):name=rel.encode().decode(mode,errors='replace')
            elif mode=='unknown':name=''.join(c if c.isascii() else '_' for c in rel)
            elif mode=='original':name=rel
            else:name=unicodedata.normalize('NFKC',rel)
            f=rev/'assetbundle'/name;f.parent.mkdir(parents=True,exist_ok=True)
            f.write_bytes(raw if mode!='corrupt' else b'!'*len(raw))
        (rev/'list.bin').write_bytes(catalog)
        out=root/(mode+'-packed')
        stats=data.stage_server(out,rev,None)
        print(mode,len(names),'objects, missing',stats['missing'])
        if len(sys.argv)>2:
            assert stats['missing']==len(names);sys.exit()
        if mode in ('corrupt','absent'):
            assert stats['missing']==len(names) and not stats['objects']
        else:
            assert stats['objects']==len(names) and not stats['missing']
            for key,part,start,n in data.RECORD.iter_unpack((out/'objects.idx').read_bytes()):
                i=int(key.rstrip(b'\0').split(b'|')[1])
                assert (out/f'part-{part:04d}.bin').read_bytes()[start:start+n]==payloads[i]
    rev=revision(root/'fixture')
    archive=root/'dump.zip'
    with zipfile.ZipFile(archive,'w') as z:
        for f in rev.rglob('*'):
            if f.is_file():z.write(f,'revisions/0/android/'+f.relative_to(rev).as_posix())
    apk=root/'sample.apk';apk.write_bytes(b'fixture')
    with patch.object(engine.prepare,'APK_SHA',engine.sha(apk)):
        try:engine.prepare_all(apk,root/'out',archive)
        except ValueError as exc:assert 'ReinDump-' in str(exc)
        else:raise AssertionError
    saved,=(root/'out').glob('ReinDump-*')
    assert (saved/'revisions/0/android/list.bin').read_bytes()==(rev/'list.bin').read_bytes()
    print('PASS: extraction retained on preparation error')
