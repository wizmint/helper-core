"""Reads the metadata of a GGUF file's header: the key-value pairs before the tensor data. Standard library only.

    python3 tools/gguf_header.py MODEL.gguf [PREFIX]    print the keys (those starting with PREFIX), arrays shortened
"""
from __future__ import annotations

import struct
import sys

# GGUF value types: https://github.com/ggml-org/ggml/blob/master/docs/gguf.md
SCALARS = {0: "<B", 1: "<b", 2: "<H", 3: "<h", 4: "<I", 5: "<i", 6: "<f", 7: "<?", 10: "<Q", 11: "<q", 12: "<d"}
STRING, ARRAY = 8, 9


class Truncated(ValueError):
    """The bytes end before the header does: read more of the file."""


class Reader:
    def __init__(self, data: bytes):
        self.data, self.at = data, 0

    def take(self, fmt: str):
        size = struct.calcsize(fmt)
        if self.at + size > len(self.data):
            raise Truncated("the GGUF header is truncated")
        (value,) = struct.unpack_from(fmt, self.data, self.at)
        self.at += size
        return value

    def string(self) -> str:
        n = self.take("<Q")
        if self.at + n > len(self.data):
            raise Truncated("the GGUF header is truncated")
        text = self.data[self.at:self.at + n].decode("utf-8", "replace")
        self.at += n
        return text

    def value(self, kind: int, keep_arrays: bool):
        if kind in SCALARS:
            return self.take(SCALARS[kind])
        if kind == STRING:
            return self.string()
        if kind == ARRAY:
            inner, n = self.take("<I"), self.take("<Q")
            if not keep_arrays and inner in SCALARS:   # skip long arrays (the tokenizer) without unpacking them
                self.at += n * struct.calcsize(SCALARS[inner])
                if self.at > len(self.data):
                    raise Truncated("the GGUF header is truncated")
                return f"[{n} values]"
            return [self.value(inner, keep_arrays) for _ in range(n)]
        raise ValueError(f"unknown GGUF value type {kind}")


def metadata(data: bytes, keep_arrays: bool = False) -> dict:
    """The header's keys and values from the first bytes of a GGUF file; Truncated if they are not enough."""
    r = Reader(data)
    if data[:4] != b"GGUF":
        raise ValueError("not a GGUF file")
    r.at = 4
    version = r.take("<I")
    if version < 2:
        raise ValueError(f"GGUF version {version} is too old")
    r.take("<Q")                      # tensor count
    count = r.take("<Q")
    out = {}
    for _ in range(count):
        key = r.string()
        out[key] = r.value(r.take("<I"), keep_arrays or not key.startswith("tokenizer."))
    return out


if __name__ == "__main__":
    with open(sys.argv[1], "rb") as f:
        meta = metadata(f.read(64 << 20))
    prefix = sys.argv[2] if len(sys.argv) > 2 else ""
    for key, value in meta.items():
        if key.startswith(prefix):
            print(f"{key} = {value if not isinstance(value, list) or len(value) < 8 else f'[{len(value)} values]'}")
