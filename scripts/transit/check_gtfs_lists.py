#!/usr/bin/env python3
"""Checks the GTFS-Realtime station lists against saved live feeds, and writes what a reader must find in them.

    python3 scripts/transit/check_gtfs_lists.py --lists DIR --feeds DIR [--expect DIR] [system key ...]

--feeds holds one saved TripUpdates answer per system, named <key>.pb (New York: nyct.pb, nyct-ace.pb, ...
nyct-si.pb, as the feed suffixes in the list). For each system it prints
  - how many of the feed's stop_ids some direction's `match` covers (of the stop_ids on trips the list's lines
    take, where the feed names routes);
  - where `ends` are used: how many of the trips calling at such a stop end at a stop one of its directions lists.
With --expect it writes <key>.tsv: a few station / line / direction picks and the arrival times the reader's rule
(stnfile.py, "gtfsrt") keeps for them, worked out here independently of the firmware:
  fixture, station, line id, code, match, ends, other match, other ends, times, other times
"""
import argparse
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stnfile  # noqa: E402

GTFSRT_KEYS = ['nyc-subway', 'sir', 'lirr', 'mnr', 'bart', 'link', 'marc', 'vre', 'brightline', 'prt', 'lynx',
               'fgc', 'bilbao', 'krakow', 'qr', 'adelaide', 'hsl', 'sncf', 'rtd', 'ttc', 'septa-metro', 'gcrta',
               'ctrain', 'capmetro']


# --- a small protobuf reader for FeedMessage > entity > trip_update ----------------------------------------------

def _varint(b, i):
    v = s = 0
    while True:
        c = b[i]
        i += 1
        v |= (c & 0x7F) << s
        s += 7
        if not c & 0x80:
            return v, i


def _fields(b):
    i = 0
    while i < len(b):
        tag, i = _varint(b, i)
        field, wire = tag >> 3, tag & 7
        if wire == 0:
            v, i = _varint(b, i)
            yield field, v
        elif wire == 1:
            i += 8
        elif wire == 5:
            i += 4
        elif wire == 2:
            n, i = _varint(b, i)
            yield field, b[i:i + n]
            i += n
        else:
            raise ValueError('wire type %d' % wire)


def _signed(v):
    return v - (1 << 64) if v >= (1 << 63) else v


def read_feed(path):
    """-> (header timestamp, [(route_id, [(stop_id, arrival, departure)])])"""
    stamp = 0
    trips = []
    with open(path, 'rb') as f:
        data = f.read()
    for field, value in _fields(data):
        if field == 1:
            for f2, v2 in _fields(value):
                if f2 == 3:
                    stamp = v2
        elif field == 2:
            for f2, v2 in _fields(value):
                if f2 != 3:
                    continue
                route = ''
                calls = []
                for f3, v3 in _fields(v2):
                    if f3 == 1:
                        for f4, v4 in _fields(v3):
                            if f4 == 5:
                                route = v4.decode('utf-8', 'replace')
                    elif f3 == 2:
                        stop, arrival, departure = '', 0, 0
                        for f4, v4 in _fields(v3):
                            if f4 == 4:
                                stop = v4.decode('utf-8', 'replace')
                            elif f4 in (2, 3):
                                for f5, v5 in _fields(v4):
                                    if f5 == 2:
                                        if f4 == 2:
                                            arrival = _signed(v5)
                                        else:
                                            departure = _signed(v5)
                        calls.append((stop, arrival, departure))
                trips.append((route, calls))
    return stamp, trips


# --- the reader's rule -------------------------------------------------------------------------------------------

def route_passes(route, line_id):
    wanted = [r for r in line_id.split(',') if r]
    if not wanted or not route:
        return True
    return route in wanted or (len(route) > 1 and route[-1] == 'X' and route[:-1] in wanted)


def arrivals(stamp, trips, line_id, here, other):
    """here, other: (match ids, ends ids). -> (times here, times other), ascending.

    Per trip each side keeps the soonest valid time at a stop in its match (valid: a time, not earlier than the
    feed's stamp - 30). The trip then goes to the first side, the chosen direction first, that has a time, whose
    ends is empty or holds the trip's last stop, and whose match does not hold that last stop (the trip ends
    here) unless its ends names it too (a feed that leaves the terminal out of its trips).
    """
    out = ([], [])
    sides = (here, other)
    for route, calls in trips:
        if not calls or not route_passes(route, line_id):
            continue
        last = calls[-1][0]
        soonest = [None, None]
        for stop, arrival, departure in calls:
            when = arrival if arrival else departure
            if when <= 0 or (stamp and when < stamp - 30):
                continue
            for side, (match, _) in enumerate(sides):
                if stop in match and (soonest[side] is None or when < soonest[side]):
                    soonest[side] = when
        for side, (match, ends) in enumerate(sides):
            if soonest[side] is not None and (last in ends if ends else last not in match):
                out[side].append(soonest[side])
                break
    return sorted(out[0]), sorted(out[1])


