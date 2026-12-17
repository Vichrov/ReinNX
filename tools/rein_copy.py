"""Resume copying ReinNX content to a microSD or PC folder. Requires Python 3.11+."""
import argparse
from contextlib import ExitStack
import hashlib
import os
from pathlib import Path
import re
import sys
import time

BLOCK = 2 * 1024 * 1024
REQUIRED = {
    "base.apk", "lib/libmain.so", "lib/libunity.so", "lib/libil2cpp.so",
    "assets/bin/Data/Managed/Metadata/global-metadata.dat",
}


def find_content(source):
    for path in (source, source / "rein-nx/content", source / "content"):
        if (path / "verify.tsv").is_file():
            return path.resolve(strict=True)
    raise ValueError("Missing verify.tsv. Select the output of prepare.py or Setup.")


def manifest(root):
    with (root / "verify.tsv").open(encoding="utf-8", newline="") as file:
        if file.readline() != "REIN-NX-1\n":
            raise ValueError("Unknown verify.tsv format.")
        hashes = {}
        folded = set()
        for row in file:
            item = row.rstrip("\n").split("\t")
            if len(item) != 2 or not re.fullmatch(r"[a-f0-9]{64}", item[0]):
                raise ValueError("Invalid row in verify.tsv.")
            checksum, name = item
            parts = name.split("/")
            if any(p in {"", ".", ".."} or p.endswith((".", " ")) or
                   re.search(r'[<>:"|?*\\\x00-\x1f]', p) or
                   re.fullmatch(r'(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\..*)?', p, re.I)
                   for p in parts) or name.casefold() in folded:
                raise ValueError(f"Unsafe path in verify.tsv: {name!r}")
            folded.add(name.casefold())
            hashes[name] = checksum
    if missing := REQUIRED - hashes.keys():
        raise ValueError("Missing manifest entry: " + ", ".join(sorted(missing)))
    return hashes


def bounded(root, name):
    candidate = root / name
    actual = candidate.resolve()
    if not actual.is_relative_to(root) or actual != candidate:
        raise ValueError(f"Path contains a link or escapes the folder: {name}")
    return actual


def files_for(root, mode, hashes):
    names = set(hashes) | {"verify.tsv"}
    if (root / "report.json").is_file():
        names.add("report.json")
    if mode != "elf":
        def scan_error(exc):
            raise exc
        for current, dirs, files in os.walk(root, onerror=scan_error):
            folder = Path(current)
            if folder == root and mode == "apk" and "server" in dirs:
                dirs.remove("server")
            for d in dirs:
                bounded(root, (folder / d).relative_to(root))
            names.update((folder / f).relative_to(root).as_posix() for f in files)
    return sorted(names - {"verify.tsv"}) + ["verify.tsv"]


def sync_file(source, dest, tick):
    """Compare bytes on the mounted filesystem. Never use the MTP timestamp as proof."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    written = 0
    existing = dest.exists()
    if existing and source.samefile(dest):
        raise ValueError(f"Input and output are the same file: {dest}")
    with ExitStack() as stack:
        src = stack.enter_context(source.open("rb"))
        prior_file = stack.enter_context(dest.open("rb")) if existing else None
        writer = None if existing else stack.enter_context(dest.open("xb"))
        old_size = os.fstat(prior_file.fileno()).st_size if existing else 0
        at = 0
        while data := src.read(BLOCK):
            want = min(len(data), max(0, old_size - at))
            prior = prior_file.read(want) if want else b""
            if len(prior) != want:
                raise OSError(f"The file changed during verification: {dest}")
            if prior != data:
                # A cancelled MTP transfer may end mid-block or leave a full-size
                # tail of zeroes. Reuse an exact prefix and correct differing blocks.
                keep = len(prior) if data.startswith(prior) else 0
                if writer is None:
                    writer = stack.enter_context(dest.open("r+b"))
                if writer.tell() != at + keep:
                    writer.seek(at + keep)
                n = writer.write(data[keep:])
                if n != len(data) - keep:
                    raise OSError(f"Short write: {dest}")
                written += n
            at += len(data)
            tick(len(data))
        if old_size > at:
            if writer is None:
                writer = stack.enter_context(dest.open("r+b"))
            writer.truncate(at)
    return written


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Prepared folder or its content subfolder")
    parser.add_argument("dest", type=Path, help="Mounted microSD root or local staging folder for a manual MTP transfer")
    parser.add_argument("--mode", choices=["elf", "apk", "full"], default="elf",
                        help="elf copies the ELF test manifest (default), apk excludes server, full copies all content")
    args = parser.parse_args()
    root = find_content(args.source)
    disk = args.dest.resolve()
    dest = bounded(disk, "rein-nx/content")
    if dest.is_relative_to(root) or root.is_relative_to(dest):
        raise ValueError("Source and destination overlap.")
    hashes = manifest(root)
    names = files_for(root, args.mode, hashes)
    jobs = []
    for name in names:
        src = bounded(root, name)
        if not src.is_file():
            raise ValueError(f"Missing input: {name}")
        jobs.append((name, src, bounded(dest, name), src.stat().st_size))
    total = sum(size for _, _, _, size in jobs)
    done = 0
    last = time.monotonic()
    def tick(n):
        nonlocal done, last
        done += n
        now = time.monotonic()
        if now - last >= 3:
            print(f"  Verified or copied {done/(1<<20):.0f}/{total/(1<<20):.0f} MiB", flush=True)
            last = now

    print(f"Mode {args.mode}. {len(jobs)} files, {total/(1<<20):.1f} MiB. Destination: {dest}", flush=True)
    print("Checking source files against verify.tsv…", flush=True)
    for name, src, dst, size in jobs:
        if name in hashes:
            with src.open("rb") as f:
                if hashlib.file_digest(f, "sha256").hexdigest() != hashes[name]:
                    raise ValueError(f"Source checksum mismatch: {name}")
    transferred = 0
    for name, src, dst, size in jobs:
        transferred += sync_file(src, dst, tick)
    print(f"Done. Wrote {transferred/(1<<20):.1f} MiB, matched {(total-transferred)/(1<<20):.1f} MiB.")
    if args.mode == "elf":
        print("This subset is for developer tests only. Use Setup for a complete installation.")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("Copy stopped. Existing data will be verified again on the next run.")
    except (OSError, ValueError) as exc:
        sys.exit(f"Error: {exc}")
