"""Private, offline translation workspaces for a prepared Global installation."""
from collections import Counter
import hashlib, json, os, re, shutil, struct, subprocess, tempfile, time
from pathlib import Path
import unicodedata

ROOT = Path(__file__).resolve().parents[1]
# Bunker scripts/game_text.py (MIT), with the same numbered correction priority.
AREAS = dict(main="story_main", main_story_title="story_main", sub="story_sub",
             side="story_side", library="library", report="library", cage_memory="library",
             stained_glass="library", skill="skill", ability="ability", possession="possession",
             costume_emblem="possession", quest="quest", mission="mission", shop="shop",
             gacha="shop", gacha_title="shop")
TOKEN = re.compile(r'<[/!]?[A-Za-z#][^<>\n]*>|\{[^{}\n]*\}|[{}]|%(?:\d+\$)?[sdif]|\\[nrt]')
def read(p):
    def pairs(items):
        d={}
        for k,v in items:
            if k in d:raise ValueError(f"{p}: duplicate key {k}")
            d[k]=v
        return d
    if p.stat().st_size>128<<20:raise ValueError(f"Too large: {p}")
    try:return json.loads(p.read_text("utf-8-sig"),object_pairs_hook=pairs)
    except json.JSONDecodeError as e:raise ValueError(f"{p}: {e}") from e

def write(p,d):
    p.parent.mkdir(parents=True,exist_ok=True)
    p.write_text(json.dumps(d,ensure_ascii=False,sort_keys=True,indent=2)+"\n","utf8",newline="\n")

def digest(p):
    with p.open("rb") as f:return hashlib.file_digest(f,"sha256").hexdigest()

def helper(name,*args):
    exe=ROOT/"tools/bin"/(name+(".exe" if os.name=="nt" else "-linux-amd64"))
    r=subprocess.run([exe,*map(str,args)],capture_output=True,creationflags=getattr(subprocess,"CREATE_NO_WINDOW",0))
    if r.returncode:raise ValueError(name+": "+(r.stderr+r.stdout).decode("utf8","replace")[:650])
    if r.stdout:print(r.stdout.decode("utf8","replace"))

def groups(bundles,master,bunker):
    sources={s:{} for s in ("en","ja","ko")}
    for path,rows in sorted(bundles.items()):
        _,lang,rel=path.split(")",2)
        rank=re.search(r"_(\d+)$",rel)
        n=int(rank[1]) if rank else -1
        area=AREAS.get(rel.split(")")[0],"ui")
        for key,text in rows.items():
            current=sources[lang].get(key)
            if current is None or n>=current[0]:sources[lang][key]=(n,area,text)
    if not sources["en"]:raise ValueError("No English TextAsset rows in the selected store.")
    result={}
    for key,(_,area,_) in sources["en"].items():
        result.setdefault("game/"+area,{})[key]={lang:m[key][2] for lang,m in sources.items() if key in m}
    result["master"]={k:{lang:m[k] for lang,m in master.items() if k in m} for k in master["en"]}
    result["bunker"]={k:{"en":v} for k,v in bunker.items()}
    return result

def validate(orig,value,game):
    if not isinstance(value,str):raise ValueError("expected a string")
    value=unicodedata.normalize("NFC",value)
    if not value or value==orig:return ""
    if not value.strip() or "\0" in value or (game and any(c in value for c in "\r\n")):
        raise ValueError(r"invalid whitespace or line break (game JSON uses \\n)")
    if len(value.encode())>65535:raise ValueError("text exceeds 65535 bytes")
    if Counter(TOKEN.findall(orig))!=Counter(TOKEN.findall(value)):
        raise ValueError("tags, placeholders or escapes changed")
    if re.findall("<[^<>]+>",orig)!=re.findall("<[^<>]+>",value):
        raise ValueError("markup order changed")
    return value

