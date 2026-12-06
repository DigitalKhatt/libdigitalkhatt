"""Export two real Mushaf pages and check paint, geometry, and Unicode text."""
import argparse
import json
import math
from pathlib import Path
import re
import subprocess
import tempfile
import zlib


def pdf_objects(data):
    xref = int(re.search(rb"startxref\s+(\d+)\s+%%EOF", data[-128:])[1])
    offsets = sorted(int(offset) for offset in
                     re.findall(rb"(?m)^(\d{10}) \d{5} n\s*$", data[xref:]))
    return {int(re.match(rb"\d+", data[start:end])[0]): data[start:end]
            for start, end in zip(offsets, offsets[1:] + [xref])}


def contents(objects, number):
    header, _, stream = objects[number].partition(b"stream\n")
    if not stream:
        header, _, stream = objects[number].partition(b"stream\r\n")
    length = re.search(rb"/Length\s+(\d+)(\s+0\s+R)?", header)
    size = int(length[1])
    if length[2]:
        size = int(re.search(rb"obj\s+(\d+)", objects[size])[1])
    stream = stream[:size]
    return zlib.decompress(stream) if b"/FlateDecode" in header else stream


def unicode_map(objects, number):
    font = objects[number]
    reference = re.search(rb"/ToUnicode\s+(\d+) 0 R", font)
    if not reference:
        return {}
    cmap = contents(objects, int(reference[1]))
    return {code.upper(): bytes.fromhex(value.decode()).decode("utf-16-be")
            for block in re.findall(rb"beginbfchar(.*?)endbfchar", cmap, re.S)
            for code, value in re.findall(rb"<([0-9a-fA-F]{2})>\s*<([0-9a-fA-F]+)>", block)}


def check_pdf(pdf, pages):
    objects = pdf_objects(pdf.read_bytes())
    page_objects = [obj for obj in objects.values() if re.search(rb"/Type /Page\s", obj)]
    assert len(page_objects) == len(pages) == 2
    assert any(b"/Subtype /Type3" in obj for obj in objects.values()), "Missing Type 3 artwork"
    assert any(b"/First " in obj and b"/Type /Outlines" in obj for obj in objects.values())
    assert any("\u06dd\u0661" in line for page in pages for line in page), "Fixture lacks an ayah number"

    for page, expected in zip(page_objects, pages):
        box = [float(v) for v in re.search(rb"/MediaBox\s*\[([^]]+)\]", page)[1].split()]
        width = 90.2 * 72 / 25.4
        assert box[:2] == [0, 0]
        assert math.isclose(box[2], width, abs_tol=0.00001)
        assert math.isclose(box[3], width * 27400 / 17000, abs_tol=0.00001)
        font_ids = re.findall(rb"/(FN\d+) (\d+) 0 R", page)
        maps = {name: unicode_map(objects, int(number)) for name, number in font_ids}
        stream = contents(objects, int(re.search(rb"/Contents\s+(\d+) 0 R", page)[1]))
        assert b" Do" in stream, "Missing the surah frame"
        assert len(re.findall(rb" Td <[0-9A-F]{2}> Tj", stream)) > 100, "Missing Type 3 body text"
        assert any(float(v) != 0 for color in
                   re.findall(rb"([\d.]+) ([\d.]+) ([\d.]+) rg", stream)
                   for v in color), "Missing Tajweed colors"
        text = []
        for section in stream.split(b"Q\n"):
            runs = re.findall(rb"BT /(FN\d+) 10 Tf 3 Tr [^\n]+? ([-\d.]+) [-\d.]+ Tm <([A-F0-9]{2})> Tj", section)
            if runs:
                runs.sort(key=lambda run: float(run[1]), reverse=True)
                text.append("".join(maps[font][code] for font, _, code in runs))
        assert text == expected, "PDF Unicode mappings differ from the shaped source"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mushaf", required=True, type=Path)
    parser.add_argument("--font", required=True, type=Path)
    parser.add_argument("--swift")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="dk-mushaf-pdf-") as directory:
        root = Path(directory)
        pdf = root / "mushaf.pdf"
        layout = root / "mushaf.bin"
        subprocess.run([
            args.mushaf, "--font", args.font, "--layout", "qpc_v1_layout",
            "--justifier", "decl-policy", "--style", "adaptive-margins",
            "--shrink-policy", "standard", "--tajweed", "--no-force",
            "--no-report", "--no-notice", "--page-width", "17000",
            "--pages", "1-2", "--layout-binary", layout, "--output", pdf,
        ], check=True)
        metadata = layout.with_suffix(".bin.json")
        pages = json.loads(metadata.read_text(encoding="utf-8"))["pages"]
        assert any("\u034f" in line for page in pages for line in page), "Fixture lacks a CGJ"
        check_pdf(pdf, pages)
        if args.swift:
            subprocess.run([args.swift, "-module-cache-path", root / "swift-cache",
                            Path(__file__).with_name("mushaf_pdf_pdfkit.swift"),
                            pdf, metadata], check=True)


if __name__ == "__main__":
    main()
