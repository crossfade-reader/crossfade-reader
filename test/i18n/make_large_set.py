#!/usr/bin/env python3
"""Writes a made-up translation set whose blobs pass 65,534 bytes, for test/i18n/run_host_tests.sh.

    make_large_set.py <out_dir>

English and German each carry about 130 KB of filler strings, so their later strings start past offset 0x7FFF
(2-byte units), which the offset tables could not hold before the "use English" marker became 0xFFFF, and the last
ones close to the top (0xFFFE). German translates some strings, has some as English has them and leaves some out.
The other languages of the V1 migration table (I18nKeys.h names them, so they must exist) have no strings at all.
"""

import sys
from pathlib import Path

# The codes V1_LANGUAGES names (scripts/gen_i18n.py), with a BCP 47 tag each.
V1 = [
    ("EN", "en"), ("ES", "es"), ("FR", "fr"), ("DE", "de"), ("CS", "cs"), ("PT", "pt"), ("RU", "ru"),
    ("SV", "sv"), ("RO", "ro"), ("CA", "ca"), ("UK", "uk"), ("BE", "be"), ("IT", "it"), ("PL", "pl"),
    ("FI", "fi"), ("DA", "da"), ("NL", "nl"), ("TR", "tr"), ("KK", "kk"), ("HU", "hu"), ("LT", "lt"),
    ("SI", "sl"),
]

PADS = 72          # filler strings in each of English and German
PAD_BYTES = 1800   # bytes each takes in its blob, with its terminator
PADS_BEFORE_LATE = 37  # 37 x 1,800 = 66,600 bytes: STR_LATE starts past 65,534


def pad(lang: str, i: int) -> str:
    head = f"{lang} filler {i:03d} "
    body = ("abcdefghij" if lang == "EN" else "klmnopqrst") * (PAD_BYTES // 10)
    return (head + body)[:PAD_BYTES - 1]


def entries():
    """(key, English, German or None when German leaves it out, or "=" when German has it as English)."""
    out = [
        ("STR_FIRST", "First", "Erste"),
        ("STR_SAME", "Same in both", "="),
        ("STR_MISSING_EARLY", "Missing early", None),
        ("STR_ODD", "Odd \u00e9 \u2713", "Ungerade \u00fc \u2713"),
    ]
    for i in range(PADS):
        if i == PADS_BEFORE_LATE:
            out.append(("STR_LATE", "Late", "Sp\u00e4t"))
        out.append((f"STR_PAD_{i:03d}", pad("EN", i), pad("DE", i)))
    out += [
        ("STR_LATE_SAME", "Late same", "="),
        ("STR_LATE_MISSING", "Late missing", None),
        ("STR_LAST", "Last", "Letzte"),
    ]
    return out


def quote(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def main() -> None:
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("*.yaml"):
        old.unlink()
    rows = entries()
    for order, (code, tag) in enumerate(V1):
        lines = [
            f"_language_name: {quote(code + ' (test)')}",
            f"_language_code: {quote(code)}",
            f"_order: {quote(str(order))}",
            f"_bcp47: {quote(tag)}",
        ]
        for key, en, de in rows:
            if code == "EN":
                lines.append(f"{key}: {quote(en)}")
            elif code == "DE" and de is not None:
                lines.append(f"{key}: {quote(en if de == '=' else de)}")
        (out / f"{code.lower()}.yaml").write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
