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
