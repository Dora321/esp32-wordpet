# -*- coding: utf-8 -*-
"""
Build WordPet's full-scale, Baicizhan/Bubeidanci-inspired exam vocabulary bookshelf
(20,000+ words across 9 exam/theme series, 800-1000 words per A-Z balanced WPK1 volume).

Sources (open-source GitHub Chinese-English exam dictionaries):
  - KyleBing/english-vocabulary (Junior/Senior/CET4/CET6/KaoYan/TOEFL)
  - RealKai42/qwerty-learner    (PEP Primary 3-6, IELTS, IT/Coder vocabulary)

Validates 100% of glyphs against WordPet/cn_font12.h and validates every generated
.wpk binary through WordPet/vocab_pack.h (C++17 host validator).
"""
import argparse
import json
import os
import random
import re
import struct
import subprocess
import tempfile
import urllib.parse
import urllib.request
import zlib
from pathlib import Path

from gen_ipa import UsDictionary, append_ipa, cache_path
from verify_gb2312 import glyph_codepoints

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BOOKS_DIR = os.path.join(ROOT, "docs", "books")
CACHE_DIR = os.path.join(ROOT, "build", "dict_cache")
os.makedirs(BOOKS_DIR, exist_ok=True)
os.makedirs(CACHE_DIR, exist_ok=True)

POS_ID_MAP = {
    "n.": 0,
    "v.": 1,
    "adj.": 2,
    "adv.": 3,
    "prep.": 4,
}

CONFUSABLES = {
    "a": ["e", "o", "i", "u"],
    "e": ["a", "i", "o", "u"],
    "i": ["e", "a", "y", "o"],
    "o": ["u", "a", "e", "i"],
    "u": ["o", "a", "e", "i"],
    "y": ["i", "e", "a", "u"],
    "b": ["p", "d", "v", "m"],
    "c": ["s", "k", "z", "t"],
    "d": ["t", "b", "g", "n"],
    "f": ["v", "p", "h", "t"],
    "g": ["j", "k", "d", "c"],
    "h": ["n", "r", "k", "w"],
    "j": ["g", "y", "z", "c"],
    "k": ["c", "g", "q", "t"],
    "l": ["r", "i", "t", "n"],
    "m": ["n", "w", "b", "r"],
    "n": ["m", "r", "l", "h"],
    "p": ["b", "t", "f", "d"],
    "q": ["k", "c", "g", "p"],
    "r": ["l", "n", "t", "v"],
    "s": ["c", "z", "t", "x"],
    "t": ["d", "p", "c", "s"],
    "v": ["f", "w", "b", "r"],
    "w": ["v", "u", "m", "n"],
    "x": ["s", "z", "c", "k"],
    "z": ["s", "c", "x", "j"],
}


def load_font_codepoints():
    path = os.path.join(ROOT, "WordPet", "cn_font12.h")
    with open(path, "r", encoding="utf-8") as f:
        text = f.read()
    cps = set(glyph_codepoints(text))
    print(f"Loaded {len(cps)} supported GB2312 codepoints from WordPet/cn_font12.h")
    return cps


def fetch_json(cache_name, url):
    dst = cache_path(cache_name)
    if not os.path.exists(dst):
        print(f"Fetching {cache_name} ...")
        req = urllib.request.Request(url, headers={"User-Agent": "WordPet-BookBuilder/1.0"})
        with urllib.request.urlopen(req, timeout=30) as r:
            data = r.read()
        with open(dst, "wb") as f:
            f.write(data)
    with open(dst, "r", encoding="utf-8") as f:
        return json.load(f)


def norm_pos(raw_type):
    if not raw_type:
        return None
    t = raw_type.strip().lower().rstrip(".")
    if t in ("n", "noun", "pl"):
        return "n."
    if t in ("v", "vt", "vi", "verb", "aux"):
        return "v."
    if t in ("adj", "a", "num"):
        return "adj."
    if t in ("adv", "ad"):
        return "adv."
    if t in ("prep", "conj", "pron", "art", "int", "interj"):
        return "prep."
    return None


