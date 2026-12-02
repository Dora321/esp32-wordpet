"""Verify the SimSun pixels and exercise the WPK1 format in a C++17 host test."""

import binascii
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import ImageFont

from gen_gb2312_font import FONT_HEADER, FONT_PATH, OUT_DIR, CJK_FIRST, CJK_LAST, collect_glyphs, render_glyph
from gen_ipa import append_ipa


def array_values(header, name):
    array = re.search(rf"\b{name}\[[^\]]+\] PROGMEM = \{{(.*?)\}};", header, re.S)
    assert array, f"Missing {name} array"
    return [int(value, 16) for value in re.findall(r"0x[0-9A-Fa-f]+", array[1])]


def glyph_codepoints(header):
    bitmap = array_values(header, "CN_FONT_CJK_BITS")
    rank = array_values(header, "CN_FONT_CJK_RANK")
    punct = array_values(header, "CN_FONT_PUNCT_CPS")
    assert len(bitmap) == 2613 and len(rank) == 82 and len(punct) == 21
    count = sum(cp < CJK_FIRST for cp in punct)
    for block, value in enumerate(rank):
        assert count == value, f"Bad rank at block {block}"
        count += sum(byte.bit_count() for byte in bitmap[block * 32:(block + 1) * 32])
    hanzi = [cp for cp in range(CJK_FIRST, CJK_LAST + 1)
             if bitmap[(cp - CJK_FIRST) // 8] & (1 << ((cp - CJK_FIRST) % 8))]
    assert len(hanzi) + len(punct) == 6784
    return sorted(hanzi + punct)


def verify_font(reference_path):
    header = FONT_HEADER.read_text(encoding="ascii")
    chars = collect_glyphs()
    codepoints = glyph_codepoints(header)
    payload = bytes(array_values(header, "CN_FONT_BITS"))
    assert codepoints == [ord(ch) for ch in chars], "Glyph index differs from source coverage"
    assert len(payload) == len(chars) * 18, "Packing is not 18 bytes per glyph"

    font = ImageFont.truetype(str(FONT_PATH), 12)
    with reference_path.open("wb") as reference:
        for i, ch in enumerate(chars):
            # Compare the complete row-major bitstream to the Pillow pixels.
            image = render_glyph(ch, font)
            expected = "".join(str(image.getpixel((x, y))) for y in range(12) for x in range(12))
            packed = int.from_bytes(payload[i * 18:(i + 1) * 18], "big")
            assert f"{packed:0144b}" == expected, f"Unpacked pixels differ for U+{ord(ch):04X}"
            rows = [int(expected[start:start + 12], 2) for start in range(0, 144, 12)]
            reference.write(struct.pack("<13H", ord(ch), *rows))
    old_header = subprocess.check_output(
        ["git", "show", "292dcd8:WordPet/cn_font12.h"], cwd=OUT_DIR
    ).decode("ascii")
    assert codepoints == array_values(old_header, "CN_FONT_CPS")
    assert payload == bytes(array_values(old_header, "CN_FONT_BITS"))
    print(f"SimSun: {len(chars):,} glyphs match Pillow and the v3.6 firmware pixel for pixel.",
          flush=True)


def make_pack(count):
    offsets = bytearray()
    records = bytearray()
    for i in range(count):
        offsets.extend(struct.pack("<I", len(records)))
        if i == 0:
            distractors = (0xFFFF, 2, 900 if count == 4 else 0xFFFE)
        elif i == 1:
            distractors = (3, 3, 1)
        else:
            distractors = tuple((i + step) % count for step in range(1, 4))
        records.extend(struct.pack("<BB3s3H", i % 5, 1, b"xyz", *distractors))
        for value in (f"word{i:04d}", "n.", "中文", "词义；示例🙂"):
            records.extend(value.encode("utf-8") + b"\0")
    payload = offsets + records
    title = "自定义词包".encode("utf-8")
    header = struct.pack("<4sH24sIH", b"WPK1", count, title, binascii.crc32(payload), 0)
    return bytearray(header + payload)


def write_pack_fixtures(directory):
    small = make_pack(4)
    (directory / "4.wpk").write_bytes(small)
    (directory / "4-ipa.wpk").write_bytes(append_ipa(small, ("wɜrk", "", "ə", "θ")))
    (directory / "1000.wpk").write_bytes(make_pack(1000))

    # Recompute CRCs after the mutations so they exercise structural validation.
    records_start = 36 + 4 * 4
    cases = {
        "magic": (0, b"X"),
        "small-count": (4, struct.pack("<H", 3)),
        "large-count": (4, struct.pack("<H", 1001)),
        "name-terminator": (6, b"x" * 24),
        "flags": (34, b"\2"),
        "first-offset": (36, struct.pack("<I", 1)),
        "duplicate-offset": (40, struct.pack("<I", 0)),
        "offset-range": (40, struct.pack("<I", 0xFFFFFFFF)),
        "pos-id": (records_start, b"\5"),
        "blank-pos": (records_start + 1, b"\x08"),
        "blank-letter": (records_start + 2, b"Z"),
        "utf8": (records_start + 11, b"\xC0"),
        "string-terminator": (len(small) - 1, b"x"),
    }
    for name, (offset, value) in cases.items():
        bad = small.copy()
        bad[offset:offset + len(value)] = value
        struct.pack_into("<I", bad, 30, binascii.crc32(bad[36:]))
        (directory / f"{name}.wpk").write_bytes(bad)

    bad_crc = small.copy()
    bad_crc[30] ^= 1
    (directory / "crc.wpk").write_bytes(bad_crc)
    return [f"{name}.wpk" for name in (*cases, "crc")]


HOST_TEST = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include "cn_font12.h"
#include "vocab_pack.h"
#include "storage_v2.h"

static_assert(WP_CN_FONT_PACKED == 1);
static_assert(sizeof(CN_FONT_PUNCT_CPS) == 42);
static_assert(sizeof(CN_FONT_BITS) == CN_FONT_COUNT * 18u);
static_assert(sizeof(CN_FONT_CJK_BITS) + sizeof(CN_FONT_CJK_RANK) == 2777);
static_assert(sizeof(VocabPackManager) < 128);

std::vector<uint8_t> readFile(const char* path) {
  std::ifstream file(path, std::ios::binary);
  assert(file);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

uint16_t getLe16(const uint8_t* bytes) {
  return bytes[0] | (static_cast<uint16_t>(bytes[1]) << 8);
}

void checkFont() {
  const auto expected = readFile("glyphs.dat");
  assert(expected.size() == CN_FONT_COUNT * 26u);
  uint16_t rows[12];
  size_t offset = 0;
  for (uint32_t cp = 0; cp <= 0xFFFF; ++cp) {
    const bool exists = offset < expected.size() && getLe16(&expected[offset]) == cp;
    assert(cnFontFind(static_cast<uint16_t>(cp), rows) == exists);
    if (!exists) continue;
    offset += 2;
    for (uint16_t row : rows) {
      assert(row == getLe16(&expected[offset]));
      offset += 2;
    }
  }
  assert(offset == expected.size());
  std::printf("C++17 font: all %u glyphs and absent BMP code points verified.\n", CN_FONT_COUNT);
}

uint32_t checkBuiltIn(VocabProvider& provider) {
  provider.useBuiltIn();
  assert(!provider.activeCustom && provider.activePackId == 0 && provider.wordCount == 600);
  assert(std::strcmp(provider.packName, "内置600词") == 0);
  uint32_t legacyCrc = 0x12345678u;
  VocabView word{};
  for (uint16_t i = 0; i < provider.wordCount; ++i) {
    const VocabWord& expected = VOCAB_LIST[i];
    assert(provider.getWord(i, word));
    assert(std::strcmp(word.en, expected.en) == 0 && word.posId == expected.posId);
    assert(std::strcmp(word.pos, VOCAB_POS_LABELS[expected.posId]) == 0);
    assert(std::strcmp(word.cnShort, expected.cnShort) == 0);
    assert(std::strcmp(word.cnFull, expected.cnFull) == 0);
    assert(std::memcmp(word.distractors, expected.distractors, sizeof(word.distractors)) == 0);
    assert(word.blankPos == expected.blankPos);
    assert(std::memcmp(word.blankWrong, expected.blankWrong, sizeof(word.blankWrong)) == 0);
    legacyCrc ^= wpCrc32(reinterpret_cast<const uint8_t*>(expected.en), std::strlen(expected.en));
    legacyCrc = (legacyCrc << 5) | (legacyCrc >> 27);
    legacyCrc ^= wpCrc32(reinterpret_cast<const uint8_t*>(expected.cnShort),
                        std::strlen(expected.cnShort)) ^ expected.posId;
  }
  assert(!provider.getWord(600, word));
  assert(provider.packCrc == legacyCrc && legacyCrc == 0x8CD080DBu);
  return legacyCrc;
}

void checkPack(VocabProvider& provider, const std::vector<uint8_t>& pack, uint16_t count, uint8_t id) {
  assert(provider.loadFromBuffer(pack.data(), pack.size(), id));
  assert(provider.activeCustom && provider.activePackId == id && provider.wordCount == count);
  assert(std::strcmp(provider.packName, "自定义词包") == 0);
  assert(provider.packCrc == wpCrc32(pack.data() + 36, pack.size() - 36));
  VocabView word{};
  // Traverse backward to exercise indexed reads independently of record order.
  for (uint16_t i = count; i > 0;) {
    --i;
    assert(provider.getWord(i, word));
    char en[20];
    std::snprintf(en, sizeof(en), "word%04u", static_cast<unsigned>(i));
    assert(std::strcmp(word.en, en) == 0);
    assert(word.posId == i % 5 && word.blankPos == 1);
    assert(std::strcmp(word.pos, "n.") == 0 && std::memcmp(word.blankWrong, "xyz", 3) == 0);
    assert(std::strcmp(word.cnShort, "中文") == 0);
    assert(std::strcmp(word.cnFull, "词义；示例\U0001F642") == 0);
    const auto* options = word.distractors;
    for (int j = 0; j < 3; ++j) {
      assert(options[j] < count && options[j] != i);
      for (int k = 0; k < j; ++k) assert(options[k] != options[j]);
      if (i >= 2) assert(options[j] == (i + j + 1) % count);
    }
  }
  assert(provider.getWord(0, word));
  assert(word.distractors[0] == 1 && word.distractors[1] == 2 && word.distractors[2] == 3);
  assert(provider.getWord(1, word) && word.distractors[0] == 3);
  assert(!provider.getWord(count, word));
  assert(std::strcmp(word.en, "word0001") == 0);
}

int main(int argc, char** argv) {
  checkFont();
  VocabProvider provider;
  VocabView word{};
  assert(provider.getWord(0, word));
  const uint32_t builtInCrc = checkBuiltIn(provider);
  const auto large = readFile("1000.wpk");
  const auto small = readFile("4.wpk");
  checkPack(provider, large, 1000, 3);
  checkPack(provider, small, 4, 1);

  const uint32_t smallCrc = provider.packCrc;
  const auto withIpa = readFile("4-ipa.wpk");
  assert(provider.loadFromBuffer(withIpa.data(), withIpa.size(), 1));
  assert(provider.packCrc == smallCrc && provider.getWord(0, word) && std::strcmp(word.ipa, "wɜrk") == 0);
  assert(provider.getWord(1, word) && !word.ipa[0]);
  for (int i = 1; i < argc; ++i) {
    const auto invalid = readFile(argv[i]);
    if (provider.loadFromBuffer(invalid.data(), invalid.size(), 2)) {
      std::fprintf(stderr, "Invalid pack accepted: %s\n", argv[i]);
      return 1;
    }
  }
  assert(!provider.loadFromBuffer(nullptr, small.size(), 2));
  assert(!provider.loadFromBuffer(small.data(), small.size(), 0));
  assert(!provider.loadFromBuffer(small.data(), small.size(), 11));
  for (size_t len = 0; len < small.size(); ++len) {
    assert(!provider.loadFromBuffer(small.data(), len, 2));
  }
  assert(provider.activeCustom && provider.activePackId == 1 && provider.wordCount == 4);
  assert(provider.packCrc == smallCrc && provider.getWord(3, word));
  assert(std::strcmp(word.en, "word0003") == 0);
  assert(provider.loadFromBuffer(small.data(), small.size(), 10) && provider.activePackId == 10);
  assert(checkBuiltIn(provider) == builtInCrc);
  std::printf("C++17 WPK1: all 600 built-in words, 4- and 1,000-word packs, and %d malformed "
              "fixtures verified.\n", argc - 1);
}
"""


def main():
    compiler = shutil.which("g++") or shutil.which("clang++")
    assert compiler, "Install g++ or clang++ and make it available on PATH"
    with tempfile.TemporaryDirectory(prefix="wordpet-gb2312-") as temporary:
        directory = Path(temporary)
        verify_font(directory / "glyphs.dat")
        invalid_fixtures = write_pack_fixtures(directory)
        source = directory / "verify.cpp"
        executable = directory / "verify.exe"
        source.write_text(HOST_TEST, encoding="utf-8")
        subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                        "-I", str(OUT_DIR), str(source), "-o", str(executable)], check=True)
        subprocess.run([str(executable), *invalid_fixtures], cwd=directory, check=True)


if __name__ == "__main__":
    try:
        main()
    except (AssertionError, OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Verification failed: {error}")
