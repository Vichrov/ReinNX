"""Integration tests with original synthetic APK, Android manifest, Octo list and UnityFS."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT/"tools"),str(ROOT/"vendor/bunker"),str(ROOT/"vendor/lunar-base")]
import axml
import localize
import prepare
import server_data

def varint(n):
    out=bytearray()
    while n>127:
        out.append((n&127)|128)
        n>>=7
    return bytes(out)+bytes([n])
def field(number,value):
    if isinstance(value,int):return varint(number*8)+varint(value)
    return varint(number*8+2)+varint(len(value))+value
def entry(path,raw,oid):
    return field(3,path.encode())+field(4,len(raw))+field(5,1)+field(10,hashlib.md5(raw).hexdigest().encode())+field(11,oid)
def manifest(split=None,package=prepare.PACKAGE):
    attrs=[axml.Attr("package",ns=None,raw=package),axml.Attr.string("versionName","3.7.1",0x0101021c),axml.Attr.integer("versionCode",152,0x0101021b)]
    if split:attrs.append(axml.Attr("split",ns=None,raw=split))
    return axml.serialize(axml.Document(axml.Element("manifest",attrs),[("android",axml.ANDROID_NS,1)]))
def archive(path,items):
    with zipfile.ZipFile(path,"w",compression=zipfile.ZIP_DEFLATED) as z:
        for name,data in items.items():z.writestr(name,data)
def game_files():
    return {"lib/arm64-v8a/"+n:(ROOT/"romfs/probe/libprobe_base.so").read_bytes() for n in ("libunity.so","libil2cpp.so","libmain.so")}
def pad(data,n):return data+bytes((-len(data))%n)
def text_bundle():
    # A single v21 serialized TextAsset with a type tree and known test lines.
    text=b"nx.fixture:Test {0}\r\nnx.keep:Preserve\r\n"
    obj=pad(struct.pack("<I",2)+b"NX",4)+struct.pack("<I",len(text))+text
    obj=pad(obj,4)
    head=bytes(20)+b"2019.4.29f1\0"+struct.pack("<i?i",13,True,1)
    head+=struct.pack("<iBh",49,0,-1)+bytes(16)+bytes(12)+struct.pack("<i",1)
    head=pad(head,4)+struct.pack("<qIIi",1,0,len(obj),0)+bytes(12)+b"\0"
    head=pad(head,16)
    sf=struct.pack(">IIII",len(head)-20,len(head)+len(obj),21,len(head))+head[16:]+obj
    info=bytes(16)+struct.pack(">IIIHIQQI",1,len(sf),len(sf),0,1,0,len(sf),0)+b"CAB-fixture\0"
    hdr=b"UnityFS\0"+struct.pack(">I",6)+b"5.x.x\0"+b"2019.4.29f1\0"
    raw=hdr+struct.pack(">QIII",len(hdr)+20+len(info)+len(sf),len(info),len(info),0x40)+info+sf
    from extract_names import string_to_mask_bytes
    mask=string_to_mask_bytes("text)en)fixture");masked=bytearray(raw)
    for i in range(len(masked)):masked[i]^=mask[i%len(mask)]
    masked[0]=0x32
    return bytes(masked)
def revision(root):
    root.mkdir();raw=text_bundle();path=root/"assetbundle/text/en/fixture.assetbundle"
    path.parent.mkdir(parents=True);path.write_bytes(raw)
    f=root/"resources/sample.bin";f.parent.mkdir();f.write_bytes(b"0123456789")
    data=field(1,0)+field(2,entry("text)en)fixture",raw,b"fixture-ID"))+field(4,entry("sample.bin",f.read_bytes(),b"sample-ID"))
    (root/"list.bin").write_bytes(data)
    return root

class Tools(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
    def run_prepare(self,apks,out="sd"):
        from argparse import Namespace
        prepare.prepare(Namespace(apk=apks,out=self.root/out,dump=None,master=None,ru_pack=None))
        return self.root/out/"rein-nx/content"
    def test_missing_optional_dump_before_reading_apk(self):
        from argparse import Namespace
        out=self.root/"invalid"
        with self.assertRaisesRegex(ValueError,"APK-only test"):
            prepare.prepare(Namespace(apk=[self.root/"never-opened.apk"],out=out,
                                      dump=self.root/"android-dump",master=None,ru_pack=self.root/"ru.json"))
        self.assertFalse(out.exists())
    def test_single_and_bad_guest_hashes(self):
        a=self.root/"one.apk"
        archive(a,{**game_files(),prepare.META:b"test metadata","AndroidManifest.xml":manifest()})
        stage=self.run_prepare([a])
        self.assertEqual((stage/"base.apk").read_bytes(),a.read_bytes())
        rep=json.loads((stage/"report.json").read_text())
        self.assertFalse(rep["exact_global_pair"])
        self.assertEqual(len(rep["libraries"]),3)
        for row in (stage/"verify.tsv").read_text().splitlines()[1:]:
            sha,name=row.split("\t");self.assertEqual(hashlib.sha256((stage/name).read_bytes()).hexdigest(),sha)
        with self.assertRaises(ValueError):self.run_prepare([a])
    def test_nested_split(self):
        base=self.root/"base.apk";split=self.root/"arm.apk";box=self.root/"game.xapk"
        archive(base,{prepare.META:b"test","AndroidManifest.xml":manifest(),"classes.dex":b"synthetic"})
        archive(split,{**game_files(),"AndroidManifest.xml":manifest("config.arm64_v8a")})
        archive(box,{base.name:base.read_bytes(),split.name:split.read_bytes()})
        stage=self.run_prepare([box])
        with zipfile.ZipFile(stage/"base.apk") as z:
            self.assertEqual(z.read("classes.dex"),b"synthetic");self.assertIn(prepare.IL,z.namelist())
    def test_failed_import_is_atomic(self):
        for i,extra in enumerate(({"AndroidManifest.xml":manifest(package="test.wrong")},{"assets/../escape":b"x"},{"assets/C":b"x","assets/c":b"y"},{prepare.IL:b"not ELF"})):
            with self.subTest(extra=tuple(extra)):
                a=self.root/f"{i}.apk"
                archive(a,{**game_files(),prepare.META:b"test","AndroidManifest.xml":manifest(),**extra})
                with self.assertRaises(ValueError):self.run_prepare([a])
                self.assertFalse((self.root/"sd/rein-nx/content").exists())
    def test_hash_mismatch_missing_and_schema(self):
        rev=revision(self.root/"rev");(rev/"resources/sample.bin").write_bytes(b"bad")
        dest=self.root/"server";r=server_data.stage_server(dest,rev,None)
        self.assertEqual((r["objects"],r["missing"],r["save_schema"]),(1,1,"ok"))
        self.assertIn("MD5/size",(dest/"missing.tsv").read_text())
        with contextlib.closing(sqlite3.connect(dest/"initial-game.db")) as db:
            n=db.execute("select count(*) from goose_db_version where is_applied").fetchone()[0]
        self.assertEqual(n,1+len(list((ROOT/"vendor/lunar-tear/migrations").glob("*.sql"))))
    def test_localized_apk_hashes_and_fonts(self):
        from argparse import Namespace
        from io import BytesIO
        from fontTools.ttLib import TTFont
        import game_fonts
        from font_fixture import game_font_files
        fonts=game_font_files()
        a=self.root/"one.apk"
        archive(a,{**game_files(),**fonts,prepare.META:b"test metadata","AndroidManifest.xml":manifest()})
        original=a.read_bytes();rev=revision(self.root/"rev");catalogue=self.root/"catalogue"
        localize.extract(rev,catalogue);localize.write(catalogue/"game/ui/ru.json",{"nx.fixture":"\u0422\u0435\u0441\u0442 {0}"})
        pack=self.root/"pack.json";localize.build(catalogue,pack)
        prepare.prepare(Namespace(apk=[a],out=self.root/"ru-sd",dump=rev,master=None,ru_pack=pack))
        dest=self.root/"ru-sd/rein-nx/content";self.assertEqual(original,a.read_bytes())
        report=json.loads((dest/"report.json").read_text())
        self.assertEqual(set(report["font_objects_files"]),set(fonts))
        with zipfile.ZipFile(dest/"base.apk") as z:
            for name in fonts:
                file=dest/name
                self.assertEqual(file.read_bytes(),z.read(name))
                self.assertNotEqual(fonts[name],file.read_bytes())
                extracted=next(iter(game_fonts.read_fonts(file).values()))
                with TTFont(BytesIO(extracted)) as font:
                    glyphs=font.getBestCmap();self.assertTrue(all(ord(c) in glyphs for c in "\u0401\u0436\u0429\u044e\u044f"))
                self.assertEqual(hashlib.sha256(file.read_bytes()).hexdigest(),report["sha256"][name])
        self.assertEqual(report["server"]["objects"],2)
    def test_russian_repack_roundtrip(self):
        rev=revision(self.root/"rev");original=(rev/"list.bin").read_bytes()
        cat=self.root/"catalogue";localize.extract(rev,cat)
        en=localize.read(cat/"game/ui/en.json");self.assertEqual(en["nx.fixture"],"Test {0}")
        ru=cat/"game/ui/ru.json";localize.write(ru,{"nx.fixture":"No placeholder"})
        with self.assertRaises(ValueError):localize.build(cat,self.root/"ru.json")
        localize.write(ru,{"nx.fixture":"\u0422\u0435\u0441\u0442 {0}"});pack=self.root/"ru.json";localize.build(cat,pack)
        overlay=self.root/"overlay";localize.repack(rev,pack,overlay)
        unpack=self.root/"after";localize.extract(overlay,unpack)
        after=localize.read(unpack/"game/ui/en.json")
        self.assertEqual(after,{"nx.fixture":"\u0422\u0435\u0441\u0442 {0}","nx.keep":"Preserve"})
        self.assertEqual(original,(rev/"list.bin").read_bytes())
        fields=list(server_data.fields((overlay/"list.bin").read_bytes()))
        self.assertIn((1,1),fields)
        e=dict(server_data.fields(next(v for k,v in fields if k==2)))
        updated=(overlay/"assetbundle/text/en/fixture.assetbundle").read_bytes()
        self.assertEqual(e[10].decode(),hashlib.md5(updated).hexdigest())
        self.assertEqual(e[4],len(updated));self.assertNotEqual(e[5],1)
        report=server_data.stage_server(self.root/"server",rev,None,overlay)
        self.assertEqual((report["objects"],report["missing"]),(2,0))
if __name__=="__main__":unittest.main(verbosity=2)
