"""Regenerates the small PDF inputs of winrt_tests.c (run from the repo root).

  python native/tests/data/make_data.py [path-to-c-onversor-cli.exe]

Needs Pillow and pypdf. The CLI (our own PDF writer) wraps the PNGs into PDFs; pypdf builds the
rotated/cropped and the password-protected documents.
"""
import os
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont
from pypdf import PdfWriter
from pypdf.generic import DecodedStreamObject, NameObject, ArrayObject, FloatObject, NumberObject

HERE = os.path.dirname(os.path.abspath(__file__))
CLI = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "..", "build", "release", "c-onversor-cli.exe")


def cli_pdf(pngs, out):
    d = os.path.dirname(out)
    subprocess.run([CLI, "convert", "--to", "pdf", "--combine", "--out", d, "--conflict", "overwrite", "--options", '{"pdf":{"pageSize":"image","marginMm":0}}', *pngs], check=True)
    stem = os.path.splitext(os.path.basename(pngs[0]))[0]
    produced = os.path.join(d, stem + " (combinado).pdf")
    if not os.path.exists(produced):          # a single input keeps its own name
        produced = os.path.join(d, stem + ".pdf")
    os.replace(produced, out)


def main():
    tmp = tempfile.mkdtemp()
    pngs = []
    for i, (w, h) in enumerate([(600, 800), (800, 600), (500, 500)]):
        im = Image.new("RGB", (w, h), "white")
        ImageDraw.Draw(im).rectangle([50, 50, 150, 150], fill="black")   # dark block near the top-left
        p = os.path.join(tmp, f"p{i + 1}.png")
        im.save(p)
        pngs.append(p)
    cli_pdf(pngs, os.path.join(HERE, "three_pages.pdf"))

    im = Image.new("RGB", (1700, 260), "white")
    font = ImageFont.truetype(r"C:\Windows\Fonts\arial.ttf", 64)
    ImageDraw.Draw(im).text((40, 80), "Relatório de inspeção — ação concluída em 30/11/2026", fill="black", font=font)
    p = os.path.join(tmp, "ocr.png")
    im.save(p, dpi=(200, 200))
    cli_pdf([p], os.path.join(HERE, "ocr_pt.pdf"))

    # rotated + cropped: MediaBox 600x400, CropBox 400x300 at (100,50), /Rotate 90 -> displayed 300x400
    w = PdfWriter()
    pg = w.add_blank_page(600, 400)
    pg[NameObject("/CropBox")] = ArrayObject([FloatObject(v) for v in (100, 50, 500, 350)])
    pg[NameObject("/Rotate")] = NumberObject(90)
    cs = DecodedStreamObject()
    cs.set_data(b"0 g 100 50 100 50 re f")   # lower-left corner of the CropBox -> top-left of the rotated page
    pg[NameObject("/Contents")] = w._add_object(cs)
    with open(os.path.join(HERE, "rotcrop.pdf"), "wb") as f:
        w.write(f)

    w = PdfWriter()
    w.add_blank_page(200, 200)
    w.encrypt(user_password="secret", owner_password="owner", algorithm="RC4-128")
    with open(os.path.join(HERE, "locked.pdf"), "wb") as f:
        w.write(f)


if __name__ == "__main__":
    main()