def strip_parens(s):
    # Remove nested/flat brackets and English grammar tags
    s = re.sub(r"（[^）]*）", "", s)
    s = re.sub(r"\([^)]*\)", "", s)
    s = re.sub(r"\[[^\]]*\]", "", s)
    s = re.sub(r"【[^】]*】", "", s)
    s = re.sub(r"<[^>]*>", "", s)
    s = re.sub(r"〈[^〉]*〉", "", s)
    s = re.sub(r"〔[^〕]*〕", "", s)
    s = re.sub(r"\b(?:n|v|vt|vi|adj|adv|prep|conj|pron|pl|sb|sth|a|ad)\.", "", s, flags=re.I)
    s = re.sub(r"[A-Za-z0-9_~～…\.·/\\]+", "", s)
    return s.strip()


def clean_meanings(raw_str, font_cps):
    cleaned = strip_parens(raw_str)
    parts = re.split(r"[；;，,、。！？!?\s]+", cleaned)
    senses = []
    for p in parts:
        p = p.strip(" -—·：:\"'“”‘’")
        if not p:
            continue
        # Keep only characters supported by our GB2312 font (or ASCII)
        if not all((ord(c) < 128 or ord(c) in font_cps) for c in p):
            continue
        # Must contain at least 1 CJK character
        cjk = [c for c in p if ord(c) >= 0x4E00 and ord(c) <= 0x9FFF]
        if not cjk:
            continue
        if p not in senses:
            senses.append(p)
    if not senses:
        return None, None

    # Pick crisp cnShort <= 5 characters (prefer 2..4 chars!)
    cn_short = None
    for p in senses:
        if 1 <= len(p) <= 5 and len(p.encode("utf-8")) <= 18:
            cn_short = p
            break
    if not cn_short:
        # Take first 4-5 chars cleanly if the shortest sense is slightly long
        cand = senses[0][:5]
        if len(cand) >= 2 and len(cand.encode("utf-8")) <= 18:
            cn_short = cand
        else:
            return None, None

    # Build cnFull (<= 30 UTF-8 bytes, 1-2 senses separated by ';')
    cn_full = cn_short
    for p in senses:
        if p == cn_short:
            continue
        trial = f"{cn_full};{p}"
        if len(trial.encode("utf-8")) <= 30 and len(trial) <= 10:
            cn_full = trial
            break
    return cn_short, cn_full


def guess_pos_from_cn(cn_short, raw_trans=""):
    m = re.match(r"^\s*(n|vt|vi|v|adj|adv|prep|conj|pron|a|ad)\.", raw_trans or "", flags=re.I)
    if m:
        p = norm_pos(m.group(1))
        if p:
            return p
    if cn_short.endswith("的"):
        return "adj."
    if cn_short.endswith("地"):
        return "adv."
    return "n."


def parse_kylebing(data, font_cps, pos_lookup):
    out = []
    seen = set()
    for item in data:
        w = (item.get("word") or "").strip().lower()
        if not re.fullmatch(r"[a-z]{3,14}", w) or w in seen:
            continue
        trans_list = item.get("translations") or []
        chosen = None
        for tr in trans_list:
            pos = norm_pos(tr.get("type"))
            if not pos:
                continue
            cs, cf = clean_meanings(tr.get("translation", ""), font_cps)
            if cs and cf:
                chosen = (w, pos, cs, cf)
                break
        if chosen:
            seen.add(w)
            pos_lookup.setdefault(w, chosen[1])
            out.append(chosen)
    return out


