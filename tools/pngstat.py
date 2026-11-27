#!/usr/bin/env python3
"""pngstat.py — mesurer un PNG sans dépendance (stdlib seulement).

  pngstat.py IMG.png [X0 Y0 X1 Y1]      dimensions, luminance, pixels d'accent
  pngstat.py --diff A.png B.png Y0 Y1   pixels changés dans la bande Y0..Y1

Sortie lisible par la suite de tests : « size 1920x1200 », « accent 3120 »,
« diff 84221 ». Un rendu qui laisse croire au succès sans rien dessiner donne
« accent 0 » — c'est ce que la suite vérifie.
"""
import struct
import sys
import zlib


def lire(chemin):
    d = open(chemin, "rb").read()
    if d[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit(f"{chemin} : ce n'est pas un PNG")
    i, idat = 8, b""
    w = h = bd = ct = None
    while i < len(d):
        n = struct.unpack(">I", d[i:i + 4])[0]
        typ = d[i + 4:i + 8]
        corps = d[i + 8:i + 8 + n]
        i += 12 + n
        if typ == b"IHDR":
            w, h, bd, ct, _c, _f, inter = struct.unpack(">IIBBBBB", corps)
            if bd != 8 or inter != 0:
                raise SystemExit(f"{chemin} : PNG {bd} bits entrelacé {inter} non géré")
        elif typ == b"IDAT":
            idat += corps
        elif typ == b"IEND":
            break
    if w is None:
        raise SystemExit(f"{chemin} : IHDR absent")
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    brut = zlib.decompress(idat)
    pas = w * bpp
    out = bytearray(w * h * bpp)
    prec = bytearray(pas)
    pos = 0
    for y in range(h):
        f = brut[pos]
        pos += 1
        ligne = bytearray(brut[pos:pos + pas])
        pos += pas
        if f == 1:
            for x in range(bpp, pas):
                ligne[x] = (ligne[x] + ligne[x - bpp]) & 0xFF
        elif f == 2:
            for x in range(pas):
                ligne[x] = (ligne[x] + prec[x]) & 0xFF
        elif f == 3:
            for x in range(pas):
                gauche = ligne[x - bpp] if x >= bpp else 0
                ligne[x] = (ligne[x] + ((gauche + prec[x]) >> 1)) & 0xFF
        elif f == 4:
            for x in range(pas):
                a = ligne[x - bpp] if x >= bpp else 0
                b = prec[x]
                c = prec[x - bpp] if x >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                ligne[x] = (ligne[x] + pr) & 0xFF
        out[y * pas:(y + 1) * pas] = ligne
        prec = ligne
    return w, h, bpp, out


def pixel(w, bpp, buf, x, y):
    i = (y * w + x) * bpp
    if bpp >= 3:
        return buf[i], buf[i + 1], buf[i + 2]
    v = buf[i]
    return v, v, v


def main():
    if sys.argv[1] == "--diff":
        pa, pb = sys.argv[2], sys.argv[3]
        y0, y1 = int(sys.argv[4]), int(sys.argv[5])
        wa, ha, bpa, ba = lire(pa)
        wb, hb, bpb, bb = lire(pb)
        if (wa, ha) != (wb, hb):
            raise SystemExit("tailles différentes")
        if bpa != bpb:
            raise SystemExit("formats différents")
        diff = 0
        for y in range(max(0, y0), min(ha, y1)):
            for x in range(0, wa, 2):
                i = (y * wa + x) * bpa
                if abs(ba[i] - bb[i]) > 6 or abs(ba[i + 1] - bb[i + 1]) > 6 or \
                   abs(ba[i + 2] - bb[i + 2]) > 6:
                    diff += 1
        print(f"diff {diff}")
        return 0

    chemin = sys.argv[1]
    w, h, bpp, buf = lire(chemin)
    x0, y0, x1, y1 = 0, 0, w, h
    if len(sys.argv) >= 6:
        x0, y0, x1, y1 = (int(v) for v in sys.argv[2:6])
    lum = 0.0
    n = 0
    accent = 0
    clair = 0
    for y in range(max(0, y0), min(h, y1), 2):
        for x in range(max(0, x0), min(w, x1), 2):
            r, g, b = pixel(w, bpp, buf, x, y)
            lum += 0.2126 * r + 0.7152 * g + 0.0722 * b
            n += 1
            if b > 150 and g > 110 and r < 110:
                accent += 1
            if r + g + b > 330:
                clair += 1
    print(f"size {w}x{h}")
    print(f"luminance {lum / max(1, n):.1f}")
    print(f"accent {accent}")
    print(f"clair {clair}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
