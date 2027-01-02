"""Makes sample archives for test.c, and checks the zip test.c made.  make.py <folder> [check]"""
import gzip, io, os, random, sys, tarfile, zipfile
d = sys.argv[1]; p = lambda n: os.path.join(d, n)
random.seed(3); big = "\n".join(f"{i},{random.choice(['Kisumu','Nairobi','Mombasa'])},{random.random()}" for i in range(120000)).encode()
if len(sys.argv) > 2:
    z = zipfile.ZipFile(p("mine.zip")); assert z.testzip() is None; assert z.read("a/dir/big.txt") == big; assert z.read("a/café.txt") == b"hi"; assert z.read("a/empty.txt") == b""; assert z.read("a.zip") == open(p("a.zip"), "rb").read()
    i = z.getinfo("a/dir/big.txt"); print("python agrees with the zip; text packed to %d%%" % (i.compress_size * 100 // i.file_size)); sys.exit()
os.makedirs(d, exist_ok=True); open(p("big.txt"), "wb").write(big)
with zipfile.ZipFile(p("a.zip"), "w", zipfile.ZIP_DEFLATED) as z: z.writestr("dir/", ""); z.writestr("dir/big.txt", big); z.writestr("café.txt", "hi"); z.writestr("empty.txt", "")
with zipfile.ZipFile(p("stored.zip"), "w") as z: z.writestr("big.txt", big)
with zipfile.ZipFile(p("evil.zip"), "w") as z: z.writestr("../../up.txt", "x")
b = bytearray(open(p("stored.zip"), "rb").read()); b[5000] ^= 1; open(p("broken.zip"), "wb").write(b)
b = bytearray(open(p("evil.zip"), "rb").read()); b[6] |= 1; i = b.index(b"PK\x01\x02"); b[i + 8] |= 1; open(p("locked.zip"), "wb").write(b)
def tar(name, mode, items, fmt):
    with tarfile.open(p(name), mode, format=fmt) as t:
        for n, x in items:
            i = tarfile.TarInfo(n)
            if x is None: i.type = tarfile.DIRTYPE; t.addfile(i)
            else: i.size = len(x); t.addfile(i, io.BytesIO(x))
two = [("dir", None), ("dir/big.txt", big), ("small.txt", b"s")]
tar("b.tar", "w", two, tarfile.GNU_FORMAT); tar("c.tar.gz", "w:gz", two, tarfile.USTAR_FORMAT)
tar("pax.tar", "w", [("n" * 150 + "/café.txt", b"pax"), ("z.txt", b"")], tarfile.PAX_FORMAT)
open(p("d.txt.gz"), "wb").write(gzip.compress(big[:1000]) + gzip.compress(big[1000:]))
with zipfile.ZipFile(p("x.xlsx"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("_rels/.rels", '<Relationships><Relationship Id="r1" Type="http://x/officeDocument" Target="xl/workbook.xml"/></Relationships>')
    z.writestr("xl/workbook.xml", '<workbook><sheets><sheet name="People" sheetId="1" r:id="r1"/></sheets></workbook>')
    z.writestr("xl/_rels/workbook.xml.rels", '<Relationships><Relationship Id="r1" Type="http://x/worksheet" Target="worksheets/s.xml"/><Relationship Id="r2" Type="http://x/sharedStrings" Target="ss.xml"/></Relationships>')
    z.writestr("xl/ss.xml", '<sst><si><t>name</t></si><si><t>score</t></si><si><t>Achieng</t></si><si><t>Otieno</t></si></sst>')
    z.writestr("xl/worksheets/s.xml", '<worksheet><sheetData><row r="1"><c r="A1" t="s"><v>0</v></c><c r="B1" t="s"><v>1</v></c></row><row r="2"><c r="A2" t="s"><v>2</v></c><c r="B2"><v>7</v></c></row><row r="3"><c r="A3" t="s"><v>3</v></c><c r="B3"><v>42.5</v></c></row></sheetData></worksheet>')

# ---------- for the Black Box ----------
import struct, subprocess, zlib, hashlib
w = lambda n, b: open(p(n), "wb").write(b)
HEX = {"ssl.bin": "53616c7465645f5ff709a3a3574e320188b8029511eefb3558accb19f0a52b71539d2039d1c6f0236e8a6fd7f694ea5472d12e7af5221aacb0b073e4c4df09b1de49549229762a176de724274018f6b46fbab9e16fd1e6361a1bd560b8f27dcdccb1a169e783e83b6491d92b7584df8345919fab621f54386ff9c57cbfdf5387fc4fcde8b2b0aaf87a5edf1faa66d02902fb10dd458abf47817f56627322c2abc1e95a37cce1f74a1d40aceaea445ac19aa0f1822c42bc9d49f0558b3ff7f1ec9acb6724707f5347682682a921f64822755500fb195eec5af108c4cc97adaedd35296ee1961a707ff6fdb605e376a177a488281916bb3238e61a1880cc1a02d62eb8e8dc19af7667b37f00ec3012f07d623b11eda2945ef2f945174fce7f55a5c81a10939aa973c03ea2053446eec5cd70a51c295e46adc74ba608e6a69b22945d3d4ae4845a952d6a269ffc156430eb9528cf3eae6a9c603e12f2b930d57daa13362ff60b5addc0d2c7a4217457a3d7",
       "bnlock.bin": "424e495442494e1a0100000001000000c027090000001000ad7374a16ef8cdafd062ac8cb051e049221e850282edf9e30e0fa3f994692c8974ef69e16d59faca1649ed263b2484e6000000000000000000000000000000000000000000000000a600008052203ea72c940cc64ea2c7dfe8587bbcd4df905dc988defaba312194b62d0f1ad450e172577fb3e15f2c71bd1657c186f0f167a1483ab70f19d1e57f5c4add48569851ad3690c18e40a61051336d898e4853e960fd96c6be6e7b9ff784f530413328bfad805b415ab10c191b7870fadd383cd1916e3cbd0b5cadbf9facf5265d2f6e31f6b6da0152534fd8795471ee4cea090d689c62d2d82cbc353adef0c2a15dea2519789123f064ad83f2c5a521cb9af1ff92ef52",
       "bnopen.bin": "424e495442494e1a01000000000000000000000000001000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000a6000080020000000200000000000000000000000000000000000000696e010000000b0000000b00000000000000cd9cea7af896dd01696e2f6e6f74652e747874736563726574206e6f7465020000000600000000000000000000000000000000000000696e2f737562010000000c0000000400000000000000cdc3ea7af896dd01696e2f7375622f642e747874646565700000000000000000000000000000000000000000000000009de4a59384bd72a2e1aeff741a04c692"}
for n, h in HEX.items(): w(n, bytes.fromhex(h))
def zipped(items):
    f = io.BytesIO()
    with zipfile.ZipFile(f, "w", zipfile.ZIP_DEFLATED) as z:
        for n, b in items: z.writestr(n, b)
    return f.getvalue()
def tarred(items, mode="w:gz"):
    f = io.BytesIO()
    with tarfile.open(fileobj=f, mode=mode) as t:
        for n, b in items: i = tarfile.TarInfo(n); i.size = len(b); t.addfile(i, io.BytesIO(b))
    return f.getvalue()
docx = zipped([("[Content_Types].xml", "<x/>"), ("word/document.xml", "<w/>")])
deep = zipped([("in.txt", b"bottom")])
for i in range(5): deep = tarred([("l%d.zip" % i if i % 2 == 0 else "l%d.tar.gz" % i, deep)]) if i % 2 == 0 else zipped([("m%d.tar.gz" % i, deep)])
w("deep.bin", deep)
w("mixed.bin", tarred([("site/a.php", b"<?php"), ("site/doc.docx", docx), ("site/old.zip", zipped([("x/1.txt", b"one"), ("2.txt", b"two")])), ("site/dump.sql.gz", gzip.compress(b"SELECT 1;")), ("site/bad.zip", b"PK\3\4" + b"junk" * 50), ("../../out.txt", b"o")]))
w("doc.bin", docx); w("text.bin", b"just words\n"); w("odd.bin", bytes(range(256)) * 40); w("none.bin", b"")
os.makedirs(p("src/in"), exist_ok=True); w("src/in/big.txt", big); w("src/in/s.txt", b"small")
if os.name == "nt":
    T = os.path.join(os.environ["SystemRoot"], "System32", "tar.exe")
    for n, o in (("t.7z", ["--format=7zip"]), ("t.tar.xz", ["-J"]), ("t.tar.bz2", ["-j"]), ("t.tar.zst", ["--zstd"])): subprocess.run([T, "-cf", p(n), *o, "-C", p("src"), "in"], check=True)
else:                                                                    # the same library that Windows' tar.exe uses
    import ctypes as C
    L = C.CDLL("libarchive.so.13"); V, I = C.c_void_p, C.c_int64
    L.archive_write_new.restype = L.archive_entry_new.restype = V; L.archive_entry_set_size.argtypes = [V, I]; L.archive_write_data.argtypes = [V, C.c_char_p, C.c_size_t]; L.archive_write_data.restype = I
    def must(r): assert r >= 0, r
    for n, fm, fi in (("t.7z", "7zip", "none"), ("t.tar.xz", "ustar", "xz"), ("t.tar.bz2", "ustar", "bzip2")):
        a = V(L.archive_write_new()); must(getattr(L, "archive_write_set_format_" + fm)(a)); must(getattr(L, "archive_write_add_filter_" + fi)(a)); must(L.archive_write_open_filename(a, os.fsencode(p(n))))
        for m, x in (("in/big.txt", big), ("in/s.txt", b"small")):
            e = V(L.archive_entry_new()); L.archive_entry_set_pathname(e, m.encode()); L.archive_entry_set_size(e, len(x)); L.archive_entry_set_filetype(e, 0o100000); L.archive_entry_set_perm(e, 0o644); must(L.archive_write_header(a, e)); assert L.archive_write_data(a, x, len(x)) == len(x); L.archive_entry_free(e)
        must(L.archive_write_close(a)); L.archive_write_free(a)
    Z = C.CDLL("libzstd.so.1"); Z.ZSTD_createCCtx.restype = V; Z.ZSTD_compressBound.argtypes = [C.c_size_t]; Z.ZSTD_compressBound.restype = Z.ZSTD_compress2.restype = C.c_size_t; Z.ZSTD_compress2.argtypes = [V, V, C.c_size_t, C.c_char_p, C.c_size_t]
    x = tarred([("in/big.txt", big), ("in/s.txt", b"small")], "w"); c = V(Z.ZSTD_createCCtx()); Z.ZSTD_CCtx_setParameter(c, 201, 1); o = C.create_string_buffer(Z.ZSTD_compressBound(len(x))); k = Z.ZSTD_compress2(c, o, len(o), x, len(x)); w("t.tar.zst", o.raw[:k])      # with a checksum, as the zstd program does
def vint(n):
    o = b""
    while True:
        o += bytes([n & 127 | (128 if n > 127 else 0)]); n >>= 7
        if not n: return o
def rarblock(b): b = vint(len(b)) + b; return struct.pack("<I", zlib.crc32(b)) + b
def rar(items):                                                          # RAR 5, stored
    o = b"Rar!\x1a\x07\x01\x00" + rarblock(vint(1) + vint(0) + vint(0))
    for n, b in items: n = n.encode(); o += rarblock(vint(2) + vint(2) + vint(len(b)) + vint(4) + vint(len(b)) + vint(32) + struct.pack("<I", zlib.crc32(b)) + vint(0) + vint(0) + vint(len(n)) + n) + b
    return o + rarblock(vint(5) + vint(0) + vint(0))
w("t.rar", rar([("in/big.txt", big), ("in/s.txt", b"small")]))
w("bomb.bin", gzip.compress(bytes(300 << 20), 9)); w("many.bin", tarred([("f%d" % i, b"") for i in range(3000)]))
f = io.BytesIO()
with tarfile.open(fileobj=f, mode="w") as t:
    for n, ty, l in (("s", tarfile.SYMTYPE, "C:/Windows"), ("h", tarfile.LNKTYPE, "../x"), ("d", tarfile.CHRTYPE, ""), ("ok.txt", tarfile.REGTYPE, "")): i = tarfile.TarInfo(n); i.type = ty; i.linkname = l; t.addfile(i, io.BytesIO(b""))
w("links.bin", f.getvalue())
def bmp(x, y): r = b"".join(bytes([c & 255, r & 255, 9]) for r in range(y) for c in range(x)) if x % 4 == 0 else b""; return b"BM" + struct.pack("<IHHI", 54 + len(r), 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, x, -y, 1, 24, 0, len(r), 0, 0, 0, 0) + r
w("p.bmp", bmp(640, 400)); w("bad.bmp", bmp(640, 400)[:200])
w("j.json", b'{"people":[{"n":"A","v":1},{"n":"B","v":2}],"places":[{"c":"X"},{"c":"Y"}]}'); w("one.json", b'[{"n":"A","v":1},{"n":"B","v":2}]')