def parse_qwerty(data, font_cps, pos_lookup):
    out = []
    seen = set()
    for item in data:
        w = (item.get("name") or "").strip().lower()
        if not re.fullmatch(r"[a-z]{3,14}", w) or w in seen:
            continue
        trans_list = item.get("trans") or []
        if not trans_list:
            continue
        raw = trans_list[0]
        # Check explicit POS prefix in trans string first, then pos_lookup, then CN heuristic
        m = re.match(r"^\s*(n|vt|vi|v|adj|adv|prep|conj|pron|a|ad)\.", raw, flags=re.I)
        pos = norm_pos(m.group(1)) if m else pos_lookup.get(w)
        cs, cf = clean_meanings("；".join(trans_list[:2]), font_cps)
        if not cs:
            continue
        if not pos:
            pos = guess_pos_from_cn(cs, raw)
        seen.add(w)
        out.append((w, pos, cs, cf))
    return out


def pick_blank(en):
    # Prefer informative vowel/tricky consonant position (1 <= pos < len)
    n = len(en)
    best_pos = 1
    best_score = -1
    for i in range(1, n):
        ch = en[i]
        score = 0
        if i > 1 and en[i] == en[i - 1]:
            score = 50
        elif ch in "aeiou" and i > 1 and en[i - 1] in "aeiou":
            score = 45
        elif ch in "csgkz":
            score = 35
        elif ch in "aeiou":
            score = 25
        else:
            score = 10
        # Slight preference for middle positions
        score -= abs(i - n // 2)
        if score > best_score:
            best_score = score
            best_pos = i
    target = en[best_pos]
    wrongs = [c for c in CONFUSABLES.get(target, ["e", "a", "i", "o"]) if c != target][:3]
    return best_pos, "".join(wrongs)


def compile_wpk(title, words):
    """
    Exact WPK1 binary format matching WordPet/vocab_pack.h:
      Header (36B): 'WPK1' + u16 count + char name[24] + u32 payloadCrc + u16 flags(0)
      Offsets:      u32 offsets[count] (relative to start of records blob)
      Records:      u8 posId + u8 blankPos + char blankWrong[3] + u16 distractors[3]
                    + en\0 + pos\0 + cnShort\0 + cnFull\0
    """
    n = len(words)
    assert 4 <= n <= 1000, f"Invalid volume word count {n} for {title}"

    # Group indices by POS for O(1) same-POS distractor scoring
    by_pos = {p: [] for p in POS_ID_MAP}
    for idx, (en, pos, cs, cf) in enumerate(words):
        by_pos[pos].append(idx)

    records = []
    offsets = []
    cur_off = 0
    for idx, (en, pos, cs, cf) in enumerate(words):
        pos_id = POS_ID_MAP[pos]
        blank_pos, blank_wrong = pick_blank(en)

        # Pick 3 best distractors: same POS preferred, distinct cnShort, close length, shared initial
        pool = by_pos[pos]
        if len(pool) < 4:
            pool = list(range(n))
        scored = []
        for oidx in pool:
            if oidx == idx:
                continue
            oen, opos, ocs, _ = words[oidx]
            if ocs == cs:
                continue
            pos_pen = 0 if opos == pos else 200
            len_diff = abs(len(oen) - len(en))
            init_bonus = 0 if oen[0] == en[0] else 4
            # Deterministic tie-breaker spread across indices
            tie = ((idx * 31 + oidx * 17) & 0xFF) * 0.01
            scored.append((pos_pen + len_diff * 5 + init_bonus + tie, oidx))
        scored.sort(key=lambda x: x[0])
        dists = [x[1] for x in scored[:3]]
        while len(dists) < 3:
            cand = (idx + len(dists) + 1) % n
            if cand != idx and cand not in dists:
                dists.append(cand)

        rec = bytearray()
        rec.append(pos_id)
        rec.append(blank_pos)
        rec.extend(blank_wrong.encode("ascii"))
        rec.extend(struct.pack("<HHH", dists[0], dists[1], dists[2]))
        rec.extend(en.encode("ascii") + b"\x00")
        rec.extend(pos.encode("ascii") + b"\x00")
        rec.extend(cs.encode("utf-8") + b"\x00")
        rec.extend(cf.encode("utf-8") + b"\x00")

        offsets.append(cur_off)
        records.append(bytes(rec))
        cur_off += len(rec)

    payload = bytearray()
    for off in offsets:
        payload.extend(struct.pack("<I", off))
    for rec in records:
        payload.extend(rec)

    payload_crc = zlib.crc32(payload) & 0xFFFFFFFF

    name_bytes = title.encode("utf-8")
    while len(name_bytes) > 23:
        title = title[:-1]
        name_bytes = title.encode("utf-8")
    name_padded = name_bytes + b"\x00" * (24 - len(name_bytes))

    header = struct.pack("<4sH24sIH", b"WPK1", n, name_padded, payload_crc, 0)
    assert len(header) == 36
    return header + bytes(payload), payload_crc


def split_into_balanced_volumes(words, target_per_vol=1000, seed=42):
    """Deduplicate (pos, cnShort) cleanly per volume & shuffle A-Z balanced."""
    rng = random.Random(seed)
    shuffled = list(words)
    rng.shuffle(shuffled)

    total = len(shuffled)
    if total <= target_per_vol:
        num_vols = 1
    else:
        num_vols = (total + target_per_vol - 1) // target_per_vol

    buckets = [[] for _ in range(num_vols)]
    used_short = [set() for _ in range(num_vols)]

    # Distribute words evenly across volumes avoiding duplicate (pos, cnShort) per volume
    for w in shuffled:
        key = (w[1], w[2])
        placed = False
        # Pick volume with smallest count that doesn't already have this (pos, cnShort)
        order = sorted(range(num_vols), key=lambda i: len(buckets[i]))
        for bi in order:
            if len(buckets[bi]) < target_per_vol and key not in used_short[bi]:
                buckets[bi].append(w)
                used_short[bi].add(key)
                placed = True
                break
        if not placed:
            # Drop only exact cnShort duplicate in same POS if all buckets already have it
            pass

    return [b for b in buckets if len(b) >= 4]


def verify_all_wpk_with_cpp(wpk_entries):
    cpp_code = r'''
#include <cassert>
#include <cstdio>
#include <fstream>
#include <vector>
#include "vocab_pack.h"

int main(int argc, char** argv) {
  int totalWords = 0;
  for (int i = 1; i < argc; ++i) {
    std::ifstream f(argv[i], std::ios::binary);
    if (!f) { std::fprintf(stderr, "Cannot open %s\n", argv[i]); return 2; }
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    VocabPackManager mgr;
    if (!mgr.loadFromBuffer(buf.data(), buf.size(), 1)) {
      std::fprintf(stderr, "FAILED loadFromBuffer: %s (%zu bytes)\n", argv[i], buf.size());
      return 3;
    }
    VocabView v{};
    for (uint16_t w = 0; w < mgr.wordCount; ++w) {
      if (!mgr.getWord(w, v)) {
        std::fprintf(stderr, "FAILED getWord(%u): %s\n", w, argv[i]);
        return 4;
      }
      assert(v.en[0] != '\0' && v.cnShort[0] != '\0');
    }
    totalWords += mgr.wordCount;
  }
  std::printf("C++17 VocabPackManager verified %d volumes (%d total words) 100%% PASS!\n", argc - 1, totalWords);
  return 0;
}
'''
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "check_books.cpp")
        exe = os.path.join(td, "check_books.exe")
        with open(src, "w", encoding="utf-8") as f:
            f.write(cpp_code)
        subprocess.run(
            ["g++", "-std=c++17", "-O2", "-I" + os.path.join(ROOT, "WordPet"), src, "-o", exe],
            check=True,
        )
        paths = [os.path.join(BOOKS_DIR, e["wpk"]) for e in wpk_entries]
        subprocess.run([exe] + paths, check=True)


