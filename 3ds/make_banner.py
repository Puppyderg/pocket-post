"""Makes the HOME Menu banner: our picture and our own little chime, in the frame of an existing banner.

usage: python -I make_banner.py <donor banner.bin> <picture.rgba, 256x128> <out banner.bin> [donor picture out.rgba]

The donor supplies only the flat card the picture is drawn on. It is the banner of
Wanderisle, a game by the same author.
"""
import math
import struct
import sys


def unpack(s):                                          # LZ11
    n, out, i = s[1] | s[2] << 8 | s[3] << 16, bytearray(), 4
    while len(out) < n:
        flags, i = s[i], i + 1
        for b in range(8):
            if len(out) >= n:
                break
            if flags & 0x80 >> b:
                t = s[i] >> 4
                if t == 0:
                    size, back, i = ((s[i] & 15) << 4 | s[i+1] >> 4) + 0x11, (s[i+1] & 15) << 8 | s[i+2], i + 3
                elif t == 1:
                    size, back, i = ((s[i] & 15) << 12 | s[i+1] << 4 | s[i+2] >> 4) + 0x111, (s[i+2] & 15) << 8 | s[i+3], i + 4
                else:
                    size, back, i = t + 1, (s[i] & 15) << 8 | s[i+1], i + 2
                for _ in range(size):
                    out.append(out[-back - 1])
            else:
                out.append(s[i])
                i += 1
    return out


def pack(d):                                            # LZ11 holding plain bytes: valid, just not smaller
    out = bytearray(b"\x11" + len(d).to_bytes(3, "little"))
    for i in range(0, len(d), 8):
        out += b"\0" + d[i:i+8]
    return bytes(out)


def spot(x, y):                                         # the 3DS stores pictures in 8x8 tiles, in Z order
    z = sum(((x >> b & 1) << 2 * b) | ((y >> b & 1) << 2 * b + 1) for b in range(3))
    return ((y >> 3) * 32 + (x >> 3)) * 64 + z


def chime():
    rate, total = 22050, int(22050 * 2.4)
    left = [0.0] * total
    for k, f in enumerate((783.99, 1046.5, 1318.5, 1568.0, 2093.0)):        # a small music-box run
        start = int(rate * (.05 + k * .13))
        for i in range(start, total):
            t = (i - start) / rate
            left[i] += math.exp(-t * 3.6) * min(1, t * 400) * (math.sin(2 * math.pi * f * t) + .35 * math.sin(4 * math.pi * f * t) * math.exp(-t * 5)) * .17
    fade = rate // 5
    for i in range(fade):
        left[total - 1 - i] *= i / fade
    return rate, [max(-32767, min(32767, int(v * 32767))) for v in left]


def bcwav():
    rate, pcm = chime()
    data = struct.pack(f"<{len(pcm)}h", *pcm)
    # INFO: PCM16, no loop, two channels sharing the same samples
    chans = 2
    refs = struct.pack("<I", chans)
    base = 4 + chans * 8
    for c in range(chans):
        refs += struct.pack("<HHI", 0x7100, 0, base + c * 0x14)
    for c in range(chans):
        refs += struct.pack("<HHIHHII", 0x1F00, 0, 0x18, 0, 0, 0xFFFFFFFF, 0)
    info = b"INFO" + struct.pack("<I", 0) + struct.pack("<BBHIIII", 1, 0, 0, rate, 0, len(pcm), 0) + refs
    info += b"\0" * (-len(info) % 32)
    info = info[:4] + struct.pack("<I", len(info)) + info[8:]
    body = b"DATA" + struct.pack("<I", 0) + b"\0" * 24 + data
    body += b"\0" * (-len(body) % 32)
    body = body[:4] + struct.pack("<I", len(body)) + body[8:]
    head = b"CWAV" + struct.pack("<HHIIHH", 0xFEFF, 0x40, 0x02010000, 0x40 + len(info) + len(body), 2, 0)
    head += struct.pack("<HHII", 0x7000, 0, 0x40, len(info)) + struct.pack("<HHII", 0x7001, 0, 0x40 + len(info), len(body))
    return head + b"\0" * (0x40 - len(head)) + info + body


donor, picture, dest = sys.argv[1:4]
d = open(donor, "rb").read()
assert d[:4] == b"CBMD"
card = unpack(d[struct.unpack_from("<I", d, 8)[0]:])
i = card.find(b"TXOB", card.find(b"TXOB") + 1) - 4      # the picture itself; the first is a link to it
h, w = struct.unpack_from("<2I", card, i + 0x18)
fmt, size = struct.unpack_from("<I", card, i + 0x34)[0], struct.unpack_from("<I", card, i + 0x44)[0]
at = i + 0x48 + struct.unpack_from("<I", card, i + 0x48)[0]
assert (w, h, fmt, size) == (256, 128, 4, 0x10000) and at + size <= len(card), (w, h, fmt, size, at, len(card))
if len(sys.argv) > 4:                                   # to compare which way up it is stored
    old = bytearray()
    for y in range(128):
        for x in range(256):
            v, = struct.unpack_from("<H", card, at + spot(x, y) * 2)
            old += bytes((v >> 12) * 17 if s == 0 else (v >> s & 15) * 17 for s in (0, 8, 4)) + bytes([(v & 15) * 17])
    open(sys.argv[4], "wb").write(old)
rgba = open(picture, "rb").read()
assert len(rgba) == 256 * 128 * 4
for y in range(128):
    for x in range(256):
        r, g, b, a = rgba[(y * 256 + x) * 4:][:4]
        struct.pack_into("<H", card, at + spot(x, y) * 2, (r >> 4) << 12 | (g >> 4) << 8 | (b >> 4) << 4 | a >> 4)
z = pack(card)
z += b"\0" * (-len(z) % 32)
head = bytearray(0x88)
head[:4] = b"CBMD"
struct.pack_into("<I", head, 8, 0x88)
pad = b"\0" * (-(0x88 + len(z)) % 32)
struct.pack_into("<I", head, 0x84, 0x88 + len(z) + len(pad))
open(dest, "wb").write(bytes(head) + z + pad + bcwav())
