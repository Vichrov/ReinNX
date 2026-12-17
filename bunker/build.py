"""Go 1.25.8. Build the AArch64 service image with a deterministic runtime overlay."""
import subprocess,os,sys,json,tempfile,re
from pathlib import Path
assert subprocess.check_output(['go','env','GOVERSION']).strip()==b'go1.25.8'
root=Path(subprocess.check_output(['go','env','GOROOT'],text=True).strip())/'src/runtime'
with tempfile.TemporaryDirectory() as tmp:
    files={}
    for name in ('proc.go','malloc.go'):
        src=root/name
        text=src.read_text()
        if name=='malloc.go':
            text=re.sub(r'(?m)^\s*heapAddrBits = .*$',r'\n heapAddrBits = 40',text)
            text=re.sub(r'(?m)^\s*logHeapArenaBytes = .*$',r'\n logHeapArenaBytes = 22',text)
        else:
            text=text.replace('const haveSysmon = GOARCH != "wasm"','const haveSysmon = false')
            for func in ['startTemplateThread','gdestroy','dolockOSThread','dounlockOSThread']:
                i=text.index('func '+func+'(');j=text.index('\n}',i)
                text=text[:i]+text[i:j].replace('GOARCH == "wasm"','true')+text[j:]
        dest=Path(tmp)/name
        dest.write_text(text)
        files[str(src)]=str(dest)
    cfg=Path(tmp)/'overlay.json';cfg.write_text(json.dumps({'Replace':files}))
    subprocess.run(['go','build','-buildvcs=false','-tags=rein_horizon,netgo,osusergo','-overlay',str(cfg),'-trimpath','-buildmode=pie','-ldflags=-s -w -buildid=','-o',sys.argv[1],'./cmd/nx'],check=True,env=dict(os.environ,GOARCH='arm64',GOOS='linux',CGO_ENABLED='0'))
