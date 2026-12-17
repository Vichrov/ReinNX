"""Developer CLI for importing a local Android copy. The Windows app only uses apk_input."""
import argparse, json, os, struct, tempfile, zipfile
from pathlib import Path
from apk_input import APK_SHA, IL, META, PACKAGE, assemble, checksum, safe_name

def prepare(args):
    out=args.out.resolve();dest=out/"rein-nx/content"
    if dest.exists():raise ValueError(f"Output already exists at {dest}. Select an empty output folder.")
    ru_pack=getattr(args,"ru_pack",None)
    if ru_pack and not args.dump:
        raise ValueError("Translation requires additional assets (--dump). For a Unity test, use --apk and --out only.")
    if args.dump:
        from server_data import revision_folder
        revision=revision_folder(args.dump)
    if ru_pack and not ru_pack.is_file():
        raise ValueError(f"Cannot find language pack {ru_pack}")
    dest.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent,prefix=".prepare-") as raw:
        temp=Path(raw);stage=temp/"content";stage.mkdir()
        report=assemble(args.apk,stage,temp)
        overlay=None
        if ru_pack:
            from localize import repack
            from patch_fonts import apply
            overlay=temp/"translated"
            repack(revision,ru_pack,overlay)
            report["font_objects_files"]=apply(stage)
            hashes=report["sha256"]
            for name in ["base.apk",*report["font_objects_files"]]:
                with (stage/name).open("rb") as f:hashes[name]=checksum(f)
            (stage/"verify.tsv").write_text("REIN-NX-1\n"+"".join(h+"\t"+nm+"\n" for nm,h in sorted(hashes.items())),encoding="utf-8",newline="\n")
            report["ru_pack"]=args.ru_pack.name
        if args.dump or args.master:
            from server_data import stage_server
            report["server"]=stage_server(stage/"server",args.dump,args.master,overlay)
        (stage/"report.json").write_text(json.dumps(report,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
        stage.rename(dest)
    print(f"Output: {dest}. ARM64 libraries verified: {len(report['libraries'])}.")
    print("Original IL2CPP and metadata pair verified." if report["exact_global_pair"] else "Global 3.7.1 hash mismatch. Only ELF diagnostics are available.")

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--apk",required=True,nargs="+",type=Path);p.add_argument("--out",required=True,type=Path)
    p.add_argument("--dump",type=Path,help="Extracted Android assets folder or revisions/0")
    p.add_argument("--ru-pack",type=Path,help="Bunker v1 ru-pack.json; rebuild text bundles and fonts")
    p.add_argument("--master",type=Path,help="Global 20240404193219.bin.e")
    try:prepare(p.parse_args())
    except (OSError,ValueError,RuntimeError,zipfile.BadZipFile,struct.error,IndexError,KeyError) as e:
        p.exit(2,f"Error: {e}\n")
