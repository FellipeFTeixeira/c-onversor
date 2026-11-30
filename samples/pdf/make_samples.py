#!/usr/bin/env python3
"""Generates the sample PDFs used by the C-onversor tests (raw PDF syntax, no extra packages).

Usage:  python samples/pdf/make_samples.py [output-dir]      (default: the folder of this script)
Pillow is needed only for scan-ptbr.pdf.  Output is deterministic (no timestamps).

Files:
  text-3p.pdf          3 pages A4 portrait, real Helvetica text "Página 1..3"
  rotated.pdf          4 pages, /Rotate 0, 90, 180 (inherited from /Pages), 270; red square at the user-space top-left
  cropbox.pdf          1 page, MediaBox 595x842, CropBox [50 50 400 600] (non-zero origin), frame drawn on the CropBox
  scan-ptbr.pdf        1 page that is only an image of Portuguese text (OCR input)
  landscape-mixed.pdf  2 pages: A4 portrait and A4 landscape
  encrypted-user.pdf   RC4-40 encrypted, user password "user", owner password "owner"
  broken.pdf           text-3p.pdf truncated to 60 %
"""
import hashlib
import io
import os
import struct
import sys

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))


class Pdf:
    """Tiny writer: objects are added as bytes bodies, ids are allocated on demand."""

    def __init__(self):
        self.objs = {}
        self.next_id = 1

    def new_id(self):
        i = self.next_id
        self.next_id += 1
        return i

    def put(self, oid, body):
        if isinstance(body, str):
            body = body.encode("latin-1")
        self.objs[oid] = body

    def add(self, body):
        oid = self.new_id()
        self.put(oid, body)
        return oid

    def stream(self, dict_extra, data):
        head = "<< %s /Length %d >>\nstream\n" % (dict_extra, len(data))
        return head.encode("latin-1") + data + b"\nendstream"

    def render(self, root, extra_trailer="", obj_filter=None):
        out = io.BytesIO()
        out.write(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
        offsets = {}
        for oid in sorted(self.objs):
            offsets[oid] = out.tell()
            body = self.objs[oid]
            if obj_filter:
                body = obj_filter(oid, body)
            out.write(b"%d 0 obj\n" % oid + body + b"\nendobj\n")
        xref = out.tell()
        n = max(self.objs) + 1
        out.write(b"xref\n0 %d\n" % n)
        out.write(b"0000000000 65535 f \n")
        for oid in range(1, n):
            out.write(b"%010d 00000 n \n" % offsets[oid])
        out.write(("trailer\n<< /Size %d /Root %d 0 R %s >>\nstartxref\n%d\n%%%%EOF\n" % (n, root, extra_trailer, xref)).encode("latin-1"))
        return out.getvalue()


def esc(s):
    return s.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")


def text_page_content(title, lines):
    """Content stream (WinAnsi bytes) with a big title and some body lines."""
    parts = ["BT /F1 36 Tf 72 740 Td (%s) Tj ET" % esc(title)]
    y = 700
    for ln in lines:
        parts.append("BT /F1 12 Tf 72 %d Td (%s) Tj ET" % (y, esc(ln)))
        y -= 18
    return "\n".join(parts).encode("cp1252")


def build_text_doc(pages, mediabox="[0 0 595 842]", page_extra=None, pages_extra=""):
    pdf = Pdf()
    cat = pdf.new_id()
    pages_id = pdf.new_id()
    font = pdf.add("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>")
    kids = []
    for i, (content, extra) in enumerate(pages):
        cid = pdf.add(pdf.stream("", content))
        pid = pdf.add("<< /Type /Page /Parent %d 0 R /MediaBox %s /Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R %s >>"
                      % (pages_id, mediabox, font, cid, extra))
        kids.append(pid)
    pdf.put(pages_id, "<< /Type /Pages /Kids [%s] /Count %d %s >>" % (" ".join("%d 0 R" % k for k in kids), len(kids), pages_extra))
    pdf.put(cat, "<< /Type /Catalog /Pages %d 0 R >>" % pages_id)
    return pdf, cat


def text_3p():
    pages = []
    for n in (1, 2, 3):
        c = text_page_content("P\u00e1gina %d" % n, ["Documento de teste do C-onversor.", "Esta \u00e9 a p\u00e1gina n\u00famero %d de 3." % n])
        pages.append((c, ""))
    pdf, cat = build_text_doc(pages)
    return pdf.render(cat)


def rotated():
    pages = []
    labels = [("R=0", "/Rotate 0"), ("R=90", "/Rotate 90"), ("R=180 (herdado)", ""), ("R=270", "/Rotate 270")]
    for label, extra in labels:
        c = ("1 0 0 rg 36 770 36 36 re f\n"            # red square at the user-space top-left (36,36 from the top)
             "BT /F1 28 Tf 120 780 Td (%s) Tj ET\n"
             "0 0 1 rg 523 36 36 36 re f\n"            # blue square at the user-space bottom-right
             "BT /F1 12 Tf 72 400 Td (Marcador de rotacao) Tj ET") % esc(label)
        pages.append((c.encode("cp1252"), extra))
    pdf, cat = build_text_doc(pages, pages_extra="/Rotate 180")
    return pdf.render(cat)


def cropbox():
    c = ("0 0.5 0 RG 3 w 50 50 350 550 re S\n"       # frame on the CropBox [50 50 400 600]
         "0 0 1 rg 50 564 36 36 re f\n"              # blue square at the CropBox top-left corner
         "BT /F1 20 Tf 70 540 Td (CropBox 50 50 400 600) Tj ET\n"
         "BT /F1 12 Tf 70 500 Td (Origem nao nula) Tj ET\n"
         "0.8 g 0 0 595 20 re f 0.8 g 0 822 595 20 re f")
    pdf, cat = build_text_doc([(c.encode("cp1252"), "/CropBox [50 50 400 600]")])
    return pdf.render(cat)


def landscape_mixed():
    pdf = Pdf()
    cat = pdf.new_id()
    pages_id = pdf.new_id()
    font = pdf.add("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>")
    kids = []
    for title, mb in (("Retrato", "[0 0 595 842]"), ("Paisagem", "[0 0 842 595]")):
        cid = pdf.add(pdf.stream("", ("BT /F1 36 Tf 72 500 Td (%s) Tj ET" % title).encode("cp1252")))
        kids.append(pdf.add("<< /Type /Page /Parent %d 0 R /MediaBox %s /Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R >>"
                            % (pages_id, mb, font, cid)))
    pdf.put(pages_id, "<< /Type /Pages /Kids [%s] /Count 2 >>" % " ".join("%d 0 R" % k for k in kids))
    pdf.put(cat, "<< /Type /Catalog /Pages %d 0 R >>" % pages_id)
    return pdf.render(cat)


def scan_ptbr():
    from PIL import Image, ImageDraw, ImageFont
    dpi = 200
    w, h = int(8.27 * dpi), int(11.69 * dpi)             # A4 at 200 DPI
    img = Image.new("L", (w, h), 255)
    d = ImageDraw.Draw(img)
    font = ImageFont.truetype(r"C:\Windows\Fonts\arial.ttf", 52)
    small = ImageFont.truetype(r"C:\Windows\Fonts\arial.ttf", 44)
    d.text((140, 200), "Relat\u00f3rio de inspe\u00e7\u00e3o \u2014 a\u00e7\u00e3o conclu\u00edda em 30/11/2026", font=font, fill=0)
    y = 340
    for ln in ("Todos os equipamentos foram verificados.", "N\u00e3o houve ocorr\u00eancias graves durante a visita.",
               "Pr\u00f3xima revis\u00e3o prevista para dezembro."):
        d.text((140, y), ln, font=small, fill=0)
        y += 90
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=92, dpi=(dpi, dpi))
    jpg = buf.getvalue()
    pdf = Pdf()
    cat = pdf.new_id()
    pages_id = pdf.new_id()
    im = pdf.add(pdf.stream("/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /DCTDecode" % (w, h), jpg))
    cid = pdf.add(pdf.stream("", b"q 595.28 0 0 841.89 0 0 cm /Im1 Do Q"))
    pid = pdf.add("<< /Type /Page /Parent %d 0 R /MediaBox [0 0 595.28 841.89] /Resources << /XObject << /Im1 %d 0 R >> >> /Contents %d 0 R >>"
                  % (pages_id, im, cid))
    pdf.put(pages_id, "<< /Type /Pages /Kids [%d 0 R] /Count 1 >>" % pid)
    pdf.put(cat, "<< /Type /Catalog /Pages %d 0 R >>" % pages_id)
    return pdf.render(cat)


