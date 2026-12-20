import os, sys, traceback, time
sys.stdout.reconfigure(encoding='utf-8',errors='replace',line_buffering=True)
sys.stderr.reconfigure(encoding='utf-8',errors='replace')
begin=time.monotonic()
highest=0
def status(n,s):
    global highest
    elapsed=int(time.monotonic()-begin)
    highest=max(highest,n)
    prefix=f'{elapsed//60:02}:{elapsed%60:02}  '
    line=str(s).replace('\n',' ').replace('\r',' ')
    print(f'@{highest if n>=0 else n} '+prefix+line,flush=True)
try:
    import engine
    read=lambda k: os.environ.get('RNX_'+k,'').strip().strip('"')
    action=read("ACTION")
    if action in ("export","build","restore","fonts","import"):
        import languages
        languages.run(action,read("OUT"),read("LANG"),status,read("PACK"))
        sys.exit(11)
    result=engine.prepare_all(read('APK'),read('OUT'),read('DUMP') or None,read('MASTER') or None,progress=status,readback=read('READBACK')=='1')
    if result.get('update'):
        status(100,'Profile ready')
        sys.exit(10)
    status(100,'Offline files ready' if result['offline'] else 'APK prepared without server data')
except Exception as e:
    traceback.print_exc()
    status(-1,str(e)[:1100])
    raise SystemExit(1)
