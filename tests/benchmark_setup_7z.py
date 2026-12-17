"""Linux host microbenchmark. Run with path to 7zz and optional previous source tree.
Does not read any user files or run the game. Includes cleanup. Requires test_tools dependencies.
"""
import json, random, statistics, subprocess, sys, tempfile, time, shutil, os
from pathlib import Path
src=Path(__file__).resolve().parents[1]
if sys.argv[1]=='--sample':
    sys.path.insert(0,str(Path(sys.argv[2])/'setup'))
    import engine
    exe,arc=map(Path,sys.argv[3:5])
    engine.obtain=lambda *args:exe
    with tempfile.TemporaryDirectory(dir=arc.parent) as tmp:
        root=Path(tmp);out=root/'packed';start=time.perf_counter()
        engine.fingerprint(arc)
        if hasattr(engine,'fastpack'):pool=engine.fastpack.unpack(exe,arc,root/'dump',lambda *a:None)
        else:pool=None;engine.extract(arc,root/'dump',lambda *a:None)
        rev=engine.server_data.revision_folder(root/'dump')
        opts=dict(pool=pool) if pool else {}
        stats=engine.server_data.stage_server(out,rev,None,**opts)
        assert stats['objects']==25002 and not stats['missing'],stats
        assert len(engine.inventory(out,**opts))==5
        t=time.perf_counter()
        count=sum(len(files) for _,_,files in os.walk(root/'dump'))
        excluded=time.perf_counter()-t
    print(json.dumps(dict(files=count,total=round(time.perf_counter()-start-excluded,4))))
    sys.exit(0)
from test_tools import field,entry,revision
exe=Path(sys.argv[1]).resolve()
trees=[src]+[Path(p).resolve() for p in sys.argv[2:]]
times={p:[] for p in trees}
with tempfile.TemporaryDirectory() as name:
    base=Path(name)
    rev=revision(base/'raw');idx=bytearray((rev/'list.bin').read_bytes())
    rng=random.Random(78)
    for i in range(25000):
        label=f'tiles/{i//500}/object_{i:06d}'
        p=rev/'assetbundle'/(label+'.assetbundle');p.parent.mkdir(parents=True,exist_ok=True)
        data=rng.randbytes(1024+i%8192)
        p.write_bytes(data)
        idx+=field(2,entry(label.replace('/',')'),data,str(i).encode()))
    (rev/'list.bin').write_bytes(idx)
    d=base/'dump/revisions/0/android';d.parent.mkdir(parents=True);rev.rename(d)
    arc=base/'many.7z'
    subprocess.run([exe,'a','-mx=1','-ms=16m','-bd','-bso0',arc,'revisions'],cwd=base/'dump',check=True)
    shutil.rmtree(base/'dump')
    print('Archive bytes',arc.stat().st_size)
    for i in range(5):
        for tree in trees[::(-1 if i%2 else 1)]:
            data=json.loads(subprocess.check_output([sys.executable,__file__,'--sample',tree,exe,arc]))
            print(tree,data,flush=True)
            times[tree].append(data['total'])
    for tree,lst in times.items():print(tree,'median',statistics.median(lst))
