"""Checks stick_check's output against an independent Python decoder.

    python3 -I tests/stick_check.py <stick root> <stick_check output>

For every track the C tool listed it decodes ANLZ0000.DAT and .EXT again (tags, PPTH, PQTZ
grid, PSSI with its mask, PCOB/PCPT cues) and works out the same line: the load code, the mood,
the phrase starts (one per PSSI entry, 0.3.0), the loop counts and the beat in bar of every beat. Tag walking and the PSSI mask follow the study
decoder (phrase-study2/deck/lib2.py). It prints MISMATCH lines, then "checked N, mismatches M".
"""
import os
import struct
import sys

BASE = bytes.fromhex("CBE1EEFAE5EEADEEE9D2E9EBE1E9F3E8E9F4E1")
MAX_BEATS, MAX_PHRASES, MAX_CUES, CUE_SCAN = 1400, 64, 64, 256  # the mod's table sizes

# Family of a phrase kind, per mood: it only validates the kind (0.3.0: neighbours are NOT merged).
FAMILY = {
    1: {1: "Intro", 2: "Up", 3: "Down", 5: "Chorus", 6: "Outro"},
    2: dict([(1, "Intro")] + [(k, "Verse") for k in range(2, 8)] +
            [(8, "Bridge"), (9, "Chorus"), (10, "Outro")]),
}
FAMILY[3] = FAMILY[2]


def tags(d):
    """(code, pos, header length, length) of every section; None if the file is malformed."""
    if len(d) < 12 or d[:4] != b"PMAI":
        return None
    pos = struct.unpack(">I", d[4:8])[0]
    out = []
    while pos + 12 <= len(d):
        lh, lt = struct.unpack(">II", d[pos + 4:pos + 12])
        if lh < 12 or lt < lh or pos + lt > len(d):
            return None
        out.append((d[pos:pos + 4].decode("latin1"), pos, lh, lt))
        pos += lt
    return out


def first(d, t, code):
    return next((x for x in t if x[0] == code), None)


def ppth(d, t):
    x = first(d, t, "PPTH")
    if not x:
        return None
    n = struct.unpack(">I", d[x[1] + 12:x[1] + 16])[0]
    return d[x[1] + x[2]:x[1] + x[2] + n].decode("utf-16-be").rstrip("\x00")


def grid(d, t):
    """(beat times in ms, each beat's number in its bar); None unless there are 2..MAX_BEATS beats,
    strictly increasing times."""
    x = first(d, t, "PQTZ")
    if not x:
        return None
    pos = x[1]
    n = struct.unpack(">I", d[pos + 0x14:pos + 0x18])[0]
    if n < 2 or n > MAX_BEATS or n > (x[3] - x[2]) // 8:
        return None
    ent = [struct.unpack(">HHI", d[pos + x[2] + 8 * i:pos + x[2] + 8 * i + 8]) for i in range(n)]
    ms = [e[2] for e in ent]
    if any(b <= a for a, b in zip(ms, ms[1:])):
        return None
    return ms, [e[0] & 255 for e in ent]


def pssi(d, t):
    """(mood, end beat, [(beat, kind)]) with the XOR mask removed; None if unusable."""
    x = first(d, t, "PSSI")
    if not x:
        return None
    tag = d[x[1]:x[1] + x[3]]
    n = struct.unpack(">H", tag[0x10:0x12])[0]
    if n == 0 or n > MAX_PHRASES or n > (x[3] - x[2]) // 24:
        return None
    b = bytearray(tag)
    if struct.unpack(">H", tag[0x12:0x14])[0] > 20:
        key = bytes((v + n) & 255 for v in BASE)
        for i in range(0x12, len(b)):
            b[i] ^= key[(i - 0x12) % 19]
    mood = struct.unpack(">H", b[0x12:0x14])[0]
    endb = struct.unpack(">H", b[0x1a:0x1c])[0]
    es = []
    for i in range(n):
        e = b[0x20 + 24 * i:0x38 + 24 * i]
        es.append((struct.unpack(">H", e[2:4])[0], struct.unpack(">H", e[4:6])[0]))
    return mood, endb, es


