#!/usr/bin/env python3
"""Makes the readers' host-test data (test/cosmos/transit) from saved real answers.

    python3 scripts/transit/make_reader_cases.py --feeds DIR --expect DIR [--stops DIR] --out test/cosmos/transit

--feeds   saved GTFS-realtime answers (<key>.pb, nyct<group>.pb), one request each to the official endpoint
--expect  check_gtfs_lists.py --expect output: per system, stops picked from its station list with the arrivals
          a correct reader keeps, worked out in Python
--stops   per-stop systems: <key>.json / .xml (the saved answer) with <key>.stop.txt (the stop's fields and
          the expected times, key=value lines)

Writes out/fixtures/* (a GTFS-realtime answer over 48 KB is cut down to the trips that call at the picked
stops and as many of the others as fit; the bytes of what is kept are the feed's own) and out/cases.tsv:

    system key, fixture, id, line, feed, direction, match, ends, other direction, other match, other ends,
    expected times (UTC seconds, ascending, at most 5), expected times the other way, note

The expected times are worked out again here on the fixture as written, so a cut that lost a train would show.
With --append, cases.tsv keeps its rows for the fixtures not written this time (systems added later, with
answers saved on another day).
"""
import argparse
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_gtfs_lists as rule  # noqa: E402

KEEP = 48 * 1024


def top_fields(data):
    """(field number, start, end) of each top-level field of a FeedMessage."""
    i = 0
    while i < len(data):
        start = i
        tag, i = rule._varint(data, i)
        wire = tag & 7
        if wire == 0:
            _, i = rule._varint(data, i)
        elif wire == 2:
            n, i = rule._varint(data, i)
            i += n
        elif wire == 1:
            i += 8
        elif wire == 5:
            i += 4
        else:
            raise ValueError('wire type %d' % wire)
        yield tag >> 3, start, i


def cut(data, wanted):
    """The feed with its header, every entity that mentions a wanted stop_id, and others up to KEEP bytes."""
    if len(data) <= KEEP:
        return data
    # Each id as a stop_time_update's stop_id field (field 4, length-delimited: tag 0x22, then its length), so a
    # short id ("36") does not also find every entity whose bytes happen to hold it.
    needles = [b'\x22' + bytes([len(w.encode())]) + w.encode() for w in wanted]
    parts = list(top_fields(data))
    keep = [False] * len(parts)
    size = 0
    for n, (field, a, b) in enumerate(parts):
        chunk = data[a:b]
        if field != 2 or any(x in chunk for x in needles):
            keep[n] = True
            size += b - a
    for n, (field, a, b) in enumerate(parts):
        if not keep[n] and size + (b - a) <= KEEP:
            keep[n] = True
            size += b - a
    return b''.join(data[a:b] for n, (_, a, b) in enumerate(parts) if keep[n])


def ids(text):
    return [i for i in text.split(',') if i]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--feeds', required=True)
    ap.add_argument('--expect', required=True)
    ap.add_argument('--stops')
    ap.add_argument('--out', required=True)
    ap.add_argument('--append', action='store_true')
    args = ap.parse_args()
    fixtures = os.path.join(args.out, 'fixtures')
    os.makedirs(fixtures, exist_ok=True)
    rows = []

    # GTFS-realtime: group the picks by fixture, cut each fixture once.
    picks = {}
    for name in sorted(os.listdir(args.expect)):
        if not name.endswith('.tsv'):
            continue
        key = name[:-4]
        for line in open(os.path.join(args.expect, name), encoding='utf-8'):
            p = line.rstrip('\n').split('\t')
            picks.setdefault(p[0], []).append((key, p))
    for fixture in sorted(picks):
        data = open(os.path.join(args.feeds, fixture), 'rb').read()
        wanted = set()
        for _, p in picks[fixture]:
            wanted.update(ids(p[4]) + ids(p[6]))
        out = cut(data, wanted)
        with open(os.path.join(fixtures, fixture), 'wb') as f:
            f.write(out)
        stamp, trips = rule.read_feed(os.path.join(fixtures, fixture))
        for key, p in picks[fixture]:
            _, station, line_id, code, match, ends, other_match, other_ends, want, want_other = p
            a, b = rule.arrivals(stamp, trips, line_id, (ids(match), ids(ends)), (ids(other_match), ids(other_ends)))
            if ','.join(map(str, a)) != want or ','.join(map(str, b)) != want_other:
                raise SystemExit('%s %s: the cut fixture gives other arrivals than the whole feed' % (key, station))
            feed = fixture[4:-3] if fixture.startswith('nyct') else ''
            rows.append([key, fixture, '', line_id, feed, code, match, ends, '', other_match, other_ends,
                         ','.join(map(str, a[:5])), ','.join(map(str, b[:5])), station])
        print('%s: %d -> %d bytes, %d cases' % (fixture, len(data), len(out), len(picks[fixture])))

    # Per-stop systems: the answer as saved, the stop and its expected times from <key>.stop.txt.
    if args.stops:
        for name in sorted(os.listdir(args.stops)):
            if not name.endswith('.stop.txt'):
                continue
            key = name[:-9]
            stop = {}
            for line in open(os.path.join(args.stops, name), encoding='utf-8'):
                if '=' in line:
                    k, v = line.rstrip('\n').split('=', 1)
                    stop[k.strip()] = v
            body = next((n for n in (key + '.json', key + '.xml') if os.path.exists(os.path.join(args.stops, n))), None)
            if not body:
                print('%s: no saved answer' % key)
                continue
            shutil.copyfile(os.path.join(args.stops, body), os.path.join(fixtures, body))
            first = lambda text: ','.join(ids(text)[:5])
            rows.append([key, body, stop.get('id', ''), stop.get('line', ''), '', stop.get('dir', ''),
                         stop.get('match', ''), stop.get('ends', ''), stop.get('other_dir', ''),
                         stop.get('other_match', ''), stop.get('other_ends', ''), first(stop.get('expect', '')),
                         first(stop.get('expect_other', '')), stop.get('name', '') + (' (' + stop['note'] + ')' if stop.get('note') else '')])
            print('%s: %s, %d bytes' % (key, body, os.path.getsize(os.path.join(fixtures, body))))

    path = os.path.join(args.out, 'cases.tsv')
    if args.append and os.path.exists(path):
        written = {r[1] for r in rows}
        kept = [line.rstrip('\n').split('\t') for line in open(path, encoding='utf-8') if line.strip()]
        kept = [r for r in kept if len(r) > 1 and r[1] not in written]
        print('%d cases kept from before' % len(kept))
        rows = kept + rows
    with open(path, 'w', encoding='utf-8') as f:
        for r in rows:
            f.write('\t'.join(r) + '\n')
    print('%d cases' % len(rows))
    return 0


if __name__ == '__main__':
    sys.exit(main())
