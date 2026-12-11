#pragma once

/**
 * Klondike rules for the Solitaire app (no drawing, no Arduino: host-tested).
 *
 * Adapted from SUMI's src/plugins/Solitaire.h (SUMI 0.6.4,
 * https://github.com/psychoplath9450/SUMI) by psychoplath9450.
 * Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Changes from SUMI: moving onto a tableau pile carries the whole face-up
 * run from the card that fits (SUMI moved only the top card, which left
 * most deals unwinnable); foundations are stored as their top rank; the
 * struct is the save format and validate() checks a loaded copy holds each
 * of the 52 cards exactly once.
 *
 * Cards are 0..51: suit = card / 13 (0 spades, 1 hearts, 2 diamonds,
 * 3 clubs), rank = card % 13 (0 ace .. 12 king).
 */

#include <cstdint>
#include <cstring>

namespace apps::solitaire {

inline constexpr int kPiles = 7;
inline constexpr int kStockMax = 24;
inline constexpr int kPileMax = 20;  // 6 face-down + 13 face-up fits

// Where a held card came from (SUMI's _selectedPile).
inline constexpr int8_t kFromNone = -1;
inline constexpr int8_t kFromWaste = -2;

inline int rankOf(const int card) { return card % 13; }
inline int suitOf(const int card) { return card / 13; }
inline bool isRed(const int card) { return suitOf(card) == 1 || suitOf(card) == 2; }

struct Klondike {
  static constexpr uint32_t kMagic = 0x534F4C32;  // "SOL2"
  uint32_t magic = kMagic;
  int8_t stock[kStockMax] = {};
  int8_t stockCount = 0;
  int8_t waste[kStockMax] = {};
  int8_t wasteCount = 0;
  int8_t foundationTop[4] = {-1, -1, -1, -1};  // top rank per suit, -1 = empty
  int8_t tableau[kPiles][kPileMax] = {};
  uint8_t size[kPiles] = {};
  uint8_t faceDown[kPiles] = {};
  uint16_t moves = 0;

  // deck: a shuffled permutation of 0..51. Same layout as SUMI: the first
  // 24 cards form the stock, the rest are dealt 1..7 per pile.
  void deal(const int8_t deck[52]) {
    *this = Klondike();
    for (int i = 0; i < kStockMax; i++) stock[i] = deck[i];
    stockCount = kStockMax;
    int next = kStockMax;
    for (int p = 0; p < kPiles; p++) {
      for (int i = 0; i <= p; i++) tableau[p][i] = deck[next++];
      size[p] = static_cast<uint8_t>(p + 1);
      faceDown[p] = static_cast<uint8_t>(p);
    }
  }

  // Stock slot: turn one card onto the waste, or turn the waste back over
  // once the stock is empty. Returns false when both are empty.
  bool drawFromStock() {
    if (stockCount > 0) {
      waste[wasteCount++] = stock[--stockCount];
      return true;
    }
    if (wasteCount == 0) return false;
    while (wasteCount > 0) stock[stockCount++] = waste[--wasteCount];
    return true;
  }

  int topCard(const int8_t from) const {
    if (from == kFromWaste) return wasteCount > 0 ? waste[wasteCount - 1] : -1;
    if (from < 0 || from >= kPiles || size[from] == 0) return -1;
    return tableau[from][size[from] - 1];
  }

  bool canPlaceOnTableau(const int card, const int pile) const {
    if (size[pile] == 0) return rankOf(card) == 12;  // Only a king on an empty pile
    const int top = tableau[pile][size[pile] - 1];
    return rankOf(card) == rankOf(top) - 1 && isRed(card) != isRed(top);
  }

  // Index in pile `from` of the face-up card that would start a run onto
  // `dest`, or -1. At most one card of a face-up run can fit.
  int runStartFor(const int from, const int dest) const {
    for (int i = faceDown[from]; i < size[from]; i++) {
      if (canPlaceOnTableau(tableau[from][i], dest)) return i;
    }
    return -1;
  }

  bool moveToTableau(const int8_t from, const int dest) {
    if (dest < 0 || dest >= kPiles || from == dest) return false;
    if (from == kFromWaste) {
      if (wasteCount == 0 || size[dest] >= kPileMax) return false;
      const int card = waste[wasteCount - 1];
      if (!canPlaceOnTableau(card, dest)) return false;
      tableau[dest][size[dest]++] = static_cast<int8_t>(card);
      wasteCount--;
      moves++;
      return true;
    }
    if (from < 0 || from >= kPiles) return false;
    const int start = runStartFor(from, dest);
    if (start < 0) return false;
    const int count = size[from] - start;
    if (size[dest] + count > kPileMax) return false;
    memcpy(&tableau[dest][size[dest]], &tableau[from][start], count);
    size[dest] = static_cast<uint8_t>(size[dest] + count);
    size[from] = static_cast<uint8_t>(start);
    flipTop(from);
    moves++;
    return true;
  }

  bool moveToFoundation(const int8_t from) {
    const int card = topCard(from);
    if (card < 0) return false;
    const int suit = suitOf(card);
    if (foundationTop[suit] != rankOf(card) - 1) return false;
    foundationTop[suit] = static_cast<int8_t>(rankOf(card));
    if (from == kFromWaste) {
      wasteCount--;
    } else {
      size[from]--;
      flipTop(from);
    }
    moves++;
    return true;
  }

  bool won() const {
    for (const int8_t top : foundationTop) {
      if (top != 12) return false;
    }
    return true;
  }

  // A loaded copy is usable only if every count is in range and the 52
  // cards each appear exactly once.
  bool validate() const {
    if (magic != kMagic) return false;
    if (stockCount < 0 || wasteCount < 0 || stockCount + wasteCount > kStockMax) return false;
    bool seen[52] = {};
    const auto take = [&seen](const int card) {
      if (card < 0 || card >= 52 || seen[card]) return false;
      seen[card] = true;
      return true;
    };
    for (int i = 0; i < stockCount; i++) {
      if (!take(stock[i])) return false;
    }
    for (int i = 0; i < wasteCount; i++) {
      if (!take(waste[i])) return false;
    }
    for (int s = 0; s < 4; s++) {
      if (foundationTop[s] < -1 || foundationTop[s] > 12) return false;
      for (int r = 0; r <= foundationTop[s]; r++) {
        if (!take(s * 13 + r)) return false;
      }
    }
    for (int p = 0; p < kPiles; p++) {
      if (size[p] > kPileMax) return false;
      if (size[p] == 0 ? faceDown[p] != 0 : faceDown[p] >= size[p]) return false;
      for (int i = 0; i < size[p]; i++) {
        if (!take(tableau[p][i])) return false;
      }
    }
    for (const bool s : seen) {
      if (!s) return false;
    }
    return true;
  }

 private:
  // Turn the new top card face up once the face-up cards are gone.
  void flipTop(const int pile) {
    if (size[pile] > 0 && faceDown[pile] >= size[pile]) faceDown[pile] = static_cast<uint8_t>(size[pile] - 1);
    if (size[pile] == 0) faceDown[pile] = 0;
  }
};

}  // namespace apps::solitaire
