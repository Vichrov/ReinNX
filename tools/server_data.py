"""Pack revision 0 into FAT32-sized parts and a sorted, low-RAM lookup index."""
import hashlib
import json
import os
import shutil
import sqlite3
import struct
from pathlib import Path
from apk_input import safe_name

RECORD = struct.Struct("<96sIQQ")
OLD_URL=b"https://resources.app.nierreincarnation.com"
LOCAL_URL=b"http://127.0.0.1:8080/".ljust(len(OLD_URL),b"r")
MAX_PART=1<<30

def varint(data,i):
    v=0
    for shift in range(0,70,7):
        if i>=len(data):break
        byte=data[i];i+=1
        if shift==63 and byte>1:break
        v|=(byte&127)<<shift
        if byte<128:return v,i
    raise ValueError("Invalid varint in list.bin.")

def fields(data):
    i=0
    while i<len(data):
        tag,i=varint(data,i);wire=tag&7
        if not tag>>3:raise ValueError("Zero protobuf field number.")
        if wire==0:value,i=varint(data,i)
        else:
            if wire==2:size,i=varint(data,i)
            elif wire in (1,5):size=8 if wire==1 else 4
            else:raise ValueError("Unsupported wire type in list.bin.")
            if size>len(data)-i:raise ValueError("Truncated list.bin.")
            value=data[i:i+size];i+=size
        yield tag>>3,value

def revision_folder(path):
    for p in (path,path/"revisions/0",path/"assets/revisions/0"):
        for candidate in (p/"android",p):
            if (candidate/"list.bin").is_file():return candidate
    raise ValueError(f"No Android asset list.bin found under {path}. "
                     "For an APK-only test, leave the asset and master data fields empty.")

def init_save(path):
    conn=sqlite3.connect(path)
    try:
        conn.execute("PRAGMA foreign_keys=ON")
        conn.execute("CREATE TABLE goose_db_version (id INTEGER PRIMARY KEY AUTOINCREMENT, version_id INTEGER NOT NULL, is_applied BOOLEAN NOT NULL, tstamp TIMESTAMP DEFAULT (datetime('now')))")
        conn.execute("INSERT INTO goose_db_version(version_id,is_applied) VALUES(0,1)")
        folder=Path(__file__).resolve().parents[1]/"vendor/lunar-tear/migrations"
        for sql in sorted(folder.glob("*.sql")):
            up=sql.read_text(encoding="utf-8").split("-- +goose Down")[0]
            conn.executescript(up)
            conn.execute("INSERT INTO goose_db_version(version_id,is_applied) VALUES(?,1)",(int(sql.name.split('_')[0]),))
        conn.commit();return conn.execute("PRAGMA integrity_check").fetchone()[0]
    finally:conn.close()

# Path forms used by Lunar Tear internal/service/listbin.go (MIT).
def path_forms(rel):
    yield rel
    if rel.isascii():return
    narrow=''.join(chr(ord(c)-0xfee0) if '！'<=c<='～' else c for c in rel)
    seen={rel}
    for form in (narrow, *(rel.encode().decode(cp,errors='replace') for cp in ('latin1','cp1252','cp1251','cp437'))):
        if form in seen or form.count('/')!=rel.count('/'):continue
        seen.add(form)
        try:yield safe_name(form)
        except ValueError:continue

def find_object(roots,rel,aliases,entry):
    if rel.isascii():
        for root in roots:
            f=root/rel
            if f.is_file():return f
            alias=aliases.get(f.name)
            if alias and '/' not in alias and '\\' not in alias and alias not in ('.','..'):
                a=f.with_name(alias)
                if a.is_file():return a
        return None
    expected=entry.get(10,b'').decode('ascii').lower()
    size=entry.get(4,0)
    checked=set()
    def matches(f):
        if f in checked:return False
        checked.add(f)
        if not f.is_file() or (size>=256 and f.stat().st_size!=size):return False
        if not expected:return False
        h=hashlib.md5()
        with f.open('rb') as src:
            for b in iter(lambda:src.read(1<<20),b''):h.update(b)
        return h.hexdigest()==expected
    first=None
    for name in path_forms(rel):
        for root in roots:
            f=root/name
            alias=aliases.get(f.name)
            variants=[f]
            if alias and '/' not in alias and '\\' not in alias and alias not in ('.','..'):
                variants.append(f.with_name(alias))
            for candidate in variants:
                if not candidate.is_file():continue
                if first is None and name==rel:first=candidate
                if not expected and name==rel:return candidate
                if matches(candidate):return candidate
    # Some archive tools replaced characters irreversibly. Only accept a
    # sibling with the catalog digest, never infer identity from size alone.
    if expected and size:
        for root in roots:
            directory=(root/rel).parent
            if not directory.is_dir():continue
            for f in directory.iterdir():
                if f.suffix==Path(rel).suffix and f.stat().st_size==size and matches(f):return f
    return first  # stage_server will reject any size or digest mismatch

