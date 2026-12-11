# Crossword

Crossword: American-style crosswords (every white square is in an across and a down word, 180° symmetric
blocks) from a bank on the SD card. A CrossFade game, played by touch; it comes from WriteInk's Crossword app.

## Install

Copy `puzzles.txt` from this folder (`src/apps/crossword/puzzles.txt` in the repository) to
`/crossword/puzzles.txt` on the SD card: 48 puzzles (42 at 9×9, 6 at 11×11), about 35 KB. Without it the menu
says where the file goes. The simulator's sample card (`scripts/sim_make_sd.py`) already has it.

## Playing

| Page | Touch |
| --- | --- |
| Grid | Tap a square to select it and its word (the clue box above the grid shows the clue, the line below the crossing clue). Tap the same square again to turn between across and down. **Type**, or a tap on the clue box, opens the reader's on-screen keyboard with the word so far (`.` for an empty square); the typed letters fill the word from its first square, `.`, `?`, `_` or a space leave a square empty, and squares past the end of the text are emptied. **Clues** lists every clue (tap one to go to it). **Tools**: Check puzzle (strikes out wrong letters until they change), Reveal letter, Reveal word (revealed squares get a black corner). |
| Back | The link at the top left, or a swipe from the left edge, saves the game and returns to the menu. On the clue list and Tools it returns to the grid. |

The header shows how much is filled. A finished, correct grid is marked solved with its time; Next puzzle goes to
the next unsolved one. The game is kept in `/.crosspoint/apps/crossword/game.bin` (one puzzle at a time; choosing
another puzzle replaces it), solved puzzles and their best times in `progress.bin`.

## Bank format

UTF-8 text, one record per line, read through a 200-byte line buffer:

```
# comments and blank lines are ignored
P|<title>|<rows>x<cols>     starts a puzzle (3 to 15 each way)
G|<row>                     one line per row: A-Z, '#' for a block
A|<number>|<clue>           across clues
D|<number>|<clue>           down clues
```

The device numbers the grid itself (American order) and checks that every
word has a clue and every clue a word; a puzzle that fails is reported and
skipped. Opening the app scans the file for `P|` lines and keeps their byte
offsets (up to 128 puzzles, 8 bytes each); starting a puzzle seeks to its
offset and parses it into a 9 KB block that is freed on the way back to the
menu. Answer lengths, "(5)", are added from the grid.

## Where the puzzles come from

`scripts/crossword_bank.py` makes the bank in two steps:

1. `fill` draws symmetric block patterns and fills them by backtracking
   (bitset index of the word list, most-constrained slot first). The word list
   is a host-side filter only and is not shipped: Peter Norvig's English word
   frequencies (`count_1w.txt`, from the Google Web Trillion Word Corpus)
   intersected with the lower-case words of `/usr/share/dict/words`
   (Webster's Second International, 1934, public domain), with
   hand-reviewed three- and four-letter words, proper names and unsuitable
   words removed.
   The grids used are kept in `scripts/crossword/fills.json`, so the bank
   can be rebuilt exactly.
2. `build` joins the fills with `scripts/crossword/clues.tsv` and writes
   `puzzles.txt`, skipping any grid with a word that has no clue.

No openly licensed crossword collection with usable clue text was found
(the large clue datasets are scraped from copyrighted newspaper puzzles), so
**every clue in `clues.tsv` was written for CrossInk** in the style of an
everyday American crossword: definitions, fill-in-the-blanks and light
wordplay, no obscure crosswordese. They are part of this repository and
under its licence.

To add puzzles, run `fill` for more grids, `build`, add a clue for each word
it lists in `missing-clues.txt`, and `build` again.
