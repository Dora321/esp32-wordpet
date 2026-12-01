"""Validate WordPet's generated vocabulary and 12×12 font assets."""

import re
import shutil
import string
import subprocess
import sys
from collections import Counter
from itertools import combinations
from typing import NamedTuple

# Running this checker should leave the worktree untouched.
sys.dont_write_bytecode = True
from gen_assets import (
    CONFUSABLE,
    NEAR_SYNONYMS,
    OUT_DIR,
    collect_glyphs,
    make_font_header,
)


POS_LABELS = {
    "POS_NOUN": "n.",
    "POS_VERB": "v.",
    "POS_ADJ": "adj.",
    "POS_ADV": "adv.",
    "POS_OTHER": "prep.",
}
ROW = re.compile(
    r'\s*\{"([a-z]{3,12})", (POS_\w+), "([^"]+)", "([^"]+)", "([^"]+)", '
    r"\{(\d+), (\d+), (\d+)\}, (\d+), \{'([a-z])', '([a-z])', '([a-z])'\}\},"
)
VOCAB_START = "static const VocabWord VOCAB_LIST[VOCAB_COUNT] = {\n"


class Word(NamedTuple):
    en: str
    pos_id: str
    pos: str
    short: str
    full: str
    distractors: tuple[int, int, int]
    blank_pos: int
    blank_wrong: tuple[str, str, str]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def parse_header(header):
    count = re.search(r"\bconstexpr uint16_t VOCAB_COUNT = (\d+);", header)
    require(count and int(count[1]) == 600, "VOCAB_COUNT must equal 600")
    _, start, tail = header.partition(VOCAB_START)
    rows, end, _ = tail.partition("\n};")
    require(start and end, "VOCAB_LIST initializer not found")
    words = []
    for index, line in enumerate(rows.splitlines()):
        match = ROW.fullmatch(line)
        require(match, f"Invalid VOCAB_LIST row {index}: {line!r}")
        en, pos_id, pos, short, full, d1, d2, d3, blank, c1, c2, c3 = match.groups()
        words.append(
            Word(en, pos_id, pos, short, full, (int(d1), int(d2), int(d3)),
                 int(blank), (c1, c2, c3))
        )
    require(len(words) == 600, f"Expected 600 initializers, got {len(words)}")
    return words


def verify_words(words):
    word_set = {word.en for word in words}
    require(len(word_set) == len(words), "Duplicate English words")
    letters = Counter(word.en[0] for word in words)
    for letter in string.ascii_lowercase[:23]:
        require(10 <= letters[letter] <= 45, f"{letter.upper()} has {letters[letter]} words")
    require(sum(letters[c] for c in "xyz") >= 8, "X/Y/Z together need at least eight words")
    require(all(letters[c] > 0 for c in "xyz"), "X, Y and Z must each be represented")

    pos_counts = Counter(word.pos_id for word in words)
    for pos_id in POS_LABELS:
        require(pos_counts[pos_id] >= 16, f"{pos_id} has only {pos_counts[pos_id]} words")

    glosses = []
    short_glosses = set()
    for word in words:
        require(POS_LABELS.get(word.pos_id) == word.pos, f"{word.en}: invalid POS label")
        require(re.fullmatch(r"[\u4e00-\u9fff]{1,5}", word.short),
                f"{word.en}: cnShort must contain 1–5 Han characters")
        require(re.fullmatch(r"[\u4e00-\u9fff;…]{1,8}", word.full),
                f"{word.en}: cnFull must contain 1–8 characters")
        require((word.pos_id, word.short) not in short_glosses,
                f"{word.en}: duplicate cnShort in {word.pos_id}")
        short_glosses.add((word.pos_id, word.short))
        glosses.append({word.short, *word.full.split(";")})

        blank = word.blank_pos
        require(1 <= blank < len(word.en), f"{word.en}: invalid blank position {blank}")
        actual = word.en[blank]
        require(len(set(word.blank_wrong)) == 3 and actual not in word.blank_wrong,
                f"{word.en}: repeated or correct letter in blankWrong")
        require(set(word.blank_wrong) == set(CONFUSABLE[actual]),
                f"{word.en}: wrong letters do not match the confusable set for {actual}")
        for letter in word.blank_wrong:
            other = word.en[:blank] + letter + word.en[blank + 1:]
            require(other not in word_set, f"{word.en}: spelling choice produces {other}")

    blocked = set()
    for group in NEAR_SYNONYMS:
        blocked.update(frozenset(pair) for pair in combinations(group.split(), 2))

    close = 0
    same_initial = 0
    for index, word in enumerate(words):
        options = (index, *word.distractors)
        require(len(set(options)) == 4 and all(0 <= i < len(words) for i in options),
                f"{word.en}: repeated, self, or out-of-range distractor index")
        for i in word.distractors:
            other = words[i]
            require(word.pos_id == other.pos_id, f"{word.en}/{other.en}: POS mismatch")
            close += abs(len(word.en) - len(other.en)) <= 2
            same_initial += word.en[0] == other.en[0]
        for i, j in combinations(options, 2):
            pair = (words[i].en, words[j].en)
            require(glosses[i].isdisjoint(glosses[j]), f"{word.en}: overlapping glosses {pair}")
            require(frozenset(pair) not in blocked, f"{word.en}: near synonyms {pair}")

    total = 3 * len(words)
    require(close * 10 >= total * 9, f"Only {close}/{total} distractors within two letters")
    print(f"Words: {len(words)} unique, with unique cnShort per POS and valid cnFull.")
    print("A-Z: " + " ".join(f"{c.upper()}={letters[c]}" for c in string.ascii_lowercase))
    print("POS: " + " ".join(f"{label}={pos_counts[key]}" for key, label in POS_LABELS.items()))
    print(f"Distractors: {total}/{total} same POS, {close}/{total} within two letters "
          f"({close / total:.1%}), {same_initial}/{total} share the initial ({same_initial / total:.1%}).")
    print(f"Spelling: {len(words)}/{len(words)} valid blanks with distinct confusable letters.")


