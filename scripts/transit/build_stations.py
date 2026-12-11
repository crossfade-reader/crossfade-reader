#!/usr/bin/env python3
"""Builds CrossFade's station lists (one .stn file per transit system, see stnfile.py) from each system's
official, keyless source. Host side only; the files go on the SD card under /transit/.

    python3 scripts/transit/build_stations.py --out DIR [--work DIR] [system key ...]
    python3 scripts/transit/build_stations.py --list

--work keeps the downloads (static timetables can be large) between runs; default: DIR/.work.
Requests carry a generic User-Agent and nothing else. No system here needs a key.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stnfile  # noqa: E402


def builders():
    table = {}
    for module in ('gtfs_static', 'perstop'):
        try:
            mod = __import__(module)
        except ImportError:
            continue
        table.update(mod.BUILDERS)
    return table


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--out')
    ap.add_argument('--work')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('systems', nargs='*')
    args = ap.parse_args()
    table = builders()
    if args.list:
        print('\n'.join(sorted(table)))
        return 0
    if not args.out:
        ap.error('--out is needed')
    work = args.work or os.path.join(args.out, '.work')
    os.makedirs(args.out, exist_ok=True)
    os.makedirs(work, exist_ok=True)
    failed = 0
    for key in args.systems or sorted(table):
        if key not in table:
            print('%s: no builder' % key, file=sys.stderr)
            failed += 1
            continue
        try:
            stations = table[key](os.path.join(work, key))
            count, size = stnfile.write(os.path.join(args.out, key + '.stn'), key, stations)
            print('%s: %d stations, %d bytes' % (key, count, size))
        except Exception as e:  # one system's source being down must not stop the rest
            print('%s: FAILED: %s' % (key, e), file=sys.stderr)
            failed += 1
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