def base_wpk(pack):
    if pack[34:36] == b"\0\0":
        return pack
    assert pack[34:36] == b"\1\0" and pack[-4:] == b"IPA1"
    base_size = struct.unpack_from("<I", pack, len(pack) - 12)[0]
    return pack[:34] + b"\0\0" + pack[36:base_size]


def enrich_book(pack, book, dictionary):
    count, = struct.unpack_from("<H", pack, 4)
    assert count == book["count"]
    records = 36 + 4 * count
    phones = []
    for index in range(count):
        start = records + struct.unpack_from("<I", pack, 36 + 4 * index)[0] + 11
        word = pack[start:pack.index(b"\0", start)].decode("utf-8")
        phones.append(dictionary.lookup(word))
    payload_crc, = struct.unpack_from("<I", pack, 30)
    assert payload_crc == zlib.crc32(pack[36:])
    enriched = append_ipa(pack, phones)
    covered = sum(bool(ipa) for ipa in phones)
    book.update(bytes=len(enriched), crc32=zlib.crc32(enriched), packCrc=payload_crc,
                hasIpa=bool(covered), ipaCoverage={"covered": covered, "total": count})
    return enriched


def write_library(manifest, generated):
    covered = sum(book["ipaCoverage"]["covered"] for book in manifest["books"])
    assert covered * 100 >= manifest["totalWords"] * 99, (covered, manifest["totalWords"])
    for name, pack in generated.items():
        (Path(BOOKS_DIR) / name).write_bytes(pack)
    manifest_path = Path(BOOKS_DIR) / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"US IPA: {covered}/{manifest['totalWords']} across {len(generated)} volumes.")
    verify_all_wpk_with_cpp(manifest["books"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rebuild", action="store_true",
                        help="Build WPK1 records from dictionary sources in an empty library")
    args = parser.parse_args()
    dictionary = UsDictionary()
    existing = {path.name: path.read_bytes() for path in Path(BOOKS_DIR).glob("*.wpk")}
    if existing and not args.rebuild:
        manifest = json.loads((Path(BOOKS_DIR) / "manifest.json").read_text(encoding="utf-8"))
        assert set(existing) == {book["wpk"] for book in manifest["books"]}
        generated = {book["wpk"]: enrich_book(base_wpk(existing[book["wpk"]]), book, dictionary)
                     for book in manifest["books"]}
        assert all(base_wpk(pack) == base_wpk(existing[name]) for name, pack in generated.items())
        print(f"{len(existing)} original WPK1 byte sequences and payload CRCs preserved.")
        write_library(manifest, generated)
        return
    if existing:
        parser.error("An existing library uses its published WPK1 records. Run without --rebuild.")
    font_cps = load_font_codepoints()
    pos_lookup = {}

    # 1. Fetch KyleBing authoritative Chinese-English exam dictionaries
    kb_base = "https://raw.githubusercontent.com/KyleBing/english-vocabulary/master/json/"
    kb_defs = [
        ("zhongkao", "中考核心词", "中考核心", "百词斩/不背同源 · 初中大纲全词", "中考", "1-初中-顺序.json", 101),
        ("gaokao",   "高考3500词", "高考3500", "百词斩/不背同源 · 高考核心全词", "高考", "2-高中-顺序.json", 102),
        ("cet4",     "四级CET-4",  "四级CET4", "不背同源 · 大学四级真题全词",   "四级", "3-CET4-顺序.json", 103),
        ("cet6",     "六级CET-6",  "六级CET6", "不背同源 · 大学六级核心全词",   "六级", "4-CET6-顺序.json", 104),
        ("kaoyan",   "考研核心词", "考研核心", "红宝书体量 · 考研大纲核心词",   "考研", "5-考研-顺序.json", 105),
        ("toefl",    "托福TOEFL",  "托福",     "留学核心 · 托福高频全词",       "留学", "6-托福-顺序.json", 106),
    ]

    series_data = []
    for slug, title, short_title, subtitle, tag, fname, seed in kb_defs:
        url = kb_base + urllib.parse.quote(fname)
        raw = fetch_json(f"kb_{slug}.json", url)
        words = parse_kylebing(raw, font_cps, pos_lookup)
        print(f"Parsed {slug:10s}: {len(words)} clean words")
        series_data.append((slug, title, short_title, subtitle, tag, words, seed))

    # 2. Fetch Qwerty-Learner PEP Primary 3-6, IELTS, and IT/Coder vocabulary
    ql_base = "https://raw.githubusercontent.com/RealKai42/qwerty-learner/master/public/dicts/"
    primary_raw = []
    for grade in ("3_1", "3_2", "4_1", "4_2", "5_1", "5_2", "6_1", "6_2"):
        fn = f"PEPXiaoXue{grade}_T.json"
        primary_raw.extend(fetch_json(fn, ql_base + fn))
    primary_words = parse_qwerty(primary_raw, font_cps, pos_lookup)
    print(f"Parsed {'primary':10s}: {len(primary_words)} clean words")
    series_data.insert(0, ("primary", "小学必背全词", "小学必背", "人教版 3-6 年级课标全覆盖", "小学", primary_words, 100))

    ielts_raw = fetch_json("IELTS_3_T.json", ql_base + "IELTS_3_T.json")
    ielts_words = parse_qwerty(ielts_raw, font_cps, pos_lookup)
    print(f"Parsed {'ielts':10s}: {len(ielts_words)} clean words")
    series_data.append(("ielts", "雅思IELTS", "雅思", "留学核心 · 雅思高频全词", "留学", ielts_words, 107))

    it_raw = fetch_json("itVocabulary.json", ql_base + "itVocabulary.json")
    it_words = parse_qwerty(it_raw, font_cps, pos_lookup)
    print(f"Parsed {'coder':10s}: {len(it_words)} clean words")
    series_data.append(("coder", "程序员英语", "程序员", "编程 · 硬件 · AI 实战词书", "极客", it_words, 108))

    generated = {}
    manifest = {
        "version": 1,
        "totalWords": 0,
        "totalVolumes": 0,
        "series": [],
        "books": [],
    }

    for slug, title, short_title, subtitle, tag, words, seed in series_data:
        vols = split_into_balanced_volumes(words, target_per_vol=1000, seed=seed)
        series_total = sum(len(v) for v in vols)
        manifest["series"].append({
            "id": slug,
            "title": title,
            "subtitle": subtitle,
            "tag": tag,
            "totalWords": series_total,
            "volumes": len(vols),
        })
        for vi, vol_words in enumerate(vols, 1):
            vol_id = f"{slug}_{vi}" if len(vols) > 1 else slug
            vol_title = f"{title} · 第{vi}册" if len(vols) > 1 else title
            wpk_title = f"{short_title}·第{vi}册" if len(vols) > 1 else short_title
            assert len(wpk_title.encode("utf-8")) <= 23, f"wpk_title too long: {wpk_title}"
            wpk_bytes, _ = compile_wpk(wpk_title, vol_words)
            wpk_name = f"{vol_id}.wpk"
            book = {
                "id": vol_id,
                "series": slug,
                "tag": tag,
                "title": vol_title,
                "subtitle": subtitle,
                "count": len(vol_words),
                "wpk": wpk_name,
            }
            generated[wpk_name] = enrich_book(wpk_bytes, book, dictionary)
            manifest["books"].append(book)
            manifest["totalWords"] += len(vol_words)
            manifest["totalVolumes"] += 1

    print(f"\nBuilt {manifest['totalVolumes']} volumes totaling {manifest['totalWords']} words!")
    for s in manifest["series"]:
        print(f"  [{s['tag']}] {s['title']:10s} : {s['totalWords']:5d} words ({s['volumes']} vol)")

    write_library(manifest, generated)


if __name__ == "__main__":
    main()
