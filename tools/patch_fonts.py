"""Update English Unity font objects and the corresponding assets in the local resource APK."""
import os
import re
import shutil
import sys
import zipfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"vendor/bunker"))
import game_fonts

def apply(stage):
    paths=[stage/name for name in game_fonts.ANDROID_FONT_FILES]
    # Avoid reading or rewriting unrelated Unity files in the local resource APK.
    matches=paths
    game_fonts.patch_game_fonts(matches)
    changed={p.relative_to(stage).as_posix():p for p in matches}
    source=stage/"base.apk";temp=stage/"font-resource.apk"
    with zipfile.ZipFile(source) as src,zipfile.ZipFile(temp,"w",allowZip64=True) as dst:
        for i in src.infolist():
            if i.is_dir() or i.filename.startswith("META-INF/"):continue
            local=changed.get(i.filename)
            # ZipInfo belongs to input archive; opening its clone preserves source offsets.
            import copy
            item=copy.copy(i)
            with (local.open("rb") if local else src.open(i)) as inp,dst.open(item,"w",force_zip64=item.file_size>=2**31) as out:
                shutil.copyfileobj(inp,out,1<<20)
    if temp.stat().st_size>0xffffffff:raise ValueError("Font-patched APK exceeds the FAT32 file size limit.")
    os.replace(temp,source)
    return list(changed)
