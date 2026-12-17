"""Prepare the user's Global Android copy for the dedicated Horizon runtime."""
import argparse
import contextlib
import hashlib
import json
import os
import re
import shutil
import stat
import struct
import sys
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "vendor/bunker"))
import axml

PACKAGE = "com.square_enix.android_googleplay.nierspww"
META = "assets/bin/Data/Managed/Metadata/global-metadata.dat"
IL = "lib/arm64-v8a/libil2cpp.so"
GLOBAL_IL = "ff5c66ad2fdaa957fa005f1957988b3277331abefcdedcdb0c82e59ba2e80522"
GLOBAL_META = "7ae75b594082b3a603a82f68d497d6c3aea30881b94496b2c11d8de71f8321d2"
APK_SHA = "9ded0797ee607b6892b531ba3a02f4c4510774f5fe098ccada78ccff881c9209"
CHUNK = 1 << 20
FAT_MAX = (1 << 32) - 1

def checksum(file):
    h = hashlib.sha256()
    for b in iter(lambda: file.read(CHUNK), b""):
        h.update(b)
    return h.hexdigest()

def safe_name(name):
    if not name or "\\" in name or name.startswith("/") or re.search(r'[<>:"|?*\x00-\x1f]', name):
        raise ValueError(f"Invalid ZIP path: {name!r}")
    parts = name.split("/")
    for p in parts:
        if p in ("", ".", "..") or p.endswith((" ", ".")) or re.fullmatch(r"(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\..*)?",p,re.I):
            raise ValueError(f"Path incompatible with FAT: {name!r}")
    return name

def manifests(z):
    try:
        info = z.getinfo("AndroidManifest.xml")
    except KeyError as e:
        raise ValueError("AndroidManifest.xml missing from the APK.") from e
    if info.file_size > 16 << 20:
        raise ValueError("Invalid AndroidManifest.xml size.")
    root = axml.parse(z.read(info)).root
    def val(k, ns=axml.ANDROID_NS):
        a = root.get(k, ns)
        return a.raw if a and a.raw is not None else a.data if a else None
    return val("package", None), val("versionName"), val("versionCode"), val("split", None)

def open_apks(paths, tmp, stack):
    result=[]
    for path in paths:
        z = stack.enter_context(zipfile.ZipFile(path))
        if "AndroidManifest.xml" in z.namelist():
            result.append((path,z));continue
        parts=[i for i in z.infolist() if i.filename.lower().endswith(".apk") and not i.is_dir()]
        if not parts or len(parts)>128:
            raise ValueError(f"{path.name}: expected an APK, split APKs or XAPK/APKS")
        for i in parts:
            if i.file_size > FAT_MAX:raise ValueError("APK exceeds the FAT32 file size limit.")
            dest=tmp/f"split-{len(result)}.apk"
            with z.open(i) as inp,dest.open("xb") as out:shutil.copyfileobj(inp,out,CHUNK)
            result.append((dest,stack.enter_context(zipfile.ZipFile(dest))))
    return result

