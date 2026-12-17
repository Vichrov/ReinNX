"""Verify the mapped Unity lifecycle code against the original Global APK library."""
from pathlib import Path
import hashlib
import sys
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_PC

game=Path(sys.argv[1]).read_bytes()
assert hashlib.sha256(game).hexdigest()=='3bc0bb2434171854839f9e4da00504f4ff413e0237ecea80b8a1cbbf6c8d3c9f'
original=game[0x425000:0x426000]
mapped=Path(sys.argv[2]).read_bytes()
expected=bytearray(original)
for site,java in [(0x425cb8,0x435dbc),(0x425d60,0x435d0c)]:
    off=site-0x425000
    expected[off:off+4]=bytes.fromhex('1f2003d5')
    for page,target in ((original,java),(mapped,site+4)):
        cpu=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
        cpu.mem_map(0x425000,4096)
        cpu.mem_map(0x435000,4096)
        cpu.mem_write(0x425000,page)
        cpu.emu_start(site,target,count=1)
        assert cpu.reg_read(UC_ARM64_REG_PC)==target
assert mapped==expected
print('PASS: original Unity enters the Java timing service on pause and resume; the production loader redirects both to the next lifecycle instruction. All other bytes on this code page match.')
