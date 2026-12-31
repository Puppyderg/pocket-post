"""Packs a linked plugin into Luma's .3gx format.   usage: python -I pack.py <plugin.elf> <out.3gx>"""
import struct
import sys

elf = open(sys.argv[1], "rb").read()
assert elf[:4] == b"\x7fELF"
entry, ph = struct.unpack_from("<II", elf, 24)
size, count = struct.unpack_from("<HH", elf, 42)
BASE, code, end = 0x07000100, bytearray(), 0
assert entry == BASE, hex(entry)
for i in range(count):
    kind, at, va, _, filled, mem = struct.unpack_from("<6I", elf, ph + i * size)
    if kind == 1 and mem:
        skip = max(0, BASE - va)                    # the linker may put the file's own headers in front
        at, va, filled, mem = at + skip, va + skip, max(0, filled - skip), mem - skip
        if filled:
            code += bytes(va - BASE + filled - len(code)) if va - BASE + filled > len(code) else b""
            code[va - BASE:va - BASE + filled] = elf[at:at + filled]
        end = max(end, va + mem - BASE)
code += bytes(-len(code) % 16)
texts = [t.encode() + b"\0" for t in ("WillowToy", "Pocket Post", "Shows this game's screens to a paired PC", "Reads the picture only. Never touches the game.")]
HEAD, at, lines, blob = 0x94, 0x94, [], b""
for t in texts:
    lines += [len(t), at]
    blob += t
    at += len(t)
blob += bytes(-(HEAD + len(blob)) % 16)
load = struct.pack("<3I", 0xE3A00000, 0xE12FFF1E, 0xE320F000) + bytes(128 - 12)     # Luma runs this over the code to check it; ours returns 0
load_at = HEAD + len(blob)
code_at = load_at + len(load)
FLAGS = 1 | 1 << 2 | 1 << 6 | 1 << 7 | 1 << 8 | 1 << 9      # has a load check, 2 MB of memory, handles closing itself, no swap file, private memory, homebrew too (Luma skips it silently otherwise)
head = b"3GX$0002" + struct.pack("<IHH", 0x00000100, HEAD, 0) + struct.pack("<8I", *lines) + struct.pack("<II8I", FLAGS, 0, *[0] * 8)
head += struct.pack("<10I", code_at, code_at + len(code), code_at + len(code), len(code), 0, 0, max(0, end - len(code)), load_at, 0, 0) + bytes(8 + 12)
assert len(head) == HEAD, len(head)
assert end + 0x1100 < 2 << 20
open(sys.argv[2], "wb").write(head + blob + load + code)
print(f"{len(code)} bytes of code, {end - len(code)} more in memory, {((2 << 20) - ((0x100 + end + 0x1000) & ~0xFFF)) // 1024} KB left for pictures")
