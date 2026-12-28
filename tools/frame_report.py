#!/usr/bin/env python3
"""Read recorded ReinNX logs offline. Times are milliseconds since journal start."""
import argparse, json, math, re, statistics
from pathlib import Path
from statistics import mean

def pct(values, p):
    s=sorted(values)
    return s[max(0,math.ceil(p*len(s)/100)-1)]

def low(samples):
    slow=sorted(samples,reverse=True)[:(len(samples)+99)//100]
    return 1000/mean(slow)

def scan(text):
    for line in text.splitlines():
        m=re.match(r"\s*(\d+) ms\s+(.*)",line)
        if m: yield int(m[1]),m[2]

def fields(line):
    return {k:float(v) for k,v in re.findall(r"\b(\w+)=(-?\d+(?:\.\d+)?)",line)}

def report(text,marker=None,skip=0,seconds=None,occurrence=1):
    rows=list(scan(text))
    markers=[t for t,s in rows if marker and s.startswith(marker)]
    if marker and (occurrence<1 or occurrence>len(markers)):raise ValueError("Selected marker not recorded")
    start=(markers[occurrence-1] if marker else 0)+skip*1000
    end=start+seconds*1000 if seconds else math.inf
    if end<=start:raise ValueError("Empty window")
    def inrange(t):return start<=t<=end
    def select(prefix):return [(t,fields(s)) for t,s in rows if inrange(t) and s.startswith(prefix)]
    r=dict(from_ms=start,to_ms=end if math.isfinite(end) else None,
           journal_drops_in_file=sum(map(int,re.findall(r'JOURNAL dropped=(\d+)',text))))
    headers=re.findall(r'^PERF5 mode=(\w+) gpuProbe=(\d+) freq=(\d+)',text,re.M)
    blocks=select("EGL PRESENT swaps=60 ")
    costs=select("FRAME_COST n=60 ")
    if headers:
        if len(headers)!=1:raise ValueError("One run per file is required")
        mode,gpu,freq=headers[0];r.update(mode=mode,gpuProbe=int(gpu))
        series=[]
        invalid=False
        for t,line in rows:
            if not line.startswith("FT5 "):continue
            m=re.fullmatch(r'FT5 seq=(\d+) ticks=([a-f0-9,]+)',line)
            if not m or len(m[2].split(','))!=60 or any(not x for x in m[2].split(',')):
                if inrange(t):invalid=True
                continue
            dt=[1000*int(x,16)/int(freq) for x in m[2].split(',')]
            if min(dt)<=0:
                if inrange(t):invalid=True
                continue
            series.append((int(m[1]),t,dt))
        relevant=[s for s in series if s[1]>=start and s[1]-sum(s[2])<=end]
        if not relevant:raise ValueError("No complete FT5 window")
        if any(b[0]!=a[0]+1 or abs(b[1]-a[1]-sum(b[2]))>150 for a,b in zip(relevant,relevant[1:])):
            invalid=True
        if start==0 and relevant[0][0]!=1:invalid=True
        if any(t>relevant[-1][1]+150 for t,_ in blocks):invalid=True
        if seconds and (relevant[0][1]-sum(relevant[0][2])>start+2 or relevant[-1][1]<end):invalid=True
        if invalid:raise ValueError("Missing or discontinuous FT5 samples. Select a complete interval.")
        samples=[]
        for seq,t,dt in relevant:
            now=t-sum(dt)
            for x in dt:
                # Keep only intervals entirely inside the request.
                if now>=start and now+x<=end:samples.append(x)
                now+=x
        if not samples:raise ValueError("No measured frames")
        r.update(frames=len(samples),fps=1000/mean(samples),low1=low(samples),
            p50=pct(samples,50),p95=pct(samples,95),p99=pct(samples,99),peak_ms=max(samples),
            over50=sum(x>50 for x in samples),over100=sum(x>100 for x in samples),
            over250=sum(x>250 for x in samples),covered_s=sum(samples)/1000)
        gpu=[d['span_us']/1000 for t,d in select("GPU5 frame=") if 'span_us' in d]
        if gpu:r.update(gpu_spans=len(gpu),gpu_span_median_ms=statistics.median(gpu))
        worst=select("COST5 worst=")
        if worst:r["slowest_player_iteration"]=max(worst,key=lambda x:x[1]['work_us'])
    else:
        # Legacy logs store ranks 30, 57, 60 in each block. Monotonicity
        # and two-decimal rounding bound the sum of the worst 1%, not its value.
        if not blocks:raise ValueError("No complete EGL PRESENT records")
        lower=[];upper=[]
        for _,d in blocks:
            a,b,c=(d[k] for k in ("p50_ms","p95_ms","max_ms"))
            if not 0<=a<=b<=c:raise ValueError("Bad quantiles")
            lower.extend([0]*29+[max(0,a-.005)]*27+[max(0,b-.005)]*3+[max(0,c-.005)])
            upper.extend([a+.005]*30+[b+.005]*27+[c+.005]*3)
        avg=[d["mean_ms"] for _,d in blocks]
        r.update(mode='legacy',frames=len(lower),fps=1000/mean(avg),low1=None,
            low1_bounds=[low(upper),low(lower)],covered_s=sum(avg)*.06,
            median_block_p50=statistics.median(d['p50_ms'] for _,d in blocks),
            median_block_p95=statistics.median(d['p95_ms'] for _,d in blocks),
            peak_ms=max(upper)-.005,
            blocks_with_over100=sum(d['max_ms']>100 for _,d in blocks),
            blocks_under20=sum(d['FPS']<20 for _,d in blocks),
            blocks_over28=sum(d['FPS']>=28 for _,d in blocks))
    if blocks:r.update(egl_blocks=len(blocks),swap_mean_ms=mean(d['swap_mean_ms'] for _,d in blocks))
    if costs:
        worst=max(costs,key=lambda x:x[1]['pad_peak_ms'])
        r.update(main_blocks=len(costs),worst_pad_block=worst,
            pad_total_s=sum(d['pad_mean_ms'] for _,d in costs)*.06,
            scans=int(sum(d['scans'] for _,d in costs)),reused=int(sum(d['reused'] for _,d in costs)))
        for key in ('scans','gl_link_ms'):
            group=[d for _,d in costs if d[key]>0]
            r[key+'_blocks']=len(group)
        r['pad_over100']=sum(d['pad_peak_ms']>100 for _,d in costs)
        r['pad_over33']=sum(d['pad_peak_ms']>100/3 for _,d in costs)
        r['pad_over100_no_gl']=sum(d['pad_peak_ms']>100 and not d['gl_link_ms'] and not d['gl_compile_ms'] for _,d in costs)
    cpu=select('PERF main_cpu_pct=')
    if cpu:r.update(median_block_main_cpu_pct=statistics.median(v['main_cpu_pct'] for _,v in cpu),
                    main_cpu_ms=mean(v['main_cpu_ms'] for _,v in cpu),
                    cap_request_ms=mean(v['cap_target_sleep_ms'] for _,v in cpu))
    return r

if __name__=='__main__':
    a=argparse.ArgumentParser(description=__doc__)
    a.add_argument('file',nargs='+',type=Path)
    a.add_argument('--marker',help='Start at this event prefix, e.g. PAD cursor=0')
    a.add_argument('--occurrence',type=int,default=1)
    a.add_argument('--skip',type=float,default=0,help='Seconds from origin or marker')
    a.add_argument('--seconds',type=float,help='Length in seconds')
    p=a.parse_args()
    for f in p.file:
        try:result=report(f.read_text(errors='replace'),p.marker,p.skip,p.seconds,p.occurrence)
        except (ValueError,KeyError,ZeroDivisionError) as e:a.error(f'{f}: {e}')
        print(json.dumps({f.name:result},ensure_ascii=False,indent=2))