def loops(d, t, hot_too):
    """Loops of one file's PCOB/PCPT cues: (list, slot, start, end, status)."""
    out, found, seen = [], False, 0
    for code, pos, lh, lt in t:
        if code != "PCOB":
            continue
        found = True
        lst = struct.unpack(">I", d[pos + 0x0c:pos + 0x10])[0]
        if lst > 1:
            continue
        p, end = pos + lh, pos + lt
        while p + 12 <= end:
            ph, pt = struct.unpack(">II", d[p + 4:p + 12])
            if ph < 12 or pt < ph or pt > end - p:
                return []                      # malformed: the mod keeps no loops from this file
            if d[p:p + 4] == b"PCPT" and pt >= 0x28:
                slot, status = struct.unpack(">II", d[p + 0x0c:p + 0x14])
                typ = d[p + 0x1c]
                start, stop = struct.unpack(">II", d[p + 0x20:p + 0x28])
                if typ in (1, 2) and (lst == 0 or 1 <= slot <= 8):
                    seen += 1
                    if typ == 2 and (lst == 0 or hot_too):
                        out.append((lst, slot if lst else 0, start, stop, status))
            p += pt
    if not found or seen > CUE_SCAN:
        return []                              # no PCOB, or more cues than the mod scans
    return [c for c in out if c[3] != 0xFFFFFFFF and c[3] > c[2]]


def decode(usb, rel):
    """The expected fields after the rel, as the C tool prints them."""
    try:
        dat = open(os.path.join(usb, rel, "ANLZ0000.DAT"), "rb").read()
    except OSError:
        return "-1", "0", "0", "-", "0", "0", "0", "-"
    td = tags(dat)
    if td is None or not ppth(dat, td):
        return "-1", "0", "0", "-", "0", "0", "0", "-"
    g = grid(dat, td)
    if g is None:
        return "-2", "0", "0", "-", "0", "0", "0", "-"
    ms, bars = g
    held = []

    def take(cs):
        for c in cs:
            if (c[0], c[1], c[2], c[3]) not in [(h[0], h[1], h[2], h[3]) for h in held] \
                    and len(held) < MAX_CUES:
                held.append(c)

    take(loops(dat, td, False))
    bad = ("-3", "0", "0", "-", "0", "0", "0", "-")
    try:
        ext = open(os.path.join(usb, rel, "ANLZ0000.EXT"), "rb").read()
    except OSError:
        return bad
    te = tags(ext)
    ps = pssi(ext, te) if te is not None else None
    if ps is None:
        return bad
    mood, endb, es = ps
    if mood not in (1, 2, 3):
        return bad
    last = 0
    for beat, kind in es:
        if beat < 1 or beat > len(ms) or beat <= last or kind not in FAMILY[mood]:
            return bad
        last = beat
    if endb < last:
        return bad
    take(loops(ext, te, True))
    starts = [beat for beat, kind in es]  # a phrase is one PSSI entry
    hot = sum(1 for c in held if c[0] == 1)
    mem = [c for c in held if c[0] == 0]
    return ("0", str(mood), str(len(starts)), ",".join(map(str, starts[:3])), str(hot),
            str(len(mem)), str(sum(1 for c in mem if c[4] == 4)),
            "".join(str(b % 10) for b in bars))


def main():
    root, report = sys.argv[1], sys.argv[2]
    usb = next(os.path.join(root, p, "USBANLZ") for p in ("PIONEER", ".PIONEER")
               if os.path.isdir(os.path.join(root, p, "USBANLZ")))
    checked = bad = 0
    seen = set()
    for line in open(report, encoding="utf-8"):
        f = line.rstrip("\n").split("\t")
        checked += 1
        seen.add(f[0])
        want = decode(usb, f[0])
        if tuple(f[1:]) != want:
            bad += 1
            print("MISMATCH %s: C %s, Python %s" % (f[0], "|".join(f[1:]), "|".join(want)))
    # every folder with a .DAT must have been listed (the index leaves none out)
    on_disk = set()
    for p in os.listdir(usb):
        pd = os.path.join(usb, p)
        if os.path.isdir(pd):
            for q in os.listdir(pd):
                if os.path.isfile(os.path.join(pd, q, "ANLZ0000.DAT")):
                    on_disk.add(p + "/" + q)
    for rel in sorted(on_disk - seen):
        bad += 1
        print("MISMATCH %s: on the stick but not indexed" % rel)
    for rel in sorted(seen - on_disk):
        bad += 1
        print("MISMATCH %s: indexed but no .DAT on the stick" % rel)
    print("checked %d, mismatches %d" % (checked, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
