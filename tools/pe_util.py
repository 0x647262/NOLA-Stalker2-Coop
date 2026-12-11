"""PE32+ image helpers shared by the build-check and reverse-engineering tools.

Pure standard library: ``tools/gen_buildchk.py``, ``tools/check_exe_sigs.py`` and the
offline tests import this module under ``python -I`` with no third-party packages, so
nothing here may import ``capstone`` or any other dependency.

RVAs are offsets from the image base; VAs are absolute virtual addresses.
"""

from __future__ import annotations

import bisect
import os
import re
import struct

DEFAULT_GAME_DIR = (
    r"C:\Program Files (x86)\Steam\steamapps\common\S.T.A.L.K.E.R. 2 Heart of Chornobyl"
)
EXE_RELATIVE = os.path.join(
    "Stalker2", "Binaries", "Win64", "Stalker2-Win64-Shipping.exe"
)


def default_exe_path():
    """Return the game executable: ``$S2_EXE``, then ``$S2_GAME_DIR``, then Steam."""
    explicit = os.environ.get("S2_EXE")
    if explicit:
        return explicit
    game = os.environ.get("S2_GAME_DIR") or DEFAULT_GAME_DIR
    return os.path.join(game, EXE_RELATIVE)


def compile_aob(pattern):
    """Compile a space-separated hex/``??`` pattern into a bytes regex."""
    parts = []
    for tok in pattern.strip().split():
        if tok in ("?", "??"):
            parts.append(b".")
        else:
            parts.append(re.escape(bytes([int(tok, 16)])))
    return re.compile(b"".join(parts), re.DOTALL)


def tokens_match(tokens, buf):
    """True when ``buf`` matches the AOB token list byte by byte (``??`` wildcard)."""
    if buf is None or len(buf) < len(tokens):
        return False
    return all(t == "??" or int(t, 16) == buf[i] for i, t in enumerate(tokens))


