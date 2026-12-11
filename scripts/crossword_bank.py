#!/usr/bin/env python3
"""Builds the Crossword app's puzzle bank (/crossword/puzzles.txt on the SD card).

Two steps, run on a computer:

  crossword_bank.py fill --words WORDS.txt --out fills.json [--size 9 --count 20 --seed 1]
      Makes American-style grids (180-degree symmetric blocks, every white cell
      in an across and a down word, words of 3+ letters, no word twice) and
      fills them from WORDS.txt, one word per line, most wanted first. Words
      that already have a clue in scripts/crossword/clues.tsv are preferred,
      so later batches reuse clued words. Appends to --out if it exists.

  crossword_bank.py build --fills scripts/crossword/fills.json --clues scripts/crossword/clues.tsv
                          --out src/apps/crossword/puzzles.txt
      Writes the bank: every fill whose words all have clues, numbered in
      American order. Reports the words still missing a clue.

The fill word list is a host-side filter only (we used Peter Norvig's
count_1w.txt frequencies intersected with the lower-case words of
/usr/share/dict/words); it is not shipped. The clues in clues.tsv were
written for this project.

Bank format (UTF-8 text, read line by line on the device):

  # comment lines and blank lines between puzzles are ignored
  P|<title>|<rows>x<cols>       starts a puzzle
  G|<row>                       one per grid row: A-Z letters, '#' = block
  A|<number>|<clue>             across clues, in number order
  D|<number>|<clue>             down clues, in number order

The device numbers the grid itself and checks the numbers in A/D lines
against it; the answer length is shown after the clue, as "(5)".
"""
import argparse
import json
import random
import sys
from pathlib import Path

MIN_WORD = 3


# ----------------------------------------------------------------- grids

def slots(pattern):
    """(row, col, dir, length) for every across/down run of white cells."""
    n_r, n_c = len(pattern), len(pattern[0])
    out = []
    for r in range(n_r):
        c = 0
        while c < n_c:
            if pattern[r][c] == '#':
                c += 1
                continue
            s = c
            while c < n_c and pattern[r][c] != '#':
                c += 1
            out.append((r, s, 'A', c - s))
    for c in range(n_c):
        r = 0
        while r < n_r:
            if pattern[r][c] == '#':
                r += 1
                continue
            s = r
            while r < n_r and pattern[r][c] != '#':
                r += 1
            out.append((s, c, 'D', r - s))
    return out


def pattern_ok(pattern):
    n_r, n_c = len(pattern), len(pattern[0])
    if any(length < MIN_WORD for *_, length in slots(pattern)):
        return False
    whites = [(r, c) for r in range(n_r) for c in range(n_c) if pattern[r][c] != '#']
    if not whites:
        return False
    seen = {whites[0]}
    todo = [whites[0]]
    while todo:
        r, c = todo.pop()
        for dr, dc in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            nr, nc = r + dr, c + dc
            if 0 <= nr < n_r and 0 <= nc < n_c and pattern[nr][nc] != '#' and (nr, nc) not in seen:
                seen.add((nr, nc))
                todo.append((nr, nc))
    return len(seen) == len(whites)


def make_pattern(size, blocks, rnd, max_word):
    """A symmetric pattern with about `blocks` black squares and no run longer than max_word."""
    for _ in range(20000):
        grid = [['.'] * size for _ in range(size)]
        placed = 0
        tries = 0
        while placed < blocks and tries < 400:
            tries += 1
            r, c = rnd.randrange(size), rnd.randrange(size)
            mr, mc = size - 1 - r, size - 1 - c
            if grid[r][c] == '#':
                continue
            grid[r][c] = grid[mr][mc] = '#'
            rows = [''.join(x) for x in grid]
            if any(length < MIN_WORD for *_, length in slots(rows)):
                grid[r][c] = grid[mr][mc] = '.'
                continue
            placed += 1 if (r, c) == (mr, mc) else 2
        rows = [''.join(x) for x in grid]
        if pattern_ok(rows) and all(length <= max_word for *_, length in slots(rows)):
            return rows
    raise RuntimeError('no pattern')


# ----------------------------------------------------------------- filling

class Index:
    """Bitset index: (length, position, letter) -> int whose bit i marks word i."""

    def __init__(self, words):
        self.by_len = {}
        for w in words:
            self.by_len.setdefault(len(w), []).append(w)
        self.masks = {}
        self.full = {}
        for length, ws in self.by_len.items():
            self.full[length] = (1 << len(ws)) - 1
            for i, w in enumerate(ws):
                for p, ch in enumerate(w):
                    key = (length, p, ch)
                    self.masks[key] = self.masks.get(key, 0) | (1 << i)

    def match(self, pattern):
        length = len(pattern)
        m = self.full.get(length, 0)
        for p, ch in enumerate(pattern):
            if ch != '.':
                m &= self.masks.get((length, p, ch), 0)
                if not m:
                    return 0
        return m

    def words(self, length, mask):
        ws = self.by_len[length]
        i = 0
        while mask:
            if mask & 1:
                yield ws[i]
            mask >>= 1
            i += 1


