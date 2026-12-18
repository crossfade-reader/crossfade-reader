#!/usr/bin/env python3
"""Makes the two splice fixtures for RadioSpliceTest.cpp: synthetic MP3-framed sound, deterministic, no captured audio.

A station's stream is stood in for by MPEG-1 Layer III frames at 128 kbit/s, 44.1 kHz (418 or 417 bytes as the padding
bit falls, the header FF FB 9x 64 of a real joint-stereo stream) whose payload is pseudo-random (a fixed-seed linear
congruential generator: compressed sound looks like noise). The first connection is cut at byte P of that stream and
the reader kept its last 4096 bytes (direct_reopen_a_tail.bin); the second connection's server bursts 89,861 bytes of
what it had already sent, then goes on, and the first 98,304 bytes it sent are direct_reopen_b_head.bin. The overlap
starts in the middle of a frame, as in the captures this replaces (7a-28: two connections to a direct station 3 s
apart, the second repeating 89,861 bytes).

    python3 test/radio_handoff/fixtures/make_reopen_fixtures.py   (writes both files beside this script)
"""
from pathlib import Path

HERE = Path(__file__).resolve().parent
TAIL_BYTES = 4096
HEAD_BYTES = 98304
OVERLAP = 89861
CUT_AT = 400000  # where the first connection ended, in the stream


def stream(length: int, seed: int = 0x7A28) -> bytes:
    out = bytearray()
    state = seed
    rest = 0  # padding as an encoder spreads it: 144 * 128000 / 44100 = 417.96 bytes a frame
    while len(out) < length:
        rest += 144 * 128000 % 44100
        padding = rest >= 44100
        if padding:
            rest -= 44100
        size = 144 * 128000 // 44100 + (1 if padding else 0)
        out += bytes([0xFF, 0xFB, 0x92 if padding else 0x90, 0x64])
        for _ in range(size - 4):
            state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
            out.append(state >> 24)
    return bytes(out[:length])


def main() -> None:
    s = stream(CUT_AT + HEAD_BYTES)
    tail = s[CUT_AT - TAIL_BYTES:CUT_AT]
    head = s[CUT_AT - OVERLAP:CUT_AT - OVERLAP + HEAD_BYTES]
    (HERE / "direct_reopen_a_tail.bin").write_bytes(tail)
    (HERE / "direct_reopen_b_head.bin").write_bytes(head)
    print(f"tail {len(tail)} bytes, head {len(head)} bytes, overlap {OVERLAP}")


if __name__ == "__main__":
    main()