class Pe:
    """Minimal PE32+ reader: sections, read/translate, relocs, version, .pdata."""

    def __init__(self, data):
        self.data = data
        d = data
        if len(d) < 0x40 or d[:2] != b"MZ":
            raise ValueError("not a PE file")
        e = struct.unpack_from("<I", d, 0x3C)[0]
        if d[e : e + 4] != b"PE\0\0":
            raise ValueError("not a PE file")
        nsec, self.timestamp = struct.unpack_from("<HI", d, e + 6)
        optsize = struct.unpack_from("<H", d, e + 20)[0]
        opt = e + 24
        if struct.unpack_from("<H", d, opt)[0] != 0x20B:
            raise ValueError("not PE32+")
        self.image_base = struct.unpack_from("<Q", d, opt + 24)[0]
        self.size_of_image = struct.unpack_from("<I", d, opt + 56)[0]
        ndir = struct.unpack_from("<I", d, opt + 108)[0]
        self.dirs = [
            struct.unpack_from("<II", d, opt + 112 + 8 * i)
            for i in range(min(ndir, 16))
        ]
        so = opt + optsize
        self.sections = []
        self.section_chars = {}
        for i in range(nsec):
            s = so + 40 * i
            name = d[s : s + 8].rstrip(b"\0").decode("ascii", "replace")
            vsize, va, rsize, raw = struct.unpack_from("<IIII", d, s + 8)
            chars = struct.unpack_from("<I", d, s + 36)[0]
            self.sections.append((name, va, vsize, raw, rsize))
            self.section_chars[name] = chars
        self._relocs = None
        self._pdata = None
        self._pdata_starts = None

    def section(self, rva):
        for s in self.sections:
            if s[1] <= rva < s[1] + max(s[2], s[4]):
                return s
        return None

    def section_by_name(self, name):
        for s in self.sections:
            if s[0] == name:
                return s
        return None

    def read(self, rva, n):
        s = self.section(rva)
        if s is None:
            return None
        _name, va, vsize, raw, rsize = s
        if rva + n > va + max(vsize, rsize):
            return None
        out = bytearray(n)
        avail = max(0, min(n, rsize - (rva - va)))
        out[:avail] = self.data[raw + rva - va : raw + rva - va + avail]
        return bytes(out)

    def rva_to_off(self, rva):
        """File offset of an RVA, or None when the RVA has no raw bytes."""
        for _name, va, _vsize, raw, rsize in self.sections:
            if va <= rva < va + rsize:
                return raw + rva - va
        return None

    def off_to_rva(self, off):
        """RVA of a file offset, or None when the offset is not inside a section."""
        for _name, va, _vsize, raw, rsize in self.sections:
            if raw <= off < raw + rsize:
                return va + off - raw
        return None

    def va(self, rva):
        return self.image_base + rva

    def rva_from_va(self, addr):
        return addr - self.image_base if addr >= self.image_base else addr

    def text_vsize(self):
        s = self.section_by_name(".text")
        return s[2] if s is not None else None

    def relocs(self):
        if self._relocs is not None:
            return self._relocs
        lens = {}
        rva, size = self.dirs[5] if len(self.dirs) > 5 else (0, 0)
        blob = self.read(rva, size) if size else b""
        p = 0
        while p + 8 <= len(blob):
            page, bs = struct.unpack_from("<II", blob, p)
            if bs < 8:
                break
            for k in range(p + 8, p + bs, 2):
                ent = struct.unpack_from("<H", blob, k)[0]
                t, off = ent >> 12, ent & 0xFFF
                if t == 10:
                    lens[page + off] = 8
                elif t == 3:
                    lens[page + off] = 4
            p += bs
        self._reloc_len = lens
        self._relocs = sorted(lens)
        return self._relocs

    def reloc_bytes(self, rva, n):
        rs = self.relocs()
        i = bisect.bisect_left(rs, rva - 8)
        wild = set()
        while i < len(rs) and rs[i] < rva + n:
            r = rs[i]
            for k in range(self._reloc_len[r]):
                if rva <= r + k < rva + n:
                    wild.add(r + k - rva)
            i += 1
        return wild

    def pdata(self):
        """Sorted ``(begin_rva, end_rva, unwind_rva)`` RUNTIME_FUNCTION tuples."""
        if self._pdata is not None:
            return self._pdata
        rva, size = self.dirs[3] if len(self.dirs) > 3 else (0, 0)
        out = []
        if size >= 12:
            blob = self.read(rva, size) or b""
            for off in range(0, len(blob) - 11, 12):
                begin, end, unwind = struct.unpack_from("<III", blob, off)
                if begin and end > begin:
                    out.append((begin, end, unwind))
        out.sort()
        self._pdata = out
        self._pdata_starts = [e[0] for e in out]
        return out

    def func_bounds(self, rva):
        """``(begin_rva, end_rva)`` of the .pdata function containing ``rva``."""
        pdata = self.pdata()
        if not pdata:
            return None
        i = bisect.bisect_right(self._pdata_starts, rva) - 1
        if i < 0:
            return None
        begin, end, _unwind = pdata[i]
        return (begin, end) if rva < end else None

    def version(self):
        rva, size = self.dirs[2] if len(self.dirs) > 2 else (0, 0)
        if not size:
            return None
        root = rva

        def entries(off):
            h = self.read(root + off, 16)
            if h is None:
                return []
            nn, ni = struct.unpack_from("<HH", h, 12)
            out = []
            for k in range(nn + ni):
                rec = self.read(root + off + 16 + 8 * k, 8)
                if rec is None:
                    break
                out.append(struct.unpack_from("<II", rec))
            return out

        def child(off, want):
            for ident, o in entries(off):
                if want is None or (not ident & 0x80000000 and ident == want):
                    return o
            return None

        o = child(0, 16)
        if o is None or not o & 0x80000000:
            return None
        o = child(o & 0x7FFFFFFF, None)
        if o is None or not o & 0x80000000:
            return None
        o = child(o & 0x7FFFFFFF, None)
        if o is None or o & 0x80000000:
            return None
        rec = self.read(root + o, 8)
        if rec is None:
            return None
        drva, dsize = struct.unpack("<II", rec)
        vi = self.read(drva, dsize)
        if vi is None or len(vi) < 6 + 32 + 52:
            return None
        _wlen, vlen, _wtype = struct.unpack_from("<HHH", vi, 0)
        key = "VS_VERSION_INFO\0".encode("utf-16-le")
        if vi[6 : 6 + len(key)] != key or vlen < 52:
            return None
        p = (6 + len(key) + 3) & ~3
        sig, _, ms, ls = struct.unpack_from("<IIII", vi, p)
        if sig != 0xFEEF04BD:
            return None
        return f"{ms >> 16}.{ms & 0xFFFF}.{ls >> 16}.{ls & 0xFFFF}"

    def loader_written(self):
        spans = []
        for i in (1, 6, 9, 10, 12, 13):
            if i < len(self.dirs) and self.dirs[i][1]:
                spans.append((self.dirs[i][0], self.dirs[i][0] + self.dirs[i][1]))
        lc_rva, lc_size = self.dirs[10] if len(self.dirs) > 10 else (0, 0)
        lc = self.read(lc_rva, lc_size) if lc_size else None
        if lc:
            base = self.image_base
            for off in (
                0x58,
                0x70,
                0x78,
                0xD8,
                0xE8,
                0x118,
                0x120,
                0x128,
                0x130,
                0x138,
            ):
                if off + 8 <= len(lc):
                    addr = struct.unpack_from("<Q", lc, off)[0]
                    if base <= addr < base + self.size_of_image:
                        spans.append((addr - base, addr - base + 8))
        return spans
