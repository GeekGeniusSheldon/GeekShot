# Makes native_zstd.cpp's frames and dictionaries (made-up content: gen() is native_zstd.cpp's gen, byte for byte). Once,
# by hand, with python-zstandard: python3 host/tests/zstd/data/make.py
import struct
from pathlib import Path

import zstandard

M = 1 << 64


class Lcg:
    def __init__(self, seed):
        self.x = (seed * 2654435761 + 1) % M

    def next(self):
        self.x = (self.x * 6364136223846793005 + 1442695040888963407) % M
        return self.x >> 33


def gen(kind, size, seed=0):
    r, out = Lcg(seed), bytearray()
    if kind == "zero":
        return bytes(size)
    if kind == "noise":
        return bytes(r.next() & 255 for _ in range(size))
    if kind == "mesh":
        n = 0
        while len(out) < size:
            out += struct.pack("<6I", n % 97, n * 7 % 13, n // 97, 0, 0x3F800000, 0x3F000000)
            n += 1
    elif kind == "text":
        words = []
        for _ in range(16):
            k = 2 + r.next() % 8
            words.append("".join("etaoinshrdlucmfw"[r.next() % 16] for _ in range(k)))
        while len(out) < size:
            k = 4 + r.next() % 11
            out += (" ".join(words[r.next() % 16] for _ in range(k)) + ".\n").encode()
    else:   # mixed: random runs and copies from back
        while len(out) < size:
            if r.next() % 10 < 2 or len(out) < 64:
                k = 8 + r.next() % 193
                out += bytes(r.next() & 255 for _ in range(k))
            else:
                d = 1 + r.next() % len(out)
                for _ in range(4 + r.next() % 297):
                    out.append(out[len(out) - d])
    return bytes(out[:size])


def main():
    here = Path(__file__).resolve().parent
    full = zstandard.train_dictionary(2048, [gen("text", 3000, 100 + i) for i in range(200)])
    other = zstandard.train_dictionary(2048, [gen("mixed", 3000, 300 + i) for i in range(200)])
    raw = zstandard.ZstdCompressionDict(gen("text", 16 << 10, 7), dict_type=zstandard.DICT_TYPE_RAWCONTENT)
    same = [zstandard.train_dictionary(2048, [gen(k, 3000, s + i) for i in range(200)], dict_id=12345).as_bytes()
            for k, s in (("text", 500), ("mixed", 700))]
    n = max(map(len, same))   # (the same size: a full dictionary's content is all past its header)
    same = [zstandard.ZstdCompressionDict(x + gen("text", n - len(x), 9), dict_type=zstandard.DICT_TYPE_FULLDICT) for x in same]
    assert same[0].dict_id() == same[1].dict_id() == 12345

    def z(data, level=3, ck=False, d=None, size=True):
        return zstandard.ZstdCompressor(level=level, write_checksum=ck, write_content_size=size, dict_data=d).compress(data)

    text, small = gen("text", 140 << 10, 1), gen("text", 24 << 10, 6)
    files = {"full.dict": full.as_bytes(), "other.dict": other.as_bytes(), "same_a.dict": same[0].as_bytes(),
             "same_b.dict": same[1].as_bytes(),
             "text.zst": z(text), "text-ck.zst": z(text, 3, True), "mesh.zst": z(gen("mesh", 64 << 10), 19, True),
             "mixed.zst": z(gen("mixed", 48 << 10, 3), 6, True), "zero.zst": z(gen("zero", 300 << 10), 1),
             "noise.zst": z(gen("noise", 8 << 10, 5), 1, True), "empty.zst": z(b""), "one.zst": z(b"A", 3, True),
             "small.zst": z(small), "small-ck.zst": z(small, 9, True), "small-full.zst": z(small, 3, False, full),
             "small-full-ck.zst": z(small, 9, True, full), "small-raw.zst": z(small, 3, False, raw),
             "small-nosize.zst": z(small, size=False), "tiny-a.zst": z(gen("text", 300, 11), 3, True, same[0]),
             "tiny-b.zst": z(gen("mixed", 300, 12), 3, True, same[1])}
    for name, data in files.items():
        (here / name).write_bytes(data)


if __name__ == "__main__":
    main()
