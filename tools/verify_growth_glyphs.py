"""Check new WordPet string literals against the glyphs bundled in the firmware."""
import argparse
import re
import subprocess
from pathlib import Path

from verify_gb2312 import glyph_codepoints

ROOT = Path(__file__).resolve().parents[1]
TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|("(?:\\.|[^"\\\n])*")|\'(?:\\.|[^\'\\\n])*\'', re.S)
DISALLOWED = frozenset("→★☆≥")


def strings(source):
    return {m[1] for m in TOKEN.finditer(source) if m[1]}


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
    for path in sorted(firmware.glob("*.ino")) + sorted(firmware.glob("*.h")):
        name = path.relative_to(ROOT).as_posix()
        result = subprocess.run(["git", "show", f"292dcd8:{name}"], cwd=ROOT, capture_output=True)
        v37_firmware.update(strings(path.read_text(encoding="utf-8-sig")) -
                            strings(result.stdout.decode("utf-8-sig")))
    paths = sorted(firmware.glob("*.ino")) + sorted(firmware.glob("*.h"))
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


if __name__ == "__main__":
    main()
