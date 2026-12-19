"""Copies the license texts of a few products out of a Chromium/Electron LICENSES.chromium.html file.

    python3 -I tools/notices_from_chromium.py LICENSES.chromium.html OUT.txt "Title one" "Title two" ...

Our ANGLE libraries come from an Electron build, and Electron ships every license of what it contains in that
file (about 750 products). This keeps only the products named, as plain text. Fails if a title is missing.
"""
import html
import re
import sys


def main():
    src, out, titles = sys.argv[1], sys.argv[2], sys.argv[3:]
    with open(src, "r", encoding="utf-8", errors="replace") as f:
        page = f.read()
    products = {}
    for block in page.split('<div class="product">')[1:]:
        t = re.search(r'<span class="title">(.*?)</span>', block, re.S)
        lic = re.search(r"<pre>(.*?)</pre>", block, re.S)
        home = re.search(r'<span class="homepage"><a href="([^"]+)"', block)
        if t and lic:
            name = html.unescape(t.group(1)).strip()
            products.setdefault(name, (home.group(1) if home else "", html.unescape(lic.group(1)).strip()))
    missing = [t for t in titles if t not in products]
    if missing:
        print("not found in %s: %s" % (src, ", ".join(missing)), file=sys.stderr)
        return 1
    with open(out, "w", encoding="utf-8") as f:
        f.write("License texts for the ANGLE libraries (libEGL.dylib, libGLESv2.dylib), as listed in the\n"
                "LICENSES.chromium.html file of the Electron build they were taken from.\n")
        for t in titles:
            home, text = products[t]
            f.write("\n" + "=" * 100 + "\n%s\n%s\n" % (t, home) + "=" * 100 + "\n\n" + text + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
