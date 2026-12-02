"""Check new WordPet string literals against the glyphs bundled in the firmware."""
import argparse
import json
import re
import struct
import subprocess
import zlib
from pathlib import Path

from verify_gb2312 import glyph_codepoints
from gen_ipa import FONT, IPA_GLYPHS, MAX_BYTES, SUPPORTED
from gen_gb2312_font import IPA_HEADERS

ROOT = Path(__file__).resolve().parents[1]
TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|("(?:\\.|[^"\\\n])*")|\'(?:\\.|[^\'\\\n])*\'', re.S)
DISALLOWED = frozenset("→★☆≥")


def strings(source):
    return {m[1] for m in TOKEN.finditer(source) if m[1]}


def verify_ipa():
    firmware = ROOT / "WordPet"
    header = (firmware / "vocab_ipa.h").read_text(encoding="utf-8")
    pool, table = header.split("static const uint16_t BUILTIN_IPA_OFF", 1)
    data = "".join(json.loads(m[1]) for m in TOKEN.finditer(pool) if m[1] and m[1] != '"vocab_data.h"')
    offsets = list(map(int, re.findall(r"\d+", table.split("= {", 1)[1])))

    def check_pool(data, offsets, label):
        assert offsets[0] == 0 and offsets[-1] == len(data), label
        covered = 0
        for start, end in zip(offsets, offsets[1:]):
            assert 0 <= end - start <= MAX_BYTES, (label, start, end)
            ipa = data[start:end].decode("utf-8")
            assert set(ipa) <= SUPPORTED, (label, ipa, set(ipa) - SUPPORTED)
            covered += bool(ipa)
        return covered

    assert len(offsets) == 601 and check_pool(data.encode("utf-8"), offsets, "built-in") == 600
    rows = re.findall(r"\{0x([A-F0-9]{4}), \{([^}]+)\}", FONT.read_text(encoding="utf-8"))
    firmware_pixels = {chr(int(cp, 16)): [int(col, 0) for col in columns.split(",")] for cp, columns in rows}
    assert len(firmware_pixels) == len(IPA_GLYPHS) == 23
    docs = ROOT / "docs"
    webpage = (docs / "index.html").read_text(encoding="utf-8")
    pixel_block = webpage.split("const ipaPixels = new Map([", 1)[1].split("]);", 1)[0]
    web_pixels = dict(json.loads(row.strip().rstrip(",")) for row in pixel_block.splitlines() if row.strip())
    assert web_pixels == firmware_pixels

    books = docs / "books"
    manifest = json.loads((books / "manifest.json").read_text(encoding="utf-8"))
    covered = total = 0
    for book in manifest["books"]:
        name = book["wpk"]
        pack = (books / name).read_bytes()
        count, = struct.unpack_from("<H", pack, 4)
        base_size, ipa_crc, magic = struct.unpack_from("<II4s", pack, len(pack) - 12)
        assert pack[:4] == b"WPK1" and pack[34:36] == b"\1\0", name
        assert zlib.crc32(pack[36:base_size]) == book["packCrc"] == struct.unpack_from("<I", pack, 30)[0], name
        assert magic == pack[base_size:base_size + 4] == b"IPA1", name
        assert zlib.crc32(pack[base_size:-12]) == ipa_crc and zlib.crc32(pack) == book["crc32"], name
        offsets = struct.unpack_from(f"<{count + 1}H", pack, base_size + 4)
        strings_start = base_size + 4 + 2 * (count + 1)
        actual = check_pool(pack[strings_start:-12], offsets, name)
        assert count == book["count"] and book["ipaCoverage"] == {"covered": actual, "total": count}
        assert book["hasIpa"] and len(pack) == book["bytes"] <= 131072
        covered += actual
        total += count
    assert len(manifest["books"]) == 39 and total == manifest["totalWords"] == 34942
    assert covered * 100 >= total * 99
    print(f"PASS: 23 shared IPA glyphs, 600/600 built-in and {covered}/{total} shelf IPA entries")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", default="7e5a632", help="Git revision before the firmware changes")
    args = parser.parse_args()
    base = subprocess.check_output(
        ["git", "rev-parse", "--verify", args.base + "^{commit}"], cwd=ROOT, text=True
    ).strip()
    tracked = set(
        subprocess.check_output(["git", "ls-tree", "--name-only", "-r", base, "--", "WordPet"],
                                cwd=ROOT, text=True).splitlines()
    )
    firmware = ROOT / "WordPet"
    header = (firmware / "cn_font12.h").read_text(encoding="ascii")
    glyphs = set(map(chr, glyph_codepoints(header)))
    glyphs.update(map(chr, range(32, 127)))
    errors = []
    firmware_source = (firmware / "WordPet.ino").read_text(encoding="utf-8")
    gift_lines = re.search(r'LINES\[\] = \{(.*?)\};', firmware_source, re.S)
    assert gift_lines, "Missing pet gift lines"
    gift_text = re.findall(r'"([^"]+)"', gift_lines[1])
    assert len(gift_text) == 12
    for line in gift_text:
        assert sum(6 if char.isascii() else 12 for char in line + " 碎片+1") <= 142, line
    added = set()
    v37_firmware = set()
    paths = sorted(path for path in firmware.iterdir()
                   if path.suffix in {".ino", ".h"} and path.name not in IPA_HEADERS)
    for path in paths:
        name = path.relative_to(ROOT).as_posix()
        result = subprocess.run(["git", "show", f"292dcd8:{name}"], cwd=ROOT, capture_output=True)
        v37_firmware.update(strings(path.read_text(encoding="utf-8-sig")) -
                            strings(result.stdout.decode("utf-8-sig")))
    for path in paths:
        name = path.relative_to(ROOT).as_posix()
        before = subprocess.check_output(["git", "show", f"{base}:{name}"], cwd=ROOT) if name in tracked else b""
        current = path.read_text(encoding="utf-8-sig")
        for literal in sorted(strings(current) - strings(before.decode("utf-8-sig"))):
            # Also recognize \uXXXX / \UXXXXXXXX escapes in a mixed-language literal.
            expanded = re.sub(r"\\(?:u([0-9a-fA-F]{4})|U([0-9a-fA-F]{8}))",
                              lambda m: chr(int(m[1] or m[2], 16)), literal)
            if "??" in expanded:
                errors.append(f"{name}: {literal} (possible encoding loss)")
            if expanded.isascii():
                continue
            added.add(literal)
            if literal in v37_firmware:
                try:
                    expanded.encode("gb2312")
                except UnicodeEncodeError:
                    errors.append(f"{name}: {literal} is outside GB2312")
            missing = ((set(expanded) - glyphs) | (set(expanded) & DISALLOWED))
            if missing:
                errors.append(f"{name}: {literal} ({', '.join(f'U+{ord(ch):04X}' for ch in sorted(missing))})")
    if errors:
        raise SystemExit("\n".join(errors))
    print(f"PASS: {len(paths)} firmware files, {len(added)} new non-ASCII literals, zero missing glyphs")
    verify_ipa()


if __name__ == "__main__":
    main()