def ids(text):
    return [i for i in text.split(',') if i]


def fixture_name(key, feed):
    if key in ('nyc-subway', 'sir'):
        return 'nyct%s.pb' % feed
    return key + '.pb'


def check(key, lists, feeds, expect):
    path = os.path.join(lists, key + '.stn')
    if not os.path.exists(path):
        print('%s: no list' % key)
        return
    _, _, stations = stnfile.read(path)
    by_fixture = collections.defaultdict(list)  # fixture -> (station, line, direction, other direction)
    for st in stations:
        for ln in st.lines:
            for d in ln.directions:
                others = [o for o in ln.directions if o is not d]
                by_fixture[fixture_name(key, ln.feed)].append((st, ln, d, others[0] if len(others) == 1 else None))
    picks = []
    seen = covered = with_ends = ends_ok = live_trips = 0
    for name in sorted(by_fixture):
        feed_path = os.path.join(feeds, name)
        if not os.path.exists(feed_path):
            print('%s: no saved feed %s' % (key, name))
            continue
        stamp, trips = read_feed(feed_path)
        rows = by_fixture[name]
        line_ids = {r for _, ln, _, _ in rows for r in ids(ln.line_id)}
        any_route = any(not ln.line_id for _, ln, _, _ in rows)
        routed = any(t[0] for t in trips)
        mine = [t for t in trips if any_route or (not t[0] and not routed) or
                (t[0] and route_passes(t[0], ','.join(line_ids)))]
        live_trips += len(mine)
        matches = collections.defaultdict(list)  # stop_id -> [(line id, ends)]
        for _, ln, d, _ in rows:
            for i in ids(d.match):
                matches[i].append((ln.line_id, ids(d.ends)))
        feed_ids = {c[0] for t in mine for c in t[1]}
        seen += len(feed_ids)
        covered += sum(1 for i in feed_ids if i in matches)
        for route, calls in mine:
            last = calls[-1][0] if calls else ''
            for stop, _, _ in calls[:-1]:
                using = [ends for line_id, ends in matches.get(stop, ()) if ends and route_passes(route, line_id)]
                if using and stop != last:
                    with_ends += 1
                    ends_ok += any(last in ends for ends in using)
        if expect is None:
            continue
        scored = []
        for st, ln, d, other in rows:
            here = (ids(d.match), ids(d.ends))
            there = (ids(other.match), ids(other.ends)) if other else ([], [])
            a, b = arrivals(stamp, trips, ln.line_id, here, there)
            if a:
                scored.append((bool(d.ends), bool(b), len(a), name, st, ln, d, other, a, b))
        scored.sort(key=lambda s: (s[0], s[1], s[2]), reverse=True)
        chosen = []
        lines_used = set()
        for want_new_line in (True, False):
            for s in scored:
                if len(chosen) >= (1 if key == 'nyc-subway' else 3):
                    break
                if s in chosen or (want_new_line and s[5].line_id in lines_used):
                    continue
                chosen.append(s)
                lines_used.add(s[5].line_id)
        picks.extend(chosen)
        if key == 'nyc-subway' and name == 'nyct.pb':  # two more, beside the one per feed group
            picks.extend([s for s in scored if s not in chosen and s[5].line_id not in lines_used][:2])
    share = lambda a, b: '%d of %d (%.0f%%)' % (a, b, 100.0 * a / b) if b else 'none'
    print('%s: %d stations; %d live trips; stop_ids covered %s; trips at ends-directions ending at a listed stop %s'
          % (key, len(stations), live_trips, share(covered, seen), share(ends_ok, with_ends)))
    if expect is not None and picks:
        os.makedirs(expect, exist_ok=True)
        with open(os.path.join(expect, key + '.tsv'), 'w', encoding='utf-8') as f:
            for _, _, _, name, st, ln, d, other, a, b in picks:
                f.write('\t'.join([name, st.name, ln.line_id, d.code, d.match, d.ends,
                                   other.match if other else '', other.ends if other else '',
                                   ','.join(map(str, a)), ','.join(map(str, b))]) + '\n')
        print('   %d picks written' % len(picks))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--lists', required=True)
    ap.add_argument('--feeds', required=True)
    ap.add_argument('--expect')
    ap.add_argument('systems', nargs='*')
    args = ap.parse_args()
    for key in args.systems or GTFSRT_KEYS:
        check(key, args.lists, args.feeds, args.expect)
    return 0


if __name__ == '__main__':
    sys.exit(main())
