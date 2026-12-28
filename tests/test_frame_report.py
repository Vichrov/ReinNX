from pathlib import Path
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from frame_report import report
head="PERF5 mode=fast gpuProbe=0 freq=1000\n"
def block(seq,t,dt):
    return f"{t} ms  FT5 seq={seq} ticks="+",".join(f"{x:x}" for x in dt)+"\n"
a=block(1,660,[10]*59+[70])
b=block(2,1260,[10]*60)
r=report(head+a+b)
assert r["frames"]==120 and r["p99"]==10 and r["low1"]==25 and r["over50"]==1
c=report(head+a+"660 ms  PAD cursor=0 sensitivity=1\n"+b,"PAD cursor=0",0,.6)
assert c["frames"]==60 and c["fps"]==100
for m in [head+b,head+a+b.replace("seq=2","seq=3"),head+a+b[:-3]+"\n",head+a+a]:
    try:report(m)
    except ValueError:pass
    else:raise AssertionError(m)
o=report("660 ms  EGL PRESENT swaps=60 FPS=90.91 mean_ms=11.00 p50_ms=10.00 p95_ms=10.00 max_ms=70.00 swap_mean_ms=0.1")
assert o["low1"] is None and o["low1_bounds"][0]<=1000/70<=o["low1_bounds"][1]
print("PASS presentation percentiles, tail mean, marker, legacy bounds and discontinuity rejection")