def verify_cpp():
    compiler = shutil.which("g++") or shutil.which("clang++")
    require(compiler, "Install g++ or clang++ and make it available on PATH")
    source = b"""
#include <type_traits>
#include "vocab_data.h"

static_assert(std::is_same<std::underlying_type<PosId>::type, uint8_t>::value, "PosId type");
static_assert(POS_NOUN == 0 && POS_VERB == 1 && POS_ADJ == 2 && POS_ADV == 3 && POS_OTHER == 4,
              "PosId values");
static_assert(std::is_same<decltype(VOCAB_COUNT), const uint16_t>::value, "count type");
static_assert(VOCAB_COUNT == 600, "word count");
static_assert(std::is_same<decltype(VOCAB_LIST), const VocabWord[600]>::value, "list type");
static_assert(std::is_same<decltype(VocabWord::en), const char*>::value, "en type");
static_assert(std::is_same<decltype(VocabWord::posId), uint8_t>::value, "posId type");
static_assert(std::is_same<decltype(VocabWord::pos), const char*>::value, "pos type");
static_assert(std::is_same<decltype(VocabWord::cnShort), const char*>::value, "cnShort type");
static_assert(std::is_same<decltype(VocabWord::cnFull), const char*>::value, "cnFull type");
static_assert(std::is_same<decltype(VocabWord::distractors), uint16_t[3]>::value, "distractors type");
static_assert(std::is_same<decltype(VocabWord::blankPos), uint8_t>::value, "blankPos type");
static_assert(std::is_same<decltype(VocabWord::blankWrong), char[3]>::value, "blankWrong type");
"""
    subprocess.run(
        [compiler, "-std=c++11", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
         "-fsyntax-only", "-x", "c++", "-"],
        input=source, cwd=OUT_DIR, check=True,
    )
    print("C++11: vocab_data.h compiles and matches the field and enum contract.")


def main():
    vocab_header = (OUT_DIR / "vocab_data.h").read_text(encoding="utf-8")
    verify_words(parse_header(vocab_header))
    chars = collect_glyphs(vocab_header)
    font_header = (OUT_DIR / "cn_font12.h").read_text(encoding="utf-8")
    require(font_header == make_font_header(chars), "cn_font12.h is stale or has invalid glyphs")
    print(f"SimSun: {len(chars)} glyphs match the generated 12x12 bitmaps with zero clipping.")
    verify_cpp()
    print("All asset checks passed.")


if __name__ == "__main__":
    try:
        main()
    except (AssertionError, OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Verification failed: {error}")
