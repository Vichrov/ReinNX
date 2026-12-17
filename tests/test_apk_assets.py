"""Build the native APK reader on a POSIX host and compare it to Python's independent ZIP implementation."""
import argparse
import re
from pathlib import Path
import os
import subprocess
import tempfile
import zipfile

root = Path(__file__).resolve().parents[1]
if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('apk', type=Path)
    parser.add_argument('--headers', type=Path, help='optional directory containing minizip/')
    parser.add_argument('--minizip', default='-lminizip', help='system library path or linker flag')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        base=Path(tmp)
        (base/'bin/Data').mkdir(parents=True)
        with zipfile.ZipFile(args.apk) as package:
            expected=package.read('assets/bin/Data/boot.config')
            metadata=package.read('assets/bin/Data/Managed/Metadata/global-metadata.dat')
            objects=sorted(x.split('/')[-1] for x in package.namelist()
                           if re.fullmatch(r'assets/bin/Data/[0-9a-f]{32}',x))
            assert len(objects)>1
            (base/'hashes').write_text('\n'.join(objects)+'\n')
            (base/'ziponly').write_bytes(package.read('assets/bin/Data/'+objects[0]))
            for name in objects[1:]:
                (base/'bin/Data'/name).touch()
        (base/'expected').write_bytes(expected)
        cmd=[os.environ.get('CXX','c++'),'-std=c++17','-pthread','-Inative','-Iruntime/include']
        if args.headers: cmd+=['-idirafter',str(args.headers.resolve())]
        cmd += ['tests/apk_assets.cpp','native/apk_assets.cpp','native/bunker_profile.cpp','runtime/source/apkcache.cpp',args.minizip,'-lz','-o',str(base/'verify')]
        subprocess.run(cmd,cwd=root,check=True)
        subprocess.run([base/'verify',args.apk.resolve(),base,base/'expected'],check=True)
        assert (base/'bin/Data/Managed/Metadata/global-metadata.dat').read_bytes()==metadata
        print('PASS: Managed metadata recovered from original APK and compared byte for byte.')
