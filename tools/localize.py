"""Export a local text catalogue, validate Russian rows, build a pack and rebuild affected bundles."""
import argparse
import collections
import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT/"vendor/bunker"),str(ROOT/"vendor/lunar-base")]
import check_translations as checks
import language_packs
from server_data import revision_folder

def write(path,data):
    path.parent.mkdir(parents=True,exist_ok=True)
    path.write_text(json.dumps(data,ensure_ascii=False,indent=2,sort_keys=True)+"\n",encoding="utf-8")
def read(path):
    def pairs(items):
        result={}
        for k,v in items:
            if k in result:raise ValueError(f"{path}: duplicate key {k}")
            result[k]=v
        return result
    return json.loads(path.read_text(encoding="utf-8-sig"),object_pairs_hook=pairs)

def extract(dump,out):
    from game_text import read_language,area_of
    revision=revision_folder(dump);root=revision/"assetbundle"
    if out.exists():raise ValueError("Choose an empty export folder.")
    out.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        stage=Path(tmp)/"catalogue";stage.mkdir()
        grouped=collections.defaultdict(dict)
        for k,row in read_language(root,"en").items():grouped[area_of(row.bundle)][k]=row.value
        if not grouped:raise ValueError("No English TextAssets found in assetbundle/text/en.")
        for area,values in grouped.items():write(stage/"game"/area/"en.json",values)
        for src in (ROOT/"locales/ru/game").glob("*/ru.json"):
            area=src.parent.name
            matching={k:v for k,v in read(src).items() if k in grouped.get(area,{})}
            if matching:write(stage/"game"/area/"ru.json",matching)
        stage.rename(out)
    print("Source keys:",sum(map(len,grouped.values())))

def build(work,out):
    coverage=checks.load_coverage(ROOT/"vendor/bunker/coverage.json")
    problems=[];n=0;total=0
    files=list((work/"game").glob("*/en.json"))
    if not files:raise ValueError("Expected game/<section>/en.json in the export.")
    seen=set()
    for en in sorted(files):
        reference=read(en);ru=en.with_name("ru.json");total+=len(reference)
        if not ru.exists():continue
        mapping=read(ru)
        problems.extend(checks.check_file(ru,reference,coverage=coverage))
        repeated=seen.intersection(mapping)
        if repeated:problems.append("Duplicate keys across sections: "+", ".join(sorted(repeated)[:5]))
        seen.update(mapping);n+=sum(bool(v) for v in mapping.values())
    for ru in (work/"game").glob("*/ru.json"):
        if not ru.with_name("en.json").exists():problems.append(f"{ru}: source catalogue missing")
    for section in ("master","bunker"):
        ru=work/section/"ru.json"
        if ru.exists():
            if not ru.with_name("en.json").exists():problems.append(f"{section}: English catalogue missing")
            else:problems.extend(checks.check_file(ru,read(ru.with_name("en.json")),line_breaks=True,coverage=coverage if section=="master" else None))
    if problems:raise ValueError("\n".join(problems[:60]))
    if not n:raise ValueError("No translated rows yet.")
    pack=language_packs.build_pack(work,"ru","Russian");write(out,pack)
    print(f"Done: {n} of {total} keys, pack {pack['version']}")
def repack(revision,pack,out):
    binary=ROOT/"tools/bin"/("rein-bundles.exe" if os.name=="nt" else "rein-bundles-linux-amd64")
    if not os.environ.get("REIN_BUNDLES") and os.name!="nt" and (platform.system()!="Linux" or platform.machine().lower() not in ("x86_64","amd64")):
        raise ValueError("Build tools/bundles with go build and set REIN_BUNDLES to the executable.")
    exe=os.environ.get("REIN_BUNDLES",str(binary));subprocess.run([exe,"-revision",str(revision),"-pack",str(pack),"-out",str(out)],check=True)
if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__);cmd=p.add_subparsers(dest="cmd",required=True)
    a=cmd.add_parser("extract");a.add_argument("--dump",type=Path,required=True);a.add_argument("--out",type=Path,required=True)
    a=cmd.add_parser("pack");a.add_argument("--catalogue",type=Path,required=True);a.add_argument("--out",type=Path,required=True)
    a=cmd.add_parser("repack");a.add_argument("--dump",type=Path,required=True);a.add_argument("--pack",type=Path,required=True);a.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    try:
        if a.cmd=="extract":extract(a.dump,a.out)
        elif a.cmd=="pack":build(a.catalogue,a.out)
        else:repack(revision_folder(a.dump),a.pack,a.out)
    except (OSError,ValueError,RuntimeError,subprocess.CalledProcessError) as e:p.exit(2,f"Error: {e}\n")