# ---- RC4-40 (standard security handler, V1 / R2); streams only, which is all these samples have ----
PAD = bytes([0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08,
             0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A])


def rc4(key, data):
    s = list(range(256))
    j = 0
    for i in range(256):
        j = (j + s[i] + key[i % len(key)]) % 256
        s[i], s[j] = s[j], s[i]
    out = bytearray()
    i = j = 0
    for b in data:
        i = (i + 1) % 256
        j = (j + s[i]) % 256
        s[i], s[j] = s[j], s[i]
        out.append(b ^ s[(s[i] + s[j]) % 256])
    return bytes(out)


def encrypted_user():
    user, owner = b"user", b"owner"
    file_id = hashlib.md5(b"c-onversor-sample").digest()
    p = -4
    o = rc4(hashlib.md5((owner + PAD)[:32]).digest()[:5], (user + PAD)[:32])
    key = hashlib.md5((user + PAD)[:32] + o + struct.pack("<i", p) + file_id).digest()[:5]
    u = rc4(key, PAD)
    pages = []
    for n in (1, 2):
        pages.append((text_page_content("Protegido %d" % n, ["Precisa de senha para abrir."]), ""))
    pdf, cat = build_text_doc(pages)

    def enc(oid, body):
        idx = body.find(b"stream\n")
        if idx < 0:
            return body
        start = idx + len(b"stream\n")
        end = body.rindex(b"\nendstream")
        okey = hashlib.md5(key + struct.pack("<I", oid)[:3] + b"\x00\x00").digest()[:10]
        return body[:start] + rc4(okey, body[start:end]) + body[end:]

    enc_id = pdf.add("<< /Filter /Standard /V 1 /R 2 /O <%s> /U <%s> /P %d >>" % (o.hex(), u.hex(), p))
    trailer = "/Encrypt %d 0 R /ID [<%s> <%s>]" % (enc_id, file_id.hex(), file_id.hex())
    return pdf.render(cat, trailer, obj_filter=lambda oid, b: b if oid == enc_id else enc(oid, b))


def main():
    os.makedirs(OUT, exist_ok=True)
    files = {
        "text-3p.pdf": text_3p(),
        "rotated.pdf": rotated(),
        "cropbox.pdf": cropbox(),
        "landscape-mixed.pdf": landscape_mixed(),
        "encrypted-user.pdf": encrypted_user(),
    }
    try:
        files["scan-ptbr.pdf"] = scan_ptbr()
    except Exception as e:  # Pillow or the font missing: keep the other samples
        print("scan-ptbr.pdf skipped: %s" % e)
    files["broken.pdf"] = files["text-3p.pdf"][: int(len(files["text-3p.pdf"]) * 0.6)]
    for name, data in files.items():
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(data)
        print("%-22s %7d bytes" % (name, len(data)))


if __name__ == "__main__":
    main()
