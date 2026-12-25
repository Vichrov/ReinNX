"""Build the optional Bunker 1.14.1 / 2.0.1 profile from the user's original Global APK."""
import argparse
import copy
import hashlib
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import zipfile
import zlib

import apk_input as prepare
import game_patch  # official Bunker code, imported from vendor/bunker via apk_input

MAGIC = b"RNXBPR01"
IL_HASH = '861ef3ba2c4f62877e98950ea92c4150965501a8112bd3b98d302abeda1f5bed'
META_HASH = 'd8d394028474cb70eab0be03f2adf5772d82a7bf76c29217ee14c676fd5f0cf0'
BLOCK = 65536

def changes(original, replacement):
    if len(original) != len(replacement):
        raise ValueError('Bunker changed the size of a fixed-size member')
    for start in range(0, len(original), BLOCK):
        a,b = original[start:start+BLOCK],replacement[start:start+BLOCK]
        if a == b:
            continue
        i = 0
        while i < len(a):
            if a[i] == b[i]:
                i += 1
                continue
            j = i+1
            while j < len(a) and a[j] != b[j]:
                j += 1
            yield start+i, j-i, b[i:j]
            i = j

def record(output, digest, edits):
    output.write(bytes.fromhex(digest))
    output.write(struct.pack('<I', len(edits)))
    for offset, remove, data in edits:
        output.write(struct.pack('<III', offset, remove, len(data)))
        output.write(data)

def make(apk, output, bunker=None, *, source_hash=prepare.APK_SHA, finalize_staged_apk=False):
    # Only use this option inside the disposable FontUpdate staging directory.
    if finalize_staged_apk and (apk.name!="base.apk" or apk.parent!=output.parent/"content" or source_hash==prepare.APK_SHA):
        raise ValueError("Finalization requires a staged font APK.")
    if apk.resolve() == output.resolve() or (bunker and bunker.resolve() == output.resolve()):
        raise ValueError('Choose a separate output file')
    with apk.open('rb') as f:
        if prepare.checksum(f) != source_hash:
            raise ValueError('Use the original, complete Global 3.7.1 APK.')
    output.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        temp = Path(temp)
        with zipfile.ZipFile(apk) as z:
            lib, meta = (z.read(n) for n in (prepare.IL,prepare.META))
            end = z.start_dir
        if bunker:
            with zipfile.ZipFile(bunker) as z:
                newlib,newmeta = (z.read(n) for n in (prepare.IL,prepare.META))
        else:
            newlib,newmeta = game_patch.patch_files(lib,meta,expected='global')
        hashes = [hashlib.sha256(b).hexdigest() for b in (newlib,newmeta)]
        if hashes != [IL_HASH,META_HASH]:
            raise ValueError('Expected Global Bunker 1.14.1 or 2.0.1 with default ports.')
        il_edits,meta_edits = list(changes(lib,newlib)),list(changes(meta,newmeta))
        shadow = temp/'shadow.apk'
        shutil.copyfile(apk,shadow)
        with zipfile.ZipFile(shadow,'a') as z:
            info = z.getinfo(prepare.IL)
            if info.compress_type != zipfile.ZIP_STORED or info.flag_bits & 8:
                raise ValueError('Unexpected original APK entry layout')
            fp = z.fp
            fp.seek(info.header_offset+26)
            name_len,extra_len = struct.unpack('<HH',fp.read(4))
            base = info.header_offset+30+name_len+extra_len
            info.CRC = zlib.crc32(newlib)
            archive_edits = [(info.header_offset+14,4,struct.pack('<I',info.CRC))]
            archive_edits.extend((base+off,n,b) for off,n,b in il_edits)
            for off,_,data in archive_edits:
                fp.seek(off)
                fp.write(data)
            # Replace the central entry, leaving all other local member offsets intact.
            old = z.getinfo(prepare.META)
            z.filelist.remove(old)
            del z.NameToInfo[old.filename]
            z.writestr(copy.copy(old),newmeta,compress_type=zipfile.ZIP_DEFLATED,compresslevel=6)
        with zipfile.ZipFile(shadow) as z:
            for n,h in zip((prepare.IL,prepare.META),hashes):
                with z.open(n) as member:
                    if prepare.checksum(member)!=h: raise ValueError('ZIP round trip failed')
        with shadow.open('rb') as f:
            apk_hash=prepare.checksum(f)
            f.seek(end)
            archive_edits.append((end,apk.stat().st_size-end,f.read()))
        package=temp/'profile.rnp'
        with package.open('wb') as out:
            out.write(MAGIC)
            for digest,edits in zip((*hashes,apk_hash),(il_edits,meta_edits,[] if finalize_staged_apk else archive_edits)):
                record(out,digest,edits)
        if finalize_staged_apk:
            # Empty APK edit list binds the profile to the final, verified file.
            os.replace(shadow,apk)
            with apk.open("rb") as f:
                if prepare.checksum(f)!=apk_hash:
                    raise ValueError("Final resource APK readback failed")
        os.replace(package,output)
    return apk_hash

if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--apk',type=Path,required=True)
    parser.add_argument('--bunker-apk',type=Path,help='existing official Global Bunker build, optional')
    parser.add_argument('--out',type=Path,default=Path('bunker.rnp'))
    args=parser.parse_args()
    try:
        make(args.apk,args.out,args.bunker_apk)
    except (OSError,ValueError,RuntimeError,zipfile.BadZipFile,KeyError) as e:
        sys.exit(str(e))
    print(f'{args.out} ({args.out.stat().st_size:,} bytes) → /rein-nx/bunker.rnp')