def fill(pattern, index, rank, rnd, budget=200000):
    n_r, n_c = len(pattern), len(pattern[0])
    sl = slots(pattern)
    cells = [[[] for _ in range(n_c)] for _ in range(n_r)]
    slot_cells = []
    for k, (r, c, d, length) in enumerate(sl):
        cs = [(r, c + i) if d == 'A' else (r + i, c) for i in range(length)]
        slot_cells.append(cs)
        for rc in cs:
            cells[rc[0]][rc[1]].append(k)
    letters = [['.' if ch != '#' else '#' for ch in row] for row in pattern]
    assigned = [None] * len(sl)
    used = set()
    steps = [0]

    def pat(k):
        return ''.join(letters[r][c] for r, c in slot_cells[k])

    def solve():
        steps[0] += 1
        if steps[0] > budget:
            return False
        best, best_mask, best_n = None, 0, None
        for k in range(len(sl)):
            if assigned[k] is not None:
                continue
            m = index.match(pat(k))
            n = m.bit_count()
            if n == 0:
                return False
            if best is None or n < best_n:
                best, best_mask, best_n = k, m, n
        if best is None:
            return True
        length = sl[best][3]
        cands = [w for w in index.words(length, best_mask) if w not in used]
        # Favour wanted words, with some shuffle so grids differ.
        cands.sort(key=lambda w: rank.get(w, 1e9) * rnd.uniform(0.3, 1.0))
        for w in cands[:12]:
            saved = [letters[r][c] for r, c in slot_cells[best]]
            for (r, c), ch in zip(slot_cells[best], w):
                letters[r][c] = ch
            assigned[best] = w
            used.add(w)
            ok = True
            for r, c in slot_cells[best]:
                for k2 in cells[r][c]:
                    if assigned[k2] is None and not index.match(pat(k2)):
                        ok = False
                        break
                if not ok:
                    break
            if ok and solve():
                return True
            used.discard(w)
            assigned[best] = None
            for (r, c), ch in zip(slot_cells[best], saved):
                letters[r][c] = ch
        return False

    if solve():
        return [''.join(row) for row in letters]
    return None


# ----------------------------------------------------------------- numbering / bank

def numbering(grid):
    """{(r, c): n} for squares that start a word, American order."""
    n_r, n_c = len(grid), len(grid[0])
    nums, n = {}, 1
    for r in range(n_r):
        for c in range(n_c):
            if grid[r][c] == '#':
                continue
            a = (c == 0 or grid[r][c - 1] == '#') and c + 1 < n_c and grid[r][c + 1] != '#'
            d = (r == 0 or grid[r - 1][c] == '#') and r + 1 < n_r and grid[r + 1][c] != '#'
            if a or d:
                nums[(r, c)] = n
                n += 1
    return nums


def entries(grid):
    nums = numbering(grid)
    across, down = [], []
    for r, c, d, length in slots(grid):
        word = ''.join(grid[r][c + i] if d == 'A' else grid[r + i][c] for i in range(length))
        (across if d == 'A' else down).append((nums[(r, c)], word))
    return sorted(across), sorted(down)


def load_clues(path):
    clues = {}
    if not Path(path).exists():
        return clues
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        word, _, clue = line.partition('\t')
        if clue.strip():
            clues[word.strip().upper()] = clue.strip()
    return clues


def cmd_fill(a):
    words = []
    for line in Path(a.words).read_text().split():
        w = line.strip().upper()
        if w.isalpha() and w.isascii() and MIN_WORD <= len(w) <= a.size:
            words.append(w)
    clues = load_clues(a.clues)
    rank = {w: i for i, w in enumerate(words)}
    for w in clues:
        if w in rank:
            rank[w] = rank[w] * a.clued_bonus
    index = Index(words)
    rnd = random.Random(a.seed)
    out = Path(a.out)
    fills = json.loads(out.read_text()) if out.exists() else []
    made = 0
    while made < a.count:
        pattern = make_pattern(a.size, a.blocks, rnd, a.size)
        grid = fill(pattern, index, rank, rnd)
        if not grid:
            print('.', end='', flush=True)
            continue
        fills.append(grid)
        made += 1
        print('\n' + '\n'.join(grid), flush=True)
    out.write_text(json.dumps(fills, indent=1))
    print(f'\n{len(fills)} fills in {out}')


def cmd_build(a):
    fills = json.loads(Path(a.fills).read_text())
    clues = load_clues(a.clues)
    missing = {}
    lines = ['# CrossInk Crossword bank. Made by scripts/crossword_bank.py; format in its docstring.',
             '# Grids filled from a common-word list; clues written for CrossInk.', '']
    n = 0
    for grid in fills:
        across, down = entries(grid)
        absent = [w for _, w in across + down if w not in clues]
        for w in absent:
            missing[w] = missing.get(w, 0) + 1
        if absent:
            continue
        n += 1
        lines.append(f'P|Puzzle {n}|{len(grid)}x{len(grid[0])}')
        lines += [f'G|{row}' for row in grid]
        lines += [f'A|{num}|{clues[w]}' for num, w in across]
        lines += [f'D|{num}|{clues[w]}' for num, w in down]
        lines.append('')
    Path(a.out).write_text('\n'.join(lines), encoding='utf-8')
    print(f'{n} puzzles written to {a.out}; {len(fills) - n} skipped')
    if missing:
        Path(a.missing).write_text('\n'.join(sorted(missing)) + '\n')
        print(f'{len(missing)} words without clues listed in {a.missing}')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    f = sub.add_parser('fill')
    f.add_argument('--words', required=True)
    f.add_argument('--out', required=True)
    f.add_argument('--clues', default=str(Path(__file__).parent / 'crossword' / 'clues.tsv'))
    f.add_argument('--size', type=int, default=9)
    f.add_argument('--blocks', type=int, default=12)
    f.add_argument('--count', type=int, default=10)
    f.add_argument('--seed', type=int, default=1)
    f.add_argument('--clued-bonus', type=float, default=0.02)
    b = sub.add_parser('build')
    b.add_argument('--fills', required=True)
    b.add_argument('--clues', default=str(Path(__file__).parent / 'crossword' / 'clues.tsv'))
    b.add_argument('--out', required=True)
    b.add_argument('--missing', default='missing-clues.txt')
    a = p.parse_args()
    {'fill': cmd_fill, 'build': cmd_build}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main())
