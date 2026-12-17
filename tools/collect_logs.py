"""Collect only Rein NX diagnostic text from the microSD root."""
import argparse
import os
from pathlib import Path
import tempfile
import zipfile

def collect(sd,out):
    base=sd/"rein-nx"
    logs=[p for p in (base/"logs").glob("run-*") if p.is_file() and (p.name.endswith(".log") or p.name.endswith(".log.crash"))]
    for f in ("content/report.json","content/server/missing.tsv"):
        if (base/f).is_file():logs.append(base/f)
    if not logs:raise ValueError("No logs or import report found on the card.")
    if out.exists():raise ValueError("This archive already exists.")
    out.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        staged=Path(tmp)/"logs.zip"
        with zipfile.ZipFile(staged,"w",compression=zipfile.ZIP_DEFLATED) as z:
            for path in sorted(logs):z.write(path,path.relative_to(base).as_posix())
        # Keep the new-output guarantee even if another collection finishes first.
        with staged.open("rb") as src,out.open("xb") as dst:
            import shutil
            try:shutil.copyfileobj(src,dst,1<<20)
            except BaseException:dst.close();out.unlink(missing_ok=True);raise
    print(f"Created {out} ({len(logs)} files).")
if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("--sd",type=Path,required=True);p.add_argument("--out",type=Path,default=Path("rein-diagnostics.zip"))
    a=p.parse_args()
    try:collect(a.sd,a.out)
    except (OSError,ValueError) as e:p.exit(2,f"Error: {e}\n")
