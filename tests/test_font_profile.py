"""Exercise the full APK handoff with synthetic ZIP members."""
import hashlib
from pathlib import Path
import tempfile
import zipfile
import sys
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
import bunker_profile as bp

def digest(data):
    return hashlib.sha256(data).hexdigest()

with tempfile.TemporaryDirectory() as work:
    root=Path(work)
    apk=root/"content/base.apk"
    apk.parent.mkdir()
    with zipfile.ZipFile(apk,"w") as out:
        out.writestr(bp.prepare.IL,b"before")
        out.writestr(bp.prepare.META,b"story")
        out.writestr("assets/font",b"fixture")
    before=apk.read_bytes()
    newlib,newmeta=b"BEFORE",b"STORY"
    profile=root/"bunker.rnp"
    with patch.object(bp,"IL_HASH",digest(newlib)), patch.object(bp,"META_HASH",digest(newmeta)), patch.object(bp.game_patch,"patch_files",return_value=(newlib,newmeta)):
        legacy=bp.make(apk,profile,source_hash=digest(before))
        assert apk.read_bytes()==before
        final=bp.make(apk,profile,source_hash=digest(before),finalize_staged_apk=True)
        assert legacy==final==digest(apk.read_bytes())
        assert profile.read_bytes().endswith(bytes.fromhex(final)+bytes(4))
        with zipfile.ZipFile(apk) as z:
            assert z.testzip() is None
            assert z.read("assets/font")==b"fixture"
            assert (z.read(bp.prepare.IL),z.read(bp.prepare.META))==(newlib,newmeta)
print("PASS: verified font APK, unchanged legacy input, zero APK edits")
