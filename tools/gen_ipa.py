"""Build bare US IPA from ipa-dict (en_US) and Qwerty Learner usphone."""

import json
import re
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CACHE_DIR = ROOT / "build" / "dict_cache"
SHARED_CACHE = Path.home() / ".t3" / "projects" / "esp32" / "build" / "dict_cache"
MAX_BYTES = 27
FONT = ROOT / "WordPet" / "ipa_font5x7.h"
IPA_GLYPHS = frozenset(chr(int(cp, 16)) for cp in re.findall(
    r"\{0x([A-F0-9]{4}), \{", FONT.read_text(encoding="utf-8")))
SUPPORTED = IPA_GLYPHS | (frozenset(map(chr, range(32, 127))) - {"/"})
TRANSLATE = str.maketrans({"ɫ": "l", "ɹ": "r", "ɡ": "g", "ʼ": "ˈ", "'": "ˈ", ":": "ː",
                          "ɐ": "ə", "ɾ": "t", "ɨ": "ɪ", "ᵻ": "ɪ", "ɘ": "ə", "ɵ": "ə"})
PREFIXES = {"anti": "ænti", "dis": "dɪs", "im": "ɪm", "inter": "ɪntər", "micro": "maɪkroʊ",
            "mis": "mɪs", "multi": "mʌlti", "non": "nɑn", "over": "oʊvər", "pre": "pri",
            "re": "ri", "semi": "sɛmi", "sub": "sʌb", "super": "supər", "un": "ʌn", "under": "ʌndər"}
SUFFIXES = {"ability": "əbɪləti", "ably": "əbli", "er": "ər", "fully": "fəli", "less": "ləs",
            "lessly": "ləsli", "like": "laɪk", "ly": "li", "ness": "nəs", "ward": "wərd",
            "wise": "waɪz"}
# Reviewed splits for shelf compounds missing from both dictionaries. A generic
# dictionary split would also misread words such as aviate as avi + ate.
COMPOUNDS = {split.replace("+", ""): split.split("+") for split in """
ground+sheet tooth+ache motor+way work+piece trades+man bed+clothes head+teacher
post+box bean+curd wind+breaker work+mate green+grocer stomach+ache sales+girl
trolley+bus side+way sun+burnt mega+city ultra+clean time+scale stone+mason
peep+show hotel+keeper clay+ware water+craft out+wash chap+book sea+bird
above+ground stone+work iron+work mud+flats fault+finding now+casting out+work
prize+fight broad+leaf glass+work mid+latitude salmon+berry ash+can mud+stone
basket+work hundred+fold pin+head flower+bed oyster+catcher water+side tele+visual
land+ownership kin+folk hammer+head wood+block bill+fish blue+fin drip+stone
date+base drop+stone keel+boat pick+axe cabinet+maker tie+back toll+gate red+wing
stew+pot oil+skin water+power wire+photo tap+root vari+colored wood+carving
sun+baked sun+burst fore+leg wood+cut clock+maker bed+cover counter+current
wood+cutting photo+sphere bath+house life+way thousand+fold field+stone
land+slip mid+ocean tool+making fog+horn mega+fossil main+sheet air+stream
out+building inch+worm gas+lit snow+drift road+bed train+load tin+plate
perma+frost stick+pin fly+speck paleo+ecologist tavern+keeper horse+fly
cross+breed labor+saving out+crop rail+head plain+spoken tape+worm paleo+lithic
sea+floor radio+carbon stream+bed leaf+cutter photo+flash fore+shorten
drain+pipe counter+example
""".split()}


def cache_path(name):
    local = CACHE_DIR / name
    shared = SHARED_CACHE / name
    return shared if not local.is_file() and shared.is_file() else local


def normalize(value):
    first = re.split(r"[,;，；]", value, maxsplit=1)[0].strip().strip("/[]").strip()
    ipa = "".join(ch for ch in first.translate(TRANSLATE) if ch in SUPPORTED)
    return " ".join(ipa.split())


def fits(ipa):
    return bool(ipa) and len(ipa.encode("utf-8")) <= MAX_BYTES