def catalogue(server,tmp,status):
    status(8,"Reading English, Japanese and Korean text bundles")
    helper("rein-platform","-indexed","-revision",server,"-out",tmp/"game.json")
    status(33,"Reading the five master text tables")
    helper("rein-master",server/"master.bin.e","-",tmp/"master.json")
    data=groups(read(tmp/"game.json"),read(tmp/"master.json"),read(ROOT/"bunker/internal/bunkertext/en.json"))
    sources={p:digest(server/p) for p in ("list.bin","objects.idx","master.bin.e")}
    return data,sources

def chunks(data):
    for group,entries in sorted(data.items()):
        keys=sorted(entries)
        for i in range(0,len(keys),80):
            yield f"{group}/{i//80+1:04d}.json",{k:entries[k] for k in keys[i:i+80]}

def export(work,stage,data,sources,code):
    if work.exists():raise ValueError(f"Existing translations protected. Edit {work}/target or choose another code.")
    stage.mkdir()
    for name,rows in chunks(data):
        for lang in ("en","ja","ko","target"):
            vals={k:v.get("en" if lang=="target" else lang) for k,v in rows.items()}
            vals={k:v for k,v in vals.items() if v is not None}
            if vals:write(stage/lang/name,vals)
    write(stage/"project.json",dict(version=1,language=code,source=sources,counts={k:len(v) for k,v in data.items()}))
    (stage/"Qwen.txt").write_text(
        f"Translate the JSON values from English to {code}. Return only the flat JSON object, without Markdown. "
        r"Keep keys unchanged. Keep tags, placeholders, escaped line breaks (\\n in game JSON) and other control codes. "
        "Use concise natural text for game UI. Keep names consistent. Do not invent text.\n","utf8")
    (stage/"README.txt").write_text(
        "Edit only target/. Each file starts as English. Unchanged, omitted or empty values fall back to English. "
        "Use en/, ja/ and ko/ for reference. Build with the same language code. Keep this folder private.\n","utf8")
    work.parent.mkdir(exist_ok=True)
    stage.rename(work)

def collect(work,data,code,sources):
    manifest=read(work/"project.json")
    if manifest.get("language")!=code or manifest.get("source")!=sources or manifest.get("version")!=1:
        raise ValueError("Translation project and PC game data do not match.")
    out={s:{} for s in ["game","master","bunker"]}
    known=set()
    for name,rows in chunks(data):
        known.add(name)
        path=work/"target"/name
        if not path.exists():continue
        mapping=read(path)
        if not isinstance(mapping,dict):raise ValueError(f"{path}: expected a JSON object")
        section=name.split("/")[0]
        for k,v in mapping.items():
            if k not in rows:raise ValueError(f"{path}: unknown key {k}")
            try:value=validate(rows[k]["en"],v,section=="game")
            except ValueError as e:raise ValueError(f"{name} / {k}: {e}") from e
            if value:out[section][k]=value
    for p in (work/"target").rglob("*.json"):
        if p.relative_to(work/"target").as_posix() not in known:raise ValueError(f"Unexpected translation file: {p}")
    if not any(out.values()):raise ValueError("No changes yet. Edit the values in target or use Restore English.")
    return out

def install(source,dest):
    old=source.parent/"previous"
    if dest.exists():
        if not (dest/"ReinNX.generated").is_file():raise ValueError(f"Refusing to overwrite {dest}")
        dest.rename(old)
    try:source.rename(dest)
    except BaseException:
        if old.exists():old.rename(dest)
        raise

def fonts(nx,dest,stage,status):
    import apk_input,bunker_profile,patch_fonts
    base=nx/"content"
    target=stage/"rein-nx/content"
    if digest(base/"base.apk")!=apk_input.APK_SHA:raise ValueError("Expected the original PC Setup output.")
    for name in ("base.apk",*patch_fonts.game_fonts.ANDROID_FONT_FILES):
        f=target/name;f.parent.mkdir(exist_ok=True,parents=True)
        shutil.copyfile(base/name,f)
    status(25,"Merging Noto glyphs into three Unity fonts")
    files=patch_fonts.apply(target)
    hashes={n:h for h,n in (ln.split("\t") for ln in (base/"verify.tsv").read_text("utf8").splitlines()[1:])}
    for name in ["base.apk",*files]:hashes[name]=digest(target/name)
    (target/"verify.tsv").write_text("REIN-NX-1\n"+"".join(h+"\t"+n+"\n" for n,h in sorted(hashes.items())),"utf8",newline="\n")
    status(85,"Rebuilding the matching Bunker profile")
    bunker_profile.make(target/"base.apk",target.parent/"bunker.rnp",source_hash=hashes["base.apk"])
    (stage/"ReinNX.generated").touch()
    install(stage,dest)

