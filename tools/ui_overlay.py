"""Build the small on-device text index from a Setup English master export.
No game text is included with the tool. Setup's existing language.json remains
the source of all translated master values. Optional supplemental JSON is a
flat mapping of complete visible English runs to translated runs, without tags.
Use --fragments for short runs that are safe only within rich text.
"""
from pathlib import Path
import argparse
import json
import re
def key(text):
    text=re.sub(r"[ \t\n\r\v\f\u00a0]+"," ",text).strip(" ")
    text=text.translate({0x2019:39,0x2018:39,0x201c:34,0x201d:34,0x2013:45,0x2014:45})
    if not text or not text.isascii() or not text.isprintable() or "<" in text or ">" in text:return ""
    h=14695981039346656037
    for ch in text:h=((h^ord(ch))*1099511628211)&0xffffffffffffffff
    return f"{h:016x}"
def create(master,extra,language,fragments=None):
    if not re.fullmatch(r"[a-z0-9_-]{1,24}",language):raise ValueError("Invalid language")
    rows={};conflicts=set()
    for name,value in sorted(master.items()):
        h=key(value)
        if not h or len(value)<8 or not re.search("[a-zA-Z]",value) or "{" in value or "}" in value:continue
        if not re.fullmatch(r"[a-zA-Z0-9_.-]+",name):raise ValueError("Invalid key")
        if h in rows:conflicts.add(h)
        rows[h]="@"+name
    for h in conflicts:del rows[h]
    supplied=set()
    for text,translated in list(extra.items())+list((fragments or {}).items()):
        h=key(text)
        if not h or h in supplied or not translated or any(c in translated for c in "<>\t\r\n\0"):
            raise ValueError(f"Invalid or duplicate supplemental entry {text!r}")
        rows[h]=("" if text in extra else "+")+language+"\t"+translated
        supplied.add(h)
    data="RNXUI1\n"+"".join(h+"\t"+rows[h]+"\n" for h in sorted(rows))
    if len(rows)>4096 or len(data.encode())>524288:raise ValueError("Overlay too large")
    return data
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("english_master",type=Path)
    parser.add_argument("out",type=Path)
    parser.add_argument("--extra",type=Path)
    parser.add_argument("--fragments",type=Path)
    parser.add_argument("--language",default="ru")
    a=parser.parse_args()
    master={}
    for f in sorted(a.english_master.glob("*.json")):master.update(json.loads(f.read_text("utf-8-sig")))
    if not master:parser.error("Expected an en/master folder")
    extra=json.loads(a.extra.read_text("utf-8-sig")) if a.extra else {}
    parts=json.loads(a.fragments.read_text("utf-8-sig")) if a.fragments else {}
    a.out.write_bytes(create(master,extra,a.language,parts).encode("utf-8"))
if __name__=="__main__":main()
