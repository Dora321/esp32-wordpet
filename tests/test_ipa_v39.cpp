#include <algorithm>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "storage_v2.h"
#include "vocab_pack.h"

using namespace wp_vocab_detail;

static void testGlyphs() {
  const char* text = "æðŋɑɒɔəɚɛɜɝɡɪɫɹʃʊʌʒˈˌːθ";
  const uint16_t expected[] = {0xE6, 0xF0, 0x14B, 0x251, 0x252, 0x254, 0x259, 0x25A,
                               0x25B, 0x25C, 0x25D, 0x261, 0x26A, 0x26B, 0x279, 0x283,
                               0x28A, 0x28C, 0x292, 0x2C8, 0x2CC, 0x2D0, 0x3B8};
  assert(wp_ipa::valid(text, strlen(text)));
  for (uint16_t cp : expected) {
    assert(wp_ipa::next(text) == cp);
    const auto* columns = ipaGlyphFind(cp);
    assert(columns && std::any_of(columns, columns + 5, [](auto bits) { return bits != 0; }));
  }
  assert(!*text && !ipaGlyphFind(0x260));
  assert(wp_ipa::measure("/ˈæpəl/") == 38 && wp_ipa::measure("ˌːθ", 2) == 22);
  assert(wp_ipa::measure("") == 0 && !wp_ipa::valid("\xC9", 1));
  assert(!wp_ipa::valid("ɠ", 2) && !wp_ipa::valid("/e/", 3) && !wp_ipa::valid("e\0", 2));
  for (int width = 0; width <= 160; ++width) {
    std::vector<uint16_t> drawn;
    int lastX = -1;
    wp_ipa::drawCentered(7, width, "ˈæŋklʃɑθɝːɛʌŋ", [&](int x, uint16_t cp) {
      assert(x > lastX && x >= 7 && x + wp_ipa::advance(cp) - 2 < width + 7);
      drawn.push_back(cp);
      lastX = x;
    });
    if (width < 14) assert(drawn.empty());
    else assert(drawn.size() >= 3 && drawn.front() == '/' && drawn.back() == '/' && drawn[1] == 0x2C8);
  }
}

static void testBuiltIn() {
  VocabPackManager manager;
  manager.useBuiltIn();
  assert(manager.packCrc == 0x8CD080DBu && manager.wordCount == 600);
  VocabView word{};
  for (uint16_t index = 0; index < manager.wordCount; ++index) {
    assert(manager.getWord(index, word));
    const size_t bytes = strlen(word.ipa);
    assert(bytes && bytes <= wp_ipa::MAX_BYTES && wp_ipa::valid(word.ipa, bytes));
  }
}

static void testShelf() {
  unsigned volumes = 0, covered = 0, total = 0;
  size_t minBytes = 131072, maxBytes = 0;
  for (const auto& entry : std::filesystem::directory_iterator("docs/books")) {
    if (entry.path().extension() != ".wpk") continue;
    std::ifstream file(entry.path(), std::ios::binary);
    assert(file);
    const std::vector<uint8_t> pack{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    VocabPackManager manager;
    assert(manager.loadFromBuffer(pack.data(), pack.size(), 1));
    assert(le16(pack.data() + 34) == WPK_FLAG_IPA && pack.size() <= 131072);
    const auto footer = pack.size() - IPA_FOOTER_SIZE;
    const size_t baseSize = le32(pack.data() + footer);
    const auto crc = manager.packCrc;
    std::vector<uint8_t> legacy(pack.begin(), pack.begin() + baseSize);
    legacy[34] = 0;
    VocabPackManager old;
    VocabView word{}, oldWord{};
    assert(old.loadFromBuffer(legacy.data(), legacy.size(), 1));
    assert(old.packCrc == crc && old.wordCount == manager.wordCount);
    assert(old.getWord(0, oldWord) && !oldWord.ipa[0]);

    // A word-state file serialized with the original slot identity loads using the new pack.
    std::vector<WordState> states(old.wordCount);
    states.front().box = 6;
    states.back().lapses = 17;
    std::vector<uint8_t> saved(wordStateFileSize(old.wordCount));
    assert(serializeWordStates(states.data(), old.wordCount, old.packCrc, saved.data(), saved.size()));
    std::vector<WordState> restored(manager.wordCount);
    assert(deserializeWordStates(saved.data(), saved.size(), manager.wordCount, crc, restored.data()));
    assert(restored.front().box == 6 && restored.back().lapses == 17);

    // Read backwards to exercise indexed and missing-IPA entries in arbitrary order.
    unsigned readCalls = 0;
    auto countedRead = [&](size_t start, uint8_t* out, size_t len) {
      ++readCalls;
      return BufferReader{pack.data(), pack.size()}(start, out, len);
    };
    PackHeader header{};
    assert(readHeader(countedRead, pack.size(), header));
    const auto strings = baseSize + 4 + 2 * (manager.wordCount + 1);
    unsigned inBook = 0;
    for (uint16_t i = manager.wordCount; i > 0;) {
      --i;
      const size_t start = le16(pack.data() + baseSize + 4 + 2 * i);
      const size_t end = le16(pack.data() + baseSize + 6 + 2 * i);
      assert(manager.getWord(i, word));
      assert(strlen(word.ipa) == end - start && memcmp(word.ipa, pack.data() + strings + start, end - start) == 0);
      readCalls = 0;
      assert(readWord(countedRead, header, i, word) && readCalls == (word.ipa[0] ? 4u : 3u));
      inBook += !!word.ipa[0];
    }
    assert(inBook > 0);
    covered += inBook;
    total += manager.wordCount;
    ++volumes;
    minBytes = std::min(minBytes, pack.size());
    maxBytes = std::max(maxBytes, pack.size());

    auto corrupt = pack;
    corrupt[footer + 4] ^= 1;
    assert(!manager.loadFromBuffer(corrupt.data(), corrupt.size(), 1));
    auto rejectWithRecomputedCrc = [&] {
      wp_storage_detail::writeLe32(corrupt.data() + footer + 4,
          ~updateCrc(0xFFFFFFFFu, corrupt.data() + baseSize, footer - baseSize));
      assert(!manager.loadFromBuffer(corrupt.data(), corrupt.size(), 1));
    };
    corrupt = pack;
    corrupt[baseSize + 4] = 0xFF;  // First offset must be zero.
    rejectWithRecomputedCrc();
    corrupt = pack;
    corrupt[strings] = 0xFF;  // Invalid UTF-8.
    rejectWithRecomputedCrc();
    corrupt = pack;
    corrupt[strings] = '/';  // The pool contains bare IPA only.
    rejectWithRecomputedCrc();
    assert(manager.getWord(0, word) && manager.packCrc == crc);
  }
  assert(volumes == 39 && total == 34942 && covered * 100 >= total * 99);
  std::printf("%u volumes, %u/%u words with IPA, %zu–%zu bytes per pack\n",
              volumes, covered, total, minBytes, maxBytes);
}

int main() {
  testGlyphs();
  testBuiltIn();
  testShelf();
  std::puts("test_ipa_v39: PASS");
}