class UsDictionary:
    def __init__(self):
        self.primary = {}
        self.secondary = {}
        with cache_path("ipa_en_US.txt").open(encoding="utf-8") as source:
            for line in source:
                word, ipa = line.rstrip("\n").split("\t", 1)
                self.primary.setdefault(word.lower(), normalize(ipa))
        files = {p.name for directory in (CACHE_DIR, SHARED_CACHE) for p in directory.glob("*.json")}
        for name in sorted(files):
            if not name.startswith(("ql_", "PEPXiaoXue", "IELTS", "itVocabulary")):
                continue
            for row in json.loads(cache_path(name).read_text(encoding="utf-8")):
                ipa = normalize(row.get("usphone") or "")
                if row.get("name") and fits(ipa):
                    self.secondary.setdefault(row["name"].lower(), ipa)

    def exact(self, key):
        ipa = self.primary.get(key, "")
        return ipa if fits(ipa) else self.secondary.get(key, "")

    def inflected(self, word):
        for ending in ("'s", "ies", "ied", "es", "ed", "ing", "s"):
            if not word.endswith(ending):
                continue
            root = word[:-len(ending)]
            if len(root) < 2:
                continue
            if ending in ("ies", "ied"):
                candidates = (root + "y",)
            elif ending in ("ed", "ing"):
                candidates = (root, root + "e", root[:-1] if root[-1] == root[-2] else root)
            else:
                candidates = (root,)
            for candidate in candidates:
                ipa = self.exact(candidate)
                if not ipa:
                    continue
                if ending in ("ed", "ied"):
                    suffix = "ɪd" if ipa[-1] in "td" else "t" if ipa[-1] in "pkfθsʃ" else "d"
                elif ending == "ing":
                    suffix = "ɪŋ"
                else:
                    suffix = "ɪz" if ipa[-1] in "szʃʒ" else "s" if ipa[-1] in "ptkfθ" else "z"
                if fits(ipa + suffix):
                    return ipa + suffix
        return ""

    def lookup(self, word):
        word = word.lower().replace("’", "'").strip()
        ipa = self.exact(word)
        if ipa:
            return ipa
        parts = COMPOUNDS.get(word) or re.split(r"[-\s]+", word)
        if len(parts) == 1:
            return self.inflected(word) or self.derived(word)
        phones = [self.exact(part) or self.inflected(part) for part in parts]
        if all(phones):
            if word in COMPOUNDS:
                phones[1] = phones[1].replace("ˈ", "ˌ")
                return "".join(phones)
            for separator in (" ", ""):
                ipa = separator.join(phones)
                if fits(ipa):
                    return ipa
        return ""

    def derived(self, word):
        # Reuse an attested US reading for regional spelling variants.
        for british, american in (("our", "or"), ("ise", "ize"), ("isation", "ization"),
                                  ("ising", "izing"), ("iser", "izer"), ("ised", "ized"),
                                  ("yse", "yze"), ("ence", "ense"), ("ogue", "og"),
                                  ("mme", "m"), ("ll", "l")):
            if british in word:
                ipa = self.exact(word.replace(british, american))
                if ipa:
                    return ipa
        for suffix, phone in SUFFIXES.items():
            if word.endswith(suffix):
                root = word[:-len(suffix)]
                ipa = self.exact(root)
                if not ipa and root.endswith("i"):
                    ipa = self.exact(root[:-1] + "y")
                if ipa and fits(ipa + phone):
                    return ipa + phone
        for prefix, phone in PREFIXES.items():
            if word.startswith(prefix):
                root = word[len(prefix):]
                ipa = self.exact(root) or self.inflected(root)
                if len(root) >= 4 and ipa and fits(phone + ipa):
                    return phone + ipa
        return ""


def append_ipa(pack, phones):
    count, = struct.unpack_from("<H", pack, 4)
    assert len(phones) == count and pack[:4] == b"WPK1" and pack[34:36] == b"\0\0"
    if not any(phones):
        return pack
    offsets = [0]
    strings = bytearray()
    for ipa in phones:
        assert not ipa or (fits(ipa) and set(ipa) <= SUPPORTED)
        strings.extend(ipa.encode("utf-8"))
        offsets.append(len(strings))
    extension = b"IPA1" + struct.pack(f"<{len(offsets)}H", *offsets) + strings
    footer = struct.pack("<II4s", len(pack), zlib.crc32(extension), b"IPA1")
    result = pack[:34] + b"\x01\x00" + pack[36:] + extension + footer
    assert len(result) <= 131072, "Pack exceeds companion upload limit"
    return result


def main():
    firmware = ROOT / "WordPet"
    source = (firmware / "vocab_data.h").read_text(encoding="utf-8")
    words = re.findall(r'^  \{"([^"]+)",', source, re.M)
    assert len(words) == int(re.search(r"VOCAB_COUNT = (\d+)", source)[1])
    dictionary = UsDictionary()
    phones = [dictionary.lookup(word) for word in words]
    missing = [word for word, ipa in zip(words, phones) if not ipa]
    assert not missing, missing
    offsets = [0]
    for ipa in phones:
        offsets.append(offsets[-1] + len(ipa.encode("utf-8")))
    assert offsets[-1] <= 0xFFFF
    lines = [
        "// Generated by tools/gen_ipa.py from ipa-dict en_US and Qwerty Learner.",
        "#pragma once", "", "#include <stdint.h>", '#include "vocab_data.h"',
        "#ifdef ARDUINO", "#include <pgmspace.h>", "#endif", "",
        "static const char BUILTIN_IPA_POOL[]", "#ifdef ARDUINO", "    PROGMEM", "#endif", "    =",
    ]
    lines.extend(f'  {json.dumps(ipa, ensure_ascii=False)}' for ipa in phones)
    lines.extend([";", "", "static const uint16_t BUILTIN_IPA_OFF[VOCAB_COUNT + 1]",
                  "#ifdef ARDUINO", "    PROGMEM", "#endif", "    = {"])
    lines.extend("  " + ", ".join(map(str, offsets[i:i + 16])) + "," for i in range(0, len(offsets), 16))
    lines.extend(["};", ""])
    (firmware / "vocab_ipa.h").write_text("\n".join(lines), encoding="utf-8")
    print(f"Built-in US IPA: {len(phones)}/{len(words)}, {offsets[-1]} pool bytes")


if __name__ == "__main__":
    main()
