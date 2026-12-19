"""arsc_raw.py resources.arsc TYPE NAME: list the files a resource (e.g. raw/help) maps to, per configuration."""
import struct
import sys


def string_pool(d, off):
    _, hsize, size = struct.unpack_from('<HHI', d, off)
    count, _, flags, start, _ = struct.unpack_from('<IIIII', d, off + 8)
    utf8 = flags & 0x100
    offs = struct.unpack_from('<%dI' % count, d, off + hsize)
    out = []
    for o in offs:
        p = off + start + o
        if utf8:
            n = d[p]; p += 2 if n & 0x80 else 1          # UTF-16 length, skipped
            n = d[p]
            if n & 0x80:
                n = ((n & 0x7f) << 8) | d[p + 1]; p += 2
            else:
                p += 1
            out.append(d[p:p + n].decode('utf-8', 'replace'))
        else:
            n, = struct.unpack_from('<H', d, p); p += 2
            if n & 0x8000:
                n2, = struct.unpack_from('<H', d, p); p += 2
                n = ((n & 0x7fff) << 16) | n2
            out.append(d[p:p + 2 * n].decode('utf-16-le', 'replace'))
    return out, off + size


d = open(sys.argv[1], 'rb').read()
want_type, want_name = sys.argv[2], sys.argv[3]
_, hsize, size, npkg = struct.unpack_from('<HHII', d, 0)
p = hsize
glob, p = string_pool(d, p)
while p < len(d):
    ctype, chsize, csize = struct.unpack_from('<HHI', d, p)
    if ctype != 0x0200:
        p += csize
        continue
    pkg = p
    type_str_off, _, key_str_off = struct.unpack_from('<III', d, pkg + 268)
    types, _ = string_pool(d, pkg + type_str_off)
    keys, _ = string_pool(d, pkg + key_str_off)
    q = pkg + chsize
    while q < pkg + csize:
        t, th, ts = struct.unpack_from('<HHI', d, q)
        if t == 0x0201:
            tid, flags = d[q + 8], d[q + 9]
            count, start = struct.unpack_from('<II', d, q + 12)
            cfg = q + 20
            lang = d[cfg + 8:cfg + 10].rstrip(b'\0').decode('latin-1')
            country = d[cfg + 10:cfg + 12].rstrip(b'\0').decode('latin-1')
            if types[tid - 1] == want_type:
                idx_base = q + th
                entries = []
                if flags & 0x01:  # sparse
                    for i in range(count):
                        ei, eo = struct.unpack_from('<HH', d, idx_base + 4 * i)
                        entries.append((ei, eo * 4))
                elif flags & 0x02:  # 16-bit offsets
                    for i in range(count):
                        eo, = struct.unpack_from('<H', d, idx_base + 2 * i)
                        if eo != 0xffff:
                            entries.append((i, eo * 4))
                else:
                    for i in range(count):
                        eo, = struct.unpack_from('<I', d, idx_base + 4 * i)
                        if eo != 0xffffffff:
                            entries.append((i, eo))
                for i, eo in entries:
                    e = q + start + eo
                    esize, eflags, key = struct.unpack_from('<HHI', d, e)
                    if keys[key] != want_name or eflags & 0x0001:
                        continue
                    vsize, _, vtype, vdata = struct.unpack_from('<HBBI', d, e + esize)
                    val = glob[vdata] if vtype == 0x03 else hex(vdata)
                    loc = (lang or 'default') + ('-' + country if country else '')
                    print(f"{want_type}/{want_name} [{loc}] -> {val}")
        q += ts
    p += csize
