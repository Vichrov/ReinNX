"""Filesystem service adapter for the single-threaded Switch NRO CPU test.

Only the captured game's SD layout is mounted. Newlib, the APK reader, JNI and
the original ARM64 game run above these operations without any host pointers.
"""
import errno
import os
import shutil
from pathlib import Path
import struct
import zipfile

from unicorn.arm64_const import (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2,
    UC_ARM64_REG_X3, UC_ARM64_REG_X30, UC_ARM64_REG_PC)


class FileServices:
    def __init__(self, lab, root, apk, libs):
        self.lab = lab
        self.cpu = lab.cpu
        # Register the test SD with newlib so the NRO runs the real FindDevice.
        dev=0x1001f800
        self.sd_slot=lab.nro+lab.symbols['devoptab_list']+8*34
        assert bytes(self.cpu.mem_read(self.sd_slot,8))==bytes(8)
        self.cpu.mem_write(dev+256,b'sdmc\0')
        self.cpu.mem_write(dev,struct.pack('<Q',dev+256))
        self.cpu.mem_write(dev+104,struct.pack('<Q',lab.nro+lab.symbols['mkdir']))
        self.cpu.mem_write(self.sd_slot,struct.pack('<Q',dev))
        self.root = root
        self.apk = apk
        self.libs = libs
        self.fds = {}
        self.next_fd = 20
        self.package = zipfile.ZipFile(apk)
        self.boot = self.package.read('assets/bin/Data/boot.config')
        for folder in ('rein-nx/content/assets', 'rein-nx/save', 'switch/rein-nx'):
            (root/folder).mkdir(parents=True, exist_ok=True)
        # Real archive entries imply their parent directories even if the ZIP
        # has no explicit directory entries. Keep file bytes lazy.
        for entry in self.package.infolist():
            if entry.filename.startswith('assets/') and '..' not in Path(entry.filename).parts:
                (root/'rein-nx/content'/Path(entry.filename).parent).mkdir(parents=True,exist_ok=True)
        # Minimum verified SD installation: metadata exists, other Managed
        # files and boot.config are absent. The production NRO restores them.
        meta='assets/bin/Data/Managed/Metadata/global-metadata.dat'
        (root/'rein-nx/content'/meta).write_bytes(self.package.read(meta))
        self.files_opened=[]
        self.dirs={};self.next_dir=0x10030000
        for symbol, op in (('dup',self.duplicate),('_open_r',self.open),('_close_r',self.close),('_read_r',self.read),
                           ('_write_r',self.write),('_lseek_r',self.seek),('_fstat_r',self.fstat),
                           ('_stat_r',self.stat),('_rename_r',self.rename),('_unlink_r',self.unlink),
                           ('mkdir',self.mkdir),('opendir',self.opendir),('readdir',self.readdir),('telldir',self.telldir),('closedir',self.closedir),('rewinddir',self.rewinddir),('statvfs',self.statvfs),('_rmdir_r',self.rmdir),('_isatty_r',self.isatty)):
            if symbol in lab.symbols:
                lab.at(lab.nro+lab.symbols[symbol], self.handler(symbol,op))

    def mount_prepared_assets(self):
        # The boot smoke test starts with missing loose assets. For the live
        # worker replay give Unity the same files/directories as prepare.py.
        base=self.root/'rein-nx/content'
        for info in self.package.infolist():
            parts=Path(info.filename).parts
            if not parts or parts[0]!='assets' or '..' in parts or info.is_dir():continue
            dest=base.joinpath(*parts)
            if dest.is_file():continue
            dest.parent.mkdir(parents=True,exist_ok=True)
            with self.package.open(info) as src, dest.open('xb') as out:
                shutil.copyfileobj(src,out)
        with (base/'assets/bin/Data/globalgamemanagers').open('rb') as f:
            import hashlib
            assert hashlib.file_digest(f,'sha256').hexdigest()=='3b7c1fee129931a7baa8a66de1961bdfb40cb2e4279897645a58229c3d0295d6'
        print('PASS: full prepared APK assets mounted, GlobalGameManagers matches the console hash.')

    def string(self, addr):
        return bytes(self.cpu.mem_read(addr,1024)).split(b'\0',1)[0].decode('utf-8')

    def path(self, ptr, writable=False):
        if not ptr: raise OSError(errno.EFAULT,'null filename')
        name = self.string(ptr)
        if not name: raise OSError(errno.ENOENT,'empty filename')
        if name.startswith('sdmc:'): name=name[5:]
        if ':' in name or '\\' in name or '..' in Path(name).parts:
            raise OSError(errno.ENOENT,'outside fixture')
        rel=name.lstrip('/')
        if rel.startswith('rein-nx/content/'):
            member=rel[len('rein-nx/content/'):]
            if writable and not member.startswith('assets/'):raise OSError(errno.EROFS,'read-only game input')
            if member=='base.apk': return self.apk
            if member.startswith('lib/') and len(Path(member).parts)==2: return self.libs/Path(member).name
            # Deliberately omit the loose boot.config as observed on hardware.
            if member.startswith('assets/') and member!='assets/bin/Data/boot.config' and not member.startswith('assets/bin/Data/Managed/'):
                dst=self.root/rel
                if not dst.exists() and member in self.package.NameToInfo and not self.package.getinfo(member).is_dir():
                    dst.parent.mkdir(parents=True,exist_ok=True)
                    dst.write_bytes(self.package.read(member))
        return self.root/rel

    def handler(self, symbol, op):
        def call(cpu, address, size, data):
            a,b,c,d=(cpu.reg_read(reg) for reg in
                     (UC_ARM64_REG_X0,UC_ARM64_REG_X1,UC_ARM64_REG_X2,UC_ARM64_REG_X3))
            try:
                result=op(a,b,c,d)
            except OSError as e:
                # The remaining functions receive newlib's reent pointer at x0.
                reent=0x10011000 if not symbol.startswith('_') else a
                cpu.mem_write(reent,struct.pack('<i',e.errno))
                result=0 if symbol in ('opendir','readdir') else -1
            cpu.reg_write(UC_ARM64_REG_X0,result & 0xffffffffffffffff)
            cpu.reg_write(UC_ARM64_REG_PC,cpu.reg_read(UC_ARM64_REG_X30))
        return call

    def open(self, reent, p, flags, mode):
        access=flags&3
        file_path=self.path(p,bool(access or flags & (512|1024|8)))
        native=access
        for switch,host in ((512,os.O_CREAT),(1024,os.O_TRUNC),(8,os.O_APPEND),(2048,os.O_EXCL)):
            if flags & switch: native |= host
        fd=os.open(file_path,native,mode & 0o777)
        self.files_opened.append((file_path,access))
        n=self.next_fd
        self.next_fd+=1
        self.fds[n]=fd
        return n

    def duplicate(self, source, *_):
        duplicate = os.dup(self.fd(source))
        n = self.next_fd
        self.next_fd += 1
        self.fds[n] = duplicate
        return n

    def fd(self, n):
        if n not in self.fds: raise OSError(errno.EBADF,'unopened file')
        return self.fds[n]

    def close(self, reent, fd, *_):
        os.close(self.fd(fd))
        del self.fds[fd]
        return 0

    def read(self, reent, fd, buf, size):
        value=os.read(self.fd(fd),size)
        if value:self.cpu.mem_write(buf,value)
        return len(value)

    def write(self, reent, fd, buf, size):
        return os.write(self.fd(fd),bytes(self.cpu.mem_read(buf,size)))

    def seek(self, reent, fd, off, whence):
        off=struct.unpack('<q',struct.pack('<Q',off))[0]
        return os.lseek(self.fd(fd),off,whence)

    def stat_result(self, buf, st):
        # devkitA64 r29 newlib layout from offsetof(struct stat, ...).
        raw=bytearray(104)
        for offset,fmt,val in ((4,'I',st.st_mode),(16,'q',st.st_size),(72,'q',st.st_blksize),(80,'q',st.st_blocks)):
            struct.pack_into('<'+fmt,raw,offset,val)
        self.cpu.mem_write(buf,bytes(raw))
        return 0

    def fstat(self, reent, fd, buf, _): return self.stat_result(buf,os.fstat(self.fd(fd)))
    def stat(self, reent, path, buf, _): return self.stat_result(buf,self.path(path).stat())
    def rename(self, reent, old, new, _):
        self.path(old,True).rename(self.path(new,True))
        return 0
    def mkdir(self, p, mode, *_):
        self.path(p,True).mkdir(mode=mode & 0o777)
        return 0
    def unlink(self, reent, p, *_):
        self.path(p,True).unlink()
        return 0
    def rmdir(self, reent, p, *_):
        self.path(p,True).rmdir()
        return 0
    def isatty(self, reent, fd, *_):
        return int(os.isatty(self.fd(fd)))

    def opendir(self,ptr,*_):
        folder=self.path(ptr)
        entries=[('.',4),('..',4)]
        names={p.name:(4 if p.is_dir() else 8) for p in folder.iterdir()}
        try: asset=folder.relative_to(self.root/'rein-nx/content').as_posix()+'/'
        except ValueError: asset=''
        if asset.startswith('assets/') and not asset.startswith('assets/bin/Data/Managed/'):
            for entry in self.package.infolist():
                if entry.filename.startswith(asset):
                    child=entry.filename[len(asset):]
                    if child and '/' not in child:names[child]=8
        entries.extend(sorted(names.items()))
        handle=self.next_dir; self.next_dir+=512
        assert self.next_dir<0x10100000
        self.dirs[handle]=[entries,0]
        return handle
    def readdir(self,handle,*_):
        entries,i=self.dirs[handle]
        if i>=len(entries):return 0
        name,kind=entries[i]
        self.dirs[handle][1]+=1
        self.cpu.mem_write(handle,struct.pack('<HB',i+1,kind)+name.encode()+b'\0')
        return handle
    def telldir(self,handle,*_):return self.dirs[handle][1]
    def rewinddir(self,handle,*_):self.dirs[handle][1]=0;return 0
    def closedir(self,handle,*_):del self.dirs[handle];return 0
    def statvfs(self,ptr,buf,*_):
        self.last_volume=self.string(ptr)
        if hasattr(self,"capacity_test"):
            total,free=self.capacity_test
            self.cpu.mem_write(buf,struct.pack("<11Q",1,1,total,free,free,0,0,0,2,0,255))
            return 0
        folder=self.path(ptr)
        s=os.statvfs(folder)
        # Match libnx's byte units using the actual size of the test volume.
        result=bytearray(80)
        struct.pack_into('<5Q',result,0,1,1,s.f_blocks*s.f_frsize,s.f_bfree*s.f_frsize,s.f_bavail*s.f_frsize)
        struct.pack_into('<QQ',result,64,2,s.f_namemax)
        self.cpu.mem_write(buf,bytes(result));return 0

    def shutdown(self):
        for fd in self.fds.values(): os.close(fd)
        self.fds.clear()
        self.package.close()
