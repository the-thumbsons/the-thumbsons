"""Print the <meta-data> name/value pairs from an APK's binary AndroidManifest.xml (Android binary XML)."""
import struct
import sys


def main(path):
    d = open(path, 'rb').read()
    typ, hsz, _ = struct.unpack_from('<HHI', d, 0)
    if typ != 0x0003:
        sys.exit('not binary XML')
    pos, strings = hsz, []
    while pos + 8 <= len(d):
        ctype, chsz, csize = struct.unpack_from('<HHI', d, pos)
        if csize == 0:
            break
        if ctype == 0x0001:  # string pool
            count, _, flags, str_start, _ = struct.unpack_from('<IIIII', d, pos + 8)
            offs = struct.unpack_from('<%dI' % count, d, pos + 28)
            for o in offs:
                p = pos + str_start + o
                if flags & 0x100:  # UTF-8: utf16 length, then utf8 length (each 1 or 2 bytes)
                    p += 2 if d[p] & 0x80 else 1
                    n = d[p]
                    if n & 0x80:
                        n = ((n & 0x7F) << 8) | d[p + 1]
                        p += 2
                    else:
                        p += 1
                    strings.append(d[p:p + n].decode('utf-8', 'replace'))
                else:
                    n = struct.unpack_from('<H', d, p)[0]
                    p += 2
                    if n & 0x8000:
                        n = ((n & 0x7FFF) << 16) | struct.unpack_from('<H', d, p)[0]
                        p += 2
                    strings.append(d[p:p + 2 * n].decode('utf-16-le', 'replace'))
        elif ctype == 0x0102:  # start element
            _, name_i, a_start, a_size, a_count = struct.unpack_from('<IIHHH', d, pos + 16)
            if strings[name_i] == 'meta-data':
                attrs = {}
                for k in range(a_count):
                    a = pos + 16 + a_start + k * a_size
                    _, an, raw, _, _, dtype, data = struct.unpack_from('<IIIHBBI', d, a)
                    if dtype == 0x03:
                        v = strings[data]
                    elif dtype == 0x04:
                        v = round(struct.unpack('<f', struct.pack('<I', data))[0], 4)
                    elif dtype == 0x12:
                        v = bool(data)
                    elif dtype in (0x10, 0x11):
                        v = data
                    else:
                        v = f'(type {dtype:#x}) {data:#x}'
                    attrs[strings[an]] = v
                print(f"{attrs.get('name')} = {attrs.get('value', attrs.get('resource'))!r}")
        pos += csize


main(sys.argv[1])
