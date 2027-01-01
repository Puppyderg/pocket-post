# Makes the picture the HOME Menu shows while an app starts. The animation is the one makerom calls "Homebrew";
# this gives it our own pictures and hides its bubbles. Usage: make_logo.py donor-logo.lz logo.rgba tile.rgba out.lz
# logo.rgba is 128x128 and tile.rgba 32x32, both shown at twice their size.
import struct, sys

def unpack(z):
    size, p, o = int.from_bytes(z[1:4], "little"), 4, bytearray()
    while len(o) < size:
        flags = z[p]; p += 1
        for bit in range(8):
            if len(o) >= size: break
            if not flags & 0x80 >> bit: o.append(z[p]); p += 1; continue
            t = z[p] >> 4
            if t == 0: n, d, k = ((z[p] & 15) << 4 | z[p+1] >> 4) + 0x11, (z[p+1] & 15) << 8 | z[p+2], 3
            elif t == 1: n, d, k = ((z[p] & 15) << 12 | z[p+1] << 4 | z[p+2] >> 4) + 0x111, (z[p+2] & 15) << 8 | z[p+3], 4
            else: n, d, k = t + 1, (z[p] & 15) << 8 | z[p+1], 2
            for _ in range(n): o.append(o[-d-1])
            p += k
    return bytes(o)

def pack(b):
    o, i, seen = bytearray(b"\x11" + len(b).to_bytes(3, "little")), 0, {}
    while i < len(b):
        at = len(o); o.append(0)
        for bit in range(8):
            if i >= len(b): break
            best, back = 0, 0
            for j in reversed(seen.get(b[i:i+3], [])[-64:]):
                if i - j > 4096: break
                n = 3
                while n < 4000 and i + n < len(b) and b[j+n] == b[i+n]: n += 1
                if n > best: best, back = n, i - j - 1
            n = best if best >= 3 else 1
            if n == 1: o.append(b[i])
            else:
                o[at] |= 0x80 >> bit
                if n <= 16: o += bytes([(n - 1) << 4 | back >> 8, back & 255])
                elif n <= 0x110: m = n - 0x11; o += bytes([m >> 4, (m & 15) << 4 | back >> 8, back & 255])
                else: m = n - 0x111; o += bytes([0x10 | m >> 12, m >> 4 & 255, (m & 15) << 4 | back >> 8, back & 255])
            for k in range(i, i + n): seen.setdefault(b[k:k+3], []).append(k)
            i += n
    return bytes(o)

def picture(rgba, w, h):        # 5 bits a colour and 1 for see-through, in the 3DS's 8x8 blocks
    o = bytearray()
    for ty in range(0, h, 8):
        for tx in range(0, w, 8):
            for k in range(64):
                x, y = tx + (k & 1 | k >> 1 & 2 | k >> 2 & 4), ty + (k >> 1 & 1 | k >> 2 & 2 | k >> 3 & 4)
                r, g, b, a = rgba[(y*w+x)*4:(y*w+x)*4+4]
                o += struct.pack("<H", (r >> 3) << 11 | (g >> 3) << 6 | (b >> 3) << 1 | 1 if a > 127 else 0)
    return bytes(o) + b"CLIM\xff\xfe\x14\x00\x00\x00\x02\x02" + struct.pack("<IHH", len(o) + 0x28, 1, 0) + b"imag" + struct.pack("<IHHII", 16, w, h, 7, len(o))

def layout(b, top):
    b = bytearray(b); q = struct.unpack_from("<H", b, 6)[0]
    while q < len(b):
        tag, size = bytes(b[q:q+4]), struct.unpack_from("<I", b, q + 4)[0]
        if tag == b"mat1":
            mats = [q + v for v in struct.unpack_from(f"<{struct.unpack_from('<I', b, q + 8)[0]}I", b, q + 12)]
            for m in mats:
                name = bytes(b[m:m+20]).rstrip(b"\0")
                if name not in (b"logo_00", b"waves_00"): continue
                tex = struct.unpack_from("<H", b, m + 0x34)[0]
                # one texture, one placement, drawn plainly: no mixing stages. Sharp pixels, and the pattern repeats.
                plain = struct.pack("<IHBBfffffI", 0x15, tex, name == b"waves_00", name == b"waves_00", 0, 0, 0, 1, 1, 0)
                b[m+0x30:m+0x30+len(plain)] = plain
        if tag == b"pic1":
            name = bytes(b[q+12:q+36]).rstrip(b"\0")
            def place(w, h, u, v, colours=None):
                struct.pack_into("<2f", b, q + 36, 0, 0); struct.pack_into("<4f", b, q + 60, 1, 1, w, h)
                if colours: b[q+76:q+92] = bytes.fromhex(colours)
                sets = struct.unpack_from("<H", b, q + 94)[0]
                for s in range(sets): struct.pack_into("<8f", b, q + 96 + 32 * s, 0, 0, u, 0, 0, v, u, v)
            if name == b"logo_00": place(256, 256, 1, 1)
            elif name == b"waves_00": place(512, 320, 8, 5, "86cdc2ff86cdc2ff4999abff4999abff" if top else "4999abff4999abff86cdc2ff86cdc2ff")
            elif name.startswith(b"bubbles"): place(0, 0, 1, 1)
        q += size
    return bytes(b)

def rebuild(o, change):
    table, _, _ = struct.unpack_from("<III", o, 0x10); count = struct.unpack_from("<I", o, table + 8)[0]; names = table + count * 12
    out = bytearray(o[:min(struct.unpack_from("<I", o, table + 12 * i + 4)[0] for i in range(count) if not o[table + 12 * i + 3])])
    for i in range(count):
        n, at, size = struct.unpack_from("<III", o, table + 12 * i)
        if n >> 24: continue
        s = e = names + (n & 0xFFFFFF)
        while o[e:e+2] != b"\0\0": e += 2
        name = o[s:e].decode("utf-16le"); data = change(name, o[at:at+size])
        step = 128 if name.endswith("bclim") else 32; out += bytes(-len(out) % step)
        struct.pack_into("<II", out, table + 12 * i + 4, len(out), len(data)); out += data
    struct.pack_into("<I", out, 12, len(out))
    return bytes(out) + bytes(32)       # official logos are signed here

def main(donor, logo, tile, to):
    logo, tile = open(logo, "rb").read(), open(tile, "rb").read(); assert (len(logo), len(tile)) == (128 * 128 * 4, 32 * 32 * 4)
    old = unpack(open(donor, "rb").read())
    def change(name, data):
        if name == "logo.bclim": return picture(logo, 128, 128)
        if name == "waves.bclim": return picture(tile, 32, 32)
        if name == "bubbles.bclim": return picture(bytes(256), 8, 8)
        return layout(data, "_U_" in name) if name.endswith("bclyt") else data
    new = rebuild(old, change); z = pack(new)
    assert unpack(z) == new and len(new) <= len(old) and len(z) <= 8192, (len(new), len(old), len(z))
    open(to, "wb").write(z); print("start logo:", len(z), "bytes,", len(new), "unpacked")

if __name__ == "__main__": main(*sys.argv[1:])