def audit(file):
    with file.open("rb") as f:
        h=f.read(64)
        if len(h)!=64 or h[:7]!=b"\x7fELF\x02\x01\x01" or struct.unpack_from("<HH",h,16)!=(3,183):
            raise ValueError(f"{file.name}: expected little-endian AArch64 ET_DYN")
        off=struct.unpack_from("<Q",h,32)[0];esz,num=struct.unpack_from("<HH",h,54)
        length=file.stat().st_size
        if esz!=56 or not 0<num<=256 or off+56*num>length:raise ValueError(f"{file.name}: invalid program headers")
        f.seek(off); ph=list(struct.iter_unpack("<IIQQQQQQ",f.read(56*num)))
        loads=[p for p in ph if p[0]==1 and p[6]>0]
        if not loads or any(p[5]>p[6] or p[2]+p[5]>length for p in loads):raise ValueError(f"{file.name}: invalid PT_LOAD")
        need=[];tags={};dynamic=next((p for p in ph if p[0]==2),None)
        if not dynamic or dynamic[5]>16<<20:raise ValueError(f"{file.name}: invalid PT_DYNAMIC")
        f.seek(dynamic[2]); data=f.read(dynamic[5])
        for t,v in struct.iter_unpack("<qQ",data):
            if t==0:break
            if t==1:need.append(v)
            else:tags[t]=v
        def at(va,count):
            for p in loads:
                if p[3]<=va and va+count<=p[3]+p[5]:
                    f.seek(p[2]+va-p[3]);return f.read(count)
            raise ValueError(f"{file.name}: address outside file")
        size=tags.get(10,0)
        if not size or size>96<<20:raise ValueError(f"{file.name}: invalid dynstr")
        strings=at(tags[5],size)
        def name(i):
            end=strings.find(b"\0",i)
            if i>=len(strings) or end<0:raise ValueError("Invalid ELF string.")
            return strings[i:end].decode("utf-8","replace")
        relocs={}
        for vt,st in [(7,8),(23,2)]:
            if st in tags and tags[st]:
                for _,info,_ in struct.iter_unpack("<QQq",at(tags[vt],tags[st])):
                    key=str(info&0xffffffff);relocs[key]=relocs.get(key,0)+1
        return dict(needed=[name(i) for i in need], span_bytes=((max(p[3]+p[6] for p in loads)+4095)//4096-min(p[3]//4096 for p in loads))*4096,
                    tls_bytes=sum(p[6] for p in ph if p[0]==7), rela=relocs,
                    android_aps2=0x60000011 in tags, relr=(36 in tags or 0x6fffe000 in tags))

def assemble(paths, stage, tmp):
    with contextlib.ExitStack() as stack:
        apks=open_apks(paths,tmp,stack); descriptions=[]
        base=None
        for path,z in apks:
            package,version,code,split=manifests(z)
            if package!=PACKAGE or (version is not None and version!="3.7.1") or (code is not None and int(code)!=152):
                raise ValueError(f"Expected Global 3.7.1 (152), found {package} {version} ({code})")
            if not split:
                if base or version!="3.7.1" or int(code or -1)!=152:raise ValueError("Expected a single Global 3.7.1 (152) base APK.")
                base=(path,z)
            descriptions.append(dict(split=split,version=version,code=code))
        if base is None:raise ValueError("Missing base APK.")
        apks.sort(key=lambda it:it[1] is not base[1])
        files={}; folded={}
        for _,z in apks:
            seen=set()
            for item in z.infolist():
                if item.is_dir():continue
                nm=safe_name(item.filename)
                if nm in seen:raise ValueError(f"Duplicate APK path: {nm}")
                seen.add(nm)
                if nm!="AndroidManifest.xml" and not nm.startswith(("assets/","lib/arm64-v8a/")):continue
                if nm=="AndroidManifest.xml" and z is not base[1]:continue
                if stat.S_ISLNK(item.external_attr>>16) or item.file_size>FAT_MAX:raise ValueError(f"Invalid file: {nm}")
                if nm.casefold() in folded and folded[nm.casefold()]!=nm:raise ValueError(f"FAT filename conflict: {nm}")
                folded[nm.casefold()]=nm
                if nm in files:
                    other,old=files[nm]
                    with other.open(old) as a,z.open(item) as b:
                        if old.file_size!=item.file_size or checksum(a)!=checksum(b):raise ValueError(f"Conflicting split data for {nm}")
                    continue
                files[nm]=(z,item)
        for nm in (IL,"lib/arm64-v8a/libunity.so","lib/arm64-v8a/libmain.so",META):
            if nm not in files:raise ValueError(f"Missing {nm}. Include the base APK and ARM64 or asset splits.")
        # One APK stays byte-exact. With split input, make a local Unity resource ZIP.
        # It is never installed on Android. Keep the primary APK's assets/res/classes.
        base_out=stage/"base.apk"
        if len(apks)==1:shutil.copyfile(base[0],base_out)
        else:
            with zipfile.ZipFile(base_out,"w",allowZip64=True) as merged:
                for i in base[1].infolist():
                    if i.is_dir() or i.filename in files or i.filename.startswith("META-INF/"):continue
                    with base[1].open(i) as src,merged.open(i.filename,"w",force_zip64=i.file_size>=2**31) as out:shutil.copyfileobj(src,out,CHUNK)
                for nm,(z,item) in sorted(files.items()):
                    with z.open(item) as src,merged.open(nm,"w",force_zip64=item.file_size>=2**31) as out:shutil.copyfileobj(src,out,CHUNK)
        if base_out.stat().st_size>FAT_MAX:raise ValueError("Combined APK exceeds the FAT32 file size limit.")
        hashes={}; report={}
        with base_out.open("rb") as f:hashes["base.apk"]=checksum(f)
        for nm,(z,item) in sorted(files.items()):
            if nm=="AndroidManifest.xml":continue
            local=nm.replace("lib/arm64-v8a/","lib/",1) if nm.startswith("lib/") else nm
            if nm.startswith("lib/") and not re.fullmatch(r"lib/[A-Za-z0-9_.+\-]+\.so",local):continue
            path=stage/local;path.parent.mkdir(parents=True,exist_ok=True)
            with z.open(item) as src,path.open("xb") as dst:
                h=hashlib.sha256()
                for b in iter(lambda:src.read(CHUNK),b""):dst.write(b);h.update(b)
            if local.startswith("lib/") or local==META or local.endswith("/globalgamemanagers"):
                hashes[local]=h.hexdigest()
            if local.startswith("lib/"):report[path.name]=audit(path)
        exact=hashes["lib/libil2cpp.so"]==GLOBAL_IL and hashes[META]==GLOBAL_META
        (stage/"verify.tsv").write_text("REIN-NX-1\n"+"".join(h+"\t"+nm+"\n" for nm,h in sorted(hashes.items())),encoding="utf-8",newline="\n")
        return {"package":PACKAGE,"version":"3.7.1","build":152,"inputs":descriptions,"exact_global_pair":exact,
                "original_apk_sha_match":hashes["base.apk"]==APK_SHA,"sha256":hashes,"libraries":report}
