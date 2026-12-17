"""Extract NRO load segments into the matching ELF program headers for host tests."""
from pathlib import Path
import struct
import sys
elf, nro, dest = map(Path, sys.argv[1:])
image = bytearray(elf.read_bytes())
data = nro.read_bytes()
assert data[16:20] == b"NRO0"
segments = dict(struct.iter_unpack("<II", data[32:56]))
start = struct.unpack_from("<Q", image, 32)[0]
stride, count = struct.unpack_from("<HH", image, 54)
for i in range(count):
    kind, flags, offset, addr, phys, size, mem, align = struct.unpack_from("<IIQQQQQQ", image, start + i*stride)
    if kind != 1:
        continue
    assert size <= segments.pop(addr)
    skip = 128 if addr == 0 else 0
    assert image[offset+skip:offset+size] == data[addr+skip:addr+size], "NRO/ELF mismatch"
    image[offset:offset+size] = data[addr:addr+size]
assert not segments
dest.write_bytes(image)