def stage_server(out,dump,master,overlay=None,progress=None,pool=None):
    out.mkdir(parents=True,exist_ok=False)
    report={"save_schema":init_save(out/"initial-game.db"),"objects":0,"missing":0}
    if master:
        if master.name!="20240404193219.bin.e" or not master.stat().st_size:raise ValueError("Original Global master 20240404193219.bin.e required.")
        shutil.copyfile(master,out/"master.bin.e")
    if not dump:return report
    rev=revision_folder(dump);raw=((overlay or rev)/"list.bin").read_bytes()
    if OLD_URL in raw:raw=raw.replace(OLD_URL,LOCAL_URL)
    report["loopback_url_in_list"]=LOCAL_URL in raw
    (out/"list.bin").write_bytes(raw)
    aliases={}
    for info in (rev/"parent-info.json" if pool else rev.parent/"info.json" if rev.name=="android" else None,rev/"info.json"):
        if info and info.is_file():
            for a in json.loads(info.read_text(encoding="utf-8-sig")):
                if str(a.get("to-revision",0))=="0":aliases[a.get("from-name")]=a.get("to-name")
    roots={kind:[base/kind for base in (overlay,rev,rev.parent if rev.name=="android" else None) if base]
           for kind in ("assetbundle","resources")}
    number=-1;changed=set()
    if pool:
        number=len(pool.parts)-1
        if overlay:
            changed={(kind,p.relative_to(overlay/kind).as_posix()) for kind in roots
                     for p in (overlay/kind).rglob('*') if p.is_file()}
    rows={}; written={}; part=None;position=0
    try:
        with (out/"missing.tsv").open("w",encoding="utf-8") as miss:
            for field,blob in fields(raw):
                if field not in (2,4) or not isinstance(blob,bytes):continue
                entry=dict(fields(blob));obj=entry.get(11,b"")
                if not obj or not entry.get(3):continue
                kind="assetbundle" if field==2 else "resources"
                key=kind.encode()+b"|"+obj
                if b"\0" in key or len(key)>=96:raise ValueError("Unsupported object ID.")
                rel=safe_name(entry[3].decode().replace(")","/")+(".assetbundle" if field==2 else ""))
                if pool and (kind,rel) not in changed:
                    packed=pool.resolve(kind,rel,aliases,entry)
                    if packed is None:
                        report["missing"]+=1;miss.write(f"{kind}\t{obj.hex()}\t{rel}\n");continue
                    seg,off,sz,md5=packed
                else:
                    file=find_object(roots[kind],rel,aliases,entry)
                    if file is None:
                        report["missing"]+=1;miss.write(f"{kind}\t{obj.hex()}\t{rel}\n");continue
                    size=file.stat().st_size
                    if size>MAX_PART:raise ValueError(f"File exceeds the 1 GiB part limit: {rel}")
                    if file not in written:
                        if not part or position+size>MAX_PART:
                            if part:part.close()
                            number+=1;position=0;part=(out/f"part-{number:04d}.bin").open("xb")
                        start=position;md5=hashlib.md5()
                        with file.open("rb") as src:
                            for b in iter(lambda:src.read(1<<20),b""):part.write(b);md5.update(b);position+=len(b)
                        written[file]=(number,start,size,md5.hexdigest())
                    seg,off,sz,md5=written[file]
                expected=entry.get(10,b"").decode("ascii");expect_size=entry.get(4,0)
                if (expected and expected.lower()!=md5) or (expect_size>=256 and expect_size!=sz):
                    report["missing"]+=1;miss.write(f"{kind}\t{obj.hex()}\t{rel}\tMD5/size\n");continue
                item=(seg,off,sz)
                if key in rows and item!=rows[key]:raise ValueError(f"Ambiguous object {key!r}")
                rows[key]=item
                if progress and not len(rows)%512:progress(len(rows))
    finally:
        if part:part.close()
    with (out/"objects.idx").open("wb") as file:
        for key in sorted(rows):file.write(RECORD.pack(key,*rows[key]))
    if pool and not report["missing"]:pool.install(out)
    report.update(objects=len(rows),part_count=number+1)
    return report