def run(action,folder,code,status):
    if not re.fullmatch(r"[a-zA-Z]{2,3}(?:-[a-zA-Z0-9]{2,8}){0,3}",code) or code.lower() in ("con","prn","aux","nul"):
        raise ValueError("Enter a language code such as ru, pl or pt-BR.")
    root=Path(folder).resolve()
    nx=root/"rein-nx";server=nx/"content/server"
    if not (server/"objects.idx").is_file():raise ValueError("Output folder must be the prepared PC folder containing rein-nx/content/server/objects.idx.")
    work=root/"Translations"/code
    with tempfile.TemporaryDirectory(dir=root,prefix=".language-") as tmp:
        tmp=Path(tmp);stage=tmp/"new"
        if action=="fonts":
            fonts(nx,root/"FontUpdate",stage,status)
            status(100,"FontUpdate ready. Copy its rein-nx folder once.")
            return
        if action=="restore":
            pack=dict(game={},master={},bunker={});code="en"
        else:
            if action=="export" and work.exists():raise ValueError(f"Already exported. Your edits are safe in {work}/target")
            data,sources=catalogue(server,tmp,status)
            if action=="export":
                status(55,"Writing editable JSON in batches of 80 keys")
                export(work,stage,data,sources,code)
                status(100,f"Exported {sum(map(len,data.values())):,} keys to Translations/{code}/target")
                return
            if action!="build":raise ValueError("Unknown language action")
            status(45,"Checking translated keys, markup and placeholders")
            pack=collect(work,data,code,sources)
        counts={k:len(v) for k,v in pack.items()}
        ranges=read(ROOT/"vendor/bunker/coverage.json")["ranges"]
        supported={chr(i) for a,b in ranges for i in range(a,b+1)}
        missing=sorted({c for sect in ("game","master") for text in pack[sect].values() for c in text if c not in supported})
        status(56,"Rebuilding affected bundles and verifying text")
        update=stage/"rein-nx/content/server";update.mkdir(parents=True)
        stamp=time.time_ns()//1000000
        marker=root/"LanguageUpdate/rein-nx/content/server/language.rev"
        if marker.is_file():stamp=max(stamp,struct.unpack("<Q",marker.read_bytes())[0]+1000)
        write(tmp/"words.json",pack["game"])
        helper("rein-platform","-indexed","-revision",server,"-out",update,"-pack",tmp/"words.json","-number",stamp//1000)
        status(86,"Preparing master and embedded Bunker strings")
        master=update/"master.bin.e"
        if pack["master"]:
            write(tmp/"tables.json",pack["master"])
            helper("rein-master",server/"master.bin.e",tmp/"tables.json",master)
        else:shutil.copyfile(server/"master.bin.e",master)
        write(update/"language.json",dict(language=code,bunker=pack["bunker"],master=pack["master"]))
        if (update/"language.json").stat().st_size>4<<20:raise ValueError("Server language file exceeds 4 MiB.")
        (update/"language.rev").write_bytes(struct.pack("<Q",stamp))
        write(stage/"report.json",dict(language=code,changed=counts,possible_missing_glyphs=missing,
             sha256={p.name:digest(p) for p in update.iterdir()}))
        (stage/"ReinNX.generated").touch()
        install(stage,root/"LanguageUpdate")
        status(100,f"LanguageUpdate ready. {sum(counts.values()):,} changes."+
               (f" {len(missing)} possible missing glyphs. See report.json." if missing else ""))
