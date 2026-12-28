"""从已停止写入的 fMP4 中复制完整片段，不修改源文件。"""
import argparse
import os
import struct
from pathlib import Path


def complete_prefix(src):
    end = os.fstat(src.fileno()).st_size
    offset = good = 0
    expected = b"ftyp"
    while offset + 8 <= end:
        src.seek(offset)
        size, kind = struct.unpack(">I4s", src.read(8))
        minimum = 8
        if size == 1 and offset + 16 <= end:
            size, = struct.unpack(">Q", src.read(8))
            minimum = 16
        if size < minimum or offset + size > end or kind != expected:
            break
        offset += size
        if kind == b"mdat":
            good = offset
        expected = {b"ftyp": b"moov", b"moov": b"moof",
                    b"moof": b"mdat", b"mdat": b"moof"}[kind]
    return good


def recover(source, target):
    with source.open("rb") as src:
        remaining = complete_prefix(src)
        if not remaining:
            raise ValueError("未找到完整的 moof/mdat 片段")
        src.seek(0)
        with open(target, "xb", opener=lambda path, flags: os.open(path, flags, 0o600)) as dst:
            while remaining:
                data = src.read(min(remaining, 1024 * 1024))
                if not data:
                    raise EOFError("源文件已变化")
                dst.write(data)
                remaining -= len(data)
            dst.flush()
            os.fsync(dst.fileno())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("target", type=Path)
    args = parser.parse_args()
    try:
        recover(args.source, args.target)
    except (OSError, EOFError, ValueError) as error:
        parser.error(str(error))
