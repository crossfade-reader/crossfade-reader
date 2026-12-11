"""Station lists for the GTFS-Realtime systems, built from each agency's official static GTFS (no key).

BUILDERS maps a system key to fn(workdir) -> [stnfile.Station]. A builder downloads the agency's zip into its
workdir once (gtfs.zip), reads it without unpacking, and keeps what it needs in workdir/model.json so that a later
run needs no download; a zip over 30 MB is deleted once the model is saved.

What the reader does with a list is in stnfile.py ("gtfsrt"). In short, per station and line:
  - a direction's `match` is the stop_ids the feed uses at this station for trains going that way;
  - `ends` is only written when a match id is shared with another direction of the same line: then the stop_id
    of a trip's last stop tells the directions apart.
Directions come from the timetable's direction_id where it has one; where it has none, or the system has one
pseudo-line for every route ("All trains"), trips through the station are grouped by where they go next: two
trips are the same direction when they share a later station.
"""
import collections
import csv
import io
import json
import math
import os
import re
import urllib.request
import zipfile

import stnfile

USER_AGENT = 'Mozilla/5.0 (compatible; transit-fixture/1.0)'
BIG_ZIP = 30 * 1024 * 1024
MODEL_VERSION = 3


def is_rail(route_type):
    return route_type in (0, 1, 2, 5, 7, 12) or 100 <= route_type < 200 or 400 <= route_type < 500 or \
        900 <= route_type < 1000


# --- names ---------------------------------------------------------------------------------------------------------

def _title(name):
    small = {'of', 'and', 'the', 'at', 'de', 'la'}
    words = []
    for i, w in enumerate(name.lower().split()):
        if w in ('bwi', 'umbc', 'dc', 'md', 'wv', 'va') or re.fullmatch(r'[a-z]\.[a-z]\.?', w):
            words.append(w.upper())
        elif i and w in small:
            words.append(w)
        else:
            words.append('-'.join(p[:1].upper() + p[1:] for p in w.split('-')))
    return ' '.join(words)


def _plain(name):
    return ' '.join(name.split())


def _marc_name(name):
    name = re.sub(r'\s+(eb|wb|nb|sb)$', '', name.strip(), flags=re.I)
    if name.upper().startswith('UNION STATION'):
        return 'Washington Union Station'
    name = re.sub(r'\bW VA\b', 'WV', name)
    name = re.sub(r'\s+MARC\b.*$', '', name)
    return _title(name)


def _station_suffix(name):
    name = re.sub(r'\s+(railway |rail |light rail |tram )?station$', '', _plain(name), flags=re.I)
    return name


def _prt_name(name):
    return _title(_station_suffix(name))


def _qr_name(name):
    name = re.sub(r',\s*platform\s+\S+$', '', _plain(name), flags=re.I)
    return re.sub(r'\s+station$', '', name, flags=re.I)


def _adelaide_name(name):
    name = _plain(name)
    name = re.sub(r'\s+(Railway|Interchange Railway|Tram) Station$', '', name)
    name = re.sub(r'\s+Railway Station.*$', '', name)
    return name


def _nyc_line_name(name):
    name = name.replace('Avenue', 'Av').replace('Boulevard', 'Blvd').replace('Street', 'St')
    return _plain(name)


def _sncf_name(name):
    name = _plain(name)
    return _title(name) if name.isupper() else name


def _ttc_name(name):  # "Spadina Ave at Front St West North Side", "HUMBER LOOP AT THE QUEENSWAY"
    name = _plain(name)
    name = _title(name) if name.isupper() else name
    name = re.split(r'\s+-\s+', name)[0]  # "... - St Joseph's Health Centre"
    name = re.sub(r'\s*\([^)]*\)$', '', name)
    return re.sub(r'\s+(North|South|East|West)\s+Side$', '', name, flags=re.I)


def _ttc_label(name):  # a direction by its terminal: "Neville Park Blvd", "Humber Loop"
    if ' at ' in name:
        street, cross = name.split(' at ', 1)
        return street if re.search(r'\b(Loop|Station|Stn)\b', street) else cross
    return name


def _septa_name(name):  # "Girard Av & 34th St - MBFS", "Olney Transit Center - B2 & B3"
    name = re.sub(r'\s+-\s+(MBFS|MBNS|FS|NS|MB|[A-Z]\d( & [A-Z]\d)*)$', '', _plain(name), flags=re.I)
    return re.sub(r'\s+Station$', '', name, flags=re.I)


def _gcrta_name(name):  # "TOWER CITY STATION TRACK 8 (RED)", "Tower City-Public Sq Stn"
    name = re.sub(r'\s*\([^)]*\)$', '', _plain(name))
    name = re.sub(r'\s+track\s+\d+$', '', name, flags=re.I)
    name = re.sub(r'\s+(station|stn)$', '', name, flags=re.I)
    return _title(name) if name.isupper() else name


def _calgary_name(name):  # "SB Crowfoot CTrain Station", "EB 3 Street SW Station (Free Fare Zone)"
    name = re.sub(r'\s*\([^)]*\)$', '', _plain(name))
    name = re.sub(r'^(NB|SB|EB|WB)\s+', '', name)
    return re.sub(r'\s+(CTrain\s+)?Station$', '', name, flags=re.I)


def _capmetro_name(name):  # "Lakeline Park & Ride", "Howard Station Park & Ride", "MLK Jr Station"
    name = re.sub(r'\s+Park\s*&\s*Ride$', '', _plain(name), flags=re.I)
    return re.sub(r'\s+Station$', '', name, flags=re.I)


# --- lines ---------------------------------------------------------------------------------------------------------

NYC_FEEDS = {'A': '-ace', 'C': '-ace', 'E': '-ace', 'H': '-ace', 'B': '-bdfm', 'D': '-bdfm', 'F': '-bdfm',
             'M': '-bdfm', 'FS': '-bdfm', 'G': '-g', 'J': '-jz', 'Z': '-jz', 'N': '-nqrw', 'Q': '-nqrw',
             'R': '-nqrw', 'W': '-nqrw', 'L': '-l', 'SI': '-si'}
NYC_SHUTTLES = {'GS': '42 St Shuttle', 'FS': 'Franklin Av Shuttle', 'H': 'Rockaway Park Shuttle'}


def _nyc_line(route):
    rid = route['route_id']
    base = rid[:-1] if len(rid) == 2 and rid[1] == 'X' else rid  # FX, 6X, 7X: the reader takes them with F, 6, 7
    mark = 'S' if base in NYC_SHUTTLES else base
    return base, base, mark, None, NYC_FEEDS.get(base, '')


def _initials_mark(name):
    words = [w for w in re.split(r'[^A-Za-z0-9]+', name) if w and w.lower() not in ('branch', 'line', 'service')]
    if len(words) >= 2:
        return ''.join(w[0] for w in words)[:4].upper()
    return (words[0] if words else name)[:3].upper()


def _long_name_line(route):
    name = _plain(route.get('route_long_name') or route.get('route_short_name') or route['route_id'])
    return route['route_id'], route['route_id'], _initials_mark(name), name, ''


def _mnr_line(route):
    name = _plain(route['route_long_name'])
    return route['route_id'], route['route_id'], _initials_mark(name), name + ' Line', ''


def _short_line(route):  # "1 Line" -> mark 1
    short = _plain(route.get('route_short_name') or route['route_id'])
    mark = re.sub(r'[^A-Z0-9]', '', re.sub(r'\s+line$', '', short, flags=re.I).upper())[:4] or 'L'
    return route['route_id'], route['route_id'], mark, short, ''


def _marc_line(route):
    first = route['route_long_name'].split()[0]
    return route['route_id'], route['route_id'], first[:3].upper(), _title(first) + ' Line', ''


def _prt_line(route):
    return route['route_id'], route['route_id'], route['route_id'][:4].upper(), _title(route['route_long_name']), ''


LYNX = {'501': ('BLUE', 'LYNX Blue Line'), '510': ('GOLD', 'CityLYNX Gold Line')}


def _lynx_line(route):
    mark, name = LYNX[route['route_id']]
    return route['route_id'], route['route_id'], mark, name, ''


def _adelaide_line(route):
    rid = route['route_id']
    name = _plain(route.get('route_long_name') or rid).split(' to ')[0] + ' line'
    return rid, rid, re.sub(r'[^A-Z0-9]', '', rid.upper())[:4], name, ''


def _fixed_line(mark, name):
    def line(route):
        return route['route_id'], route['route_id'], mark, name, ''
    return line


def _table_line(table):  # route_id -> (mark, name)
    def line(route):
        mark, name = table[route['route_id']]
        return route['route_id'], route['route_id'], mark, name, ''
    return line


HSL_KIND = {0: 'Tram', 1: 'Metro', 109: 'Train', 900: 'Light rail'}


def _hsl_line(route):
    """A tram's or the metro's variants (1009H, 1009N; 31M1B) are its line: build() joins their ids (join_ids)."""
    rid = route['route_id']
    base = rid[:4] if route['_type'] in (0, 1) and len(rid) > 4 and rid != '100H' else rid
    short = _plain(route.get('route_short_name') or rid)
    if base != rid:
        short = re.sub(r'[A-Z]$', '', short) or short
    mark = re.sub(r'[^A-Z0-9]', '', short.upper())[:4] or 'L'
    return base, base, mark, '%s %s' % (HSL_KIND.get(route['_type'], 'Line'), short), ''


SEPTA_METRO = {'L1': ('L1', 'Market-Frankford Line'), 'B2': ('B2', 'Broad Street Line Express'),
               'B3': ('B3', 'Broad-Ridge Spur'), 'M1': ('M1', 'Norristown High Speed Line'),
               'T1': ('T1', 'T1 Trolley'), 'T2': ('T2', 'T2 Trolley'), 'T3': ('T3', 'T3 Trolley'),
               'T4': ('T4', 'T4 Trolley'), 'T5': ('T5', 'T5 Trolley'), 'G1': ('G1', 'G1 Trolley'),
               'D1': ('D1', 'D1 Trolley'), 'D2': ('D2', 'D2 Trolley')}
GCRTA = {'66': ('RED', 'Red Line'), '67': ('BLUE', 'Blue Line'), '68': ('GRN', 'Green Line'),
         '69': ('WF', 'Waterfront Line')}
CTRAIN = {'201': ('RED', 'Red Line'), '202': ('BLUE', 'Blue Line')}


def _ctrain_line(route):  # the timetable's 201-20786 is the live feed's 201
    rid = route['route_id'].split('-')[0]
    mark, name = CTRAIN[rid]
    return rid, rid, mark, name, ''


def _rtd_line(route):
    short = _plain(route.get('route_short_name') or route['route_id'])
    return route['route_id'], route['route_id'], short[:4].upper(), short + ' Line', ''


def _ttc_line(route):
    short = _plain(route.get('route_short_name') or route['route_id'])
    return route['route_id'], route['route_id'], short[:4], _plain(short + ' ' + route.get('route_long_name', '')), ''


# SNCF's feed names no routes; its stop_ids are per kind of train at a station ("StopPoint:OCETGV INOUI-87686006"),
# so the kinds are its lines (line id empty: every route), and a direction's match is its kind's stop_id there.
SNCF_KINDS = {'TGV INOUI': ('TGV', 'TGV INOUI'), 'OUIGO': ('OUI', 'OUIGO'), 'INTERCITES': ('IC', 'Intercités'),
              'INTERCITES de nuit': ('ICN', 'Intercités de nuit'), 'Train TER': ('TER', 'TER'),
              'TramTrain': ('TT', 'Tram-train'), 'ICE': ('ICE', 'ICE'), 'Lyria': ('LYR', 'TGV Lyria'),
              'Navette': ('NAV', 'Navette'), 'Train': ('TRN', 'Train')}


def _sncf_kind(stop_id):
    m = re.match(r'StopPoint:OCE(.+)-\d+$', stop_id)
    return m.group(1) if m and m.group(1) in SNCF_KINDS else None


# --- what the live feeds do differently from the timetables --------------------------------------------------------
#
# ends_back: the feed leaves a trip's terminal stop out (BART, Metro Bilbao), so a trip's last stop_time_update is
#   the stop before the terminal: `ends` lists those stops too.
# merge_shared: the feed only looks about an hour ahead (Kraków, Queensland), so a trip's last stop_time_update is
#   often not its terminal and `ends` cannot be relied on: directions that share a platform are one direction.
# live_ids: stop_ids the feed uses in place of the timetable's.
#   Pittsburgh's rail feed still sends the old small ids for the stops the timetable renumbered to 99xxx: lined up
#   against the feed saved on 2026-12-04, old = 100007 - new for 99951..99987 (15 ids seen, and it agrees with the
#   old ids that the timetable still has for the other platform of 5 stations), 100004 - new for 99996..99998 (3
#   seen; 99999 by the same sum), and 99948 -> 60 (seen). 99949, 22280's partner 17482 follow the pairs, unseen.
#   Metro Bilbao's feed sends 20.0 (Gobela's id) for Urduliz (29.0) as well; only `ends` takes that.

_PRT_LIVE = {99948: '60', 99949: '59', 22280: '22', 17482: '21'}


def _prt_live_id(stop_id):
    if not stop_id.isdigit():
        return None
    n = int(stop_id)
    if 99951 <= n <= 99987:
        return str(100007 - n)
    if 99996 <= n <= 99999:
        return str(100004 - n)
    return _PRT_LIVE.get(n)


# --- the systems ---------------------------------------------------------------------------------------------------

MTA = 'https://rrgtfsfeeds.s3.amazonaws.com/'
SYSTEMS = {
    'nyc-subway': dict(url=MTA + 'gtfs_subway.zip', routes=lambda r: r['route_id'] != 'SI', line=_nyc_line,
                       merge_m=150, nyc=True),
    'sir': dict(url=MTA + 'gtfs_subway.zip', share='nyc-subway', routes=lambda r: r['route_id'] == 'SI',
                line=_nyc_line, merge_m=150, nyc=True),
    'lirr': dict(url=MTA + 'gtfslirr.zip', line=_long_name_line),
    'mnr': dict(url=MTA + 'gtfsmnr.zip', line=_mnr_line),
    'bart': dict(url='https://www.bart.gov/dev/schedules/google_transit.zip', all=('BART', 'All trains'),
                 ends_back=True),
    'link': dict(url='https://www.soundtransit.org/GTFS-rail/40_gtfs.zip',
                 routes=lambda r: r['route_id'] in ('100479', '2LINE', 'TLINE'), line=_short_line),
    'marc': dict(url='https://mdotmta-gtfs.s3.amazonaws.com/mdotmta_gtfs_marc.zip', line=_marc_line,
                 name=_marc_name),
    'vre': dict(url='https://gtfs.vre.org/containercdngtfsupload/google_transit.zip', line=_long_name_line),
    'brightline': dict(url='http://feed.gobrightline.com/bl_gtfs.zip', line=_fixed_line('BL', 'Brightline')),
    'prt': dict(url='https://www.portauthority.org/developerresources/GTFS.zip',
                routes=lambda r: r['route_id'] in ('RED', 'BLUE', 'SLVR'), line=_prt_line, name=_prt_name,
                live_ids=lambda i: [_prt_live_id(i)]),
    'lynx': dict(url='https://gtfsrealtime.ridetransit.org/GTFSStatic/GTFS.zip',
                 routes=lambda r: r['route_id'] in LYNX, line=_lynx_line, name=_station_suffix),
    'fgc': dict(url='https://www.fgc.cat/google/google_transit.zip', all=('FGC', 'All trains'),
                label=lambda n: re.sub(r'^Barcelona - ', '', n)),
    'bilbao': dict(url='https://ctb-gtfs.s3.eu-south-2.amazonaws.com/metrobilbao.zip',
                   line=_fixed_line('MB', 'Metro Bilbao'), ends_back=True,
                   live_ids=lambda i: ['20.0'] if i == '29.0' else [], live_match=False),
    'krakow': dict(url='https://gtfs.ztp.krakow.pl/GTFS_KRK_T.zip', all=('TRAM', 'All trams'), merge_shared=True),
    'qr': dict(url='https://gtfsrt.api.translink.com.au/GTFS/SEQ_GTFS.zip', routes=lambda r: r['_type'] == 2,
               all=('QR', 'All trains'), name=_qr_name, merge_shared=True),
    'adelaide': dict(url='https://gtfs.adelaidemetro.com.au/v1/static/latest/google_transit.zip',
                     line=_adelaide_line, name=_adelaide_name),
    # 6c: the systems whose live feed is over the survey's 512 KB cut-off (whole-network feeds; only rail is listed).
    'hsl': dict(url='https://infopalvelut.storage.hsldev.com/gtfs/hsl.zip', line=_hsl_line, join_ids=True),
    'sncf': dict(url='https://eu.ftp.opendatasoft.com/sncf/plandata/Export_OpenData_SNCF_GTFS_NewTripId.zip',
                 stop_line=_sncf_kind, lines={k: ('', m, n, '') for k, (m, n) in SNCF_KINDS.items()},
                 by_next=True, narrow_ends=True, name=_sncf_name),
    'rtd': dict(url='https://www.rtd-denver.com/files/gtfs/google_transit.zip', line=_rtd_line,
                name=_station_suffix),
    # Streetcars: the live feed (BusTime) is the surface network's and goes with its own timetable, SurfaceGTFS
    # (the TTC's other GTFS numbers the stops differently).
    'ttc': dict(url='https://ckan0.cf.opendata.inter.prod-toronto.ca/dataset/bd4809dd-e289-4de8-bbde-c5c00dafbf4f/'
                    'resource/28514055-d011-4ed7-8bb0-97961dfe2b66/download/surfacegtfs.zip',
                line=_ttc_line, name=_ttc_name, label=_ttc_label),
    # The bus zip inside SEPTA's release holds the subway and trolleys. B1 and the Broad Street Line's local trains
    # are not in the live feed (3 and 4 Dec 2026): left out.
    'septa-metro': dict(url='https://github.com/septadev/GTFS/releases/latest/download/gtfs_public.zip',
                        inner='google_bus.zip', routes=lambda r: r['route_id'] in SEPTA_METRO,
                        line=_table_line(SEPTA_METRO), name=_septa_name),
    'gcrta': dict(url='https://www.riderta.com/sites/default/files/gtfs/latest/google_transit.zip',
                  routes=lambda r: r['route_id'] in GCRTA, line=_table_line(GCRTA), name=_gcrta_name),
    'ctrain': dict(url='https://data.calgary.ca/download/npk7-z3bj/application%2Fzip', line=_ctrain_line,
                   name=_calgary_name),
    'capmetro': dict(url='https://data.texas.gov/download/r4v4-vz24/application%2Fx-zip-compressed',
                     line=_fixed_line('RED', 'Red Line'), name=_capmetro_name),
}

# What the last build left out, per system key (for the build report).
NOTES = collections.defaultdict(collections.Counter)


# --- reading the zip -----------------------------------------------------------------------------------------------

def _download(url, path):
    request = urllib.request.Request(url, headers={'User-Agent': USER_AGENT})
    with urllib.request.urlopen(request, timeout=600) as response, open(path + '.part', 'wb') as out:
        while True:
            block = response.read(1 << 16)
            if not block:
                break
            out.write(block)
    os.replace(path + '.part', path)


def _table(archive, name):
    member = [n for n in archive.namelist() if n.split('/')[-1] == name]
    if not member:
        raise ValueError('no %s in the zip' % name)
    reader = csv.DictReader(io.TextIOWrapper(archive.open(member[0]), encoding='utf-8-sig'), skipinitialspace=True)
    reader.fieldnames = [f.strip() for f in reader.fieldnames]
    return reader


def _load_model(key, workdir):
    """Routes, stops and stop patterns of the system's rail routes: from workdir/model.json, else from the zip."""
    cfg = SYSTEMS[key]
    os.makedirs(workdir, exist_ok=True)
    model_path = os.path.join(workdir, 'model.json')
    if os.path.exists(model_path):
        with open(model_path, encoding='utf-8') as f:
            model = json.load(f)
        if model.get('version') == MODEL_VERSION:
            return model
    zip_dir = os.path.join(os.path.dirname(workdir), cfg['share']) if cfg.get('share') else workdir
    os.makedirs(zip_dir, exist_ok=True)
    zip_path = os.path.join(zip_dir, 'gtfs.zip')
    if not os.path.exists(zip_path):
        _download(cfg['url'], zip_path)
        if cfg.get('inner'):  # a zip of zips (SEPTA): keep the one wanted
            with zipfile.ZipFile(zip_path) as outer, outer.open(cfg['inner']) as src, \
                    open(zip_path + '.part', 'wb') as out:
                while True:
                    block = src.read(1 << 16)
                    if not block:
                        break
                    out.write(block)
            os.replace(zip_path + '.part', zip_path)
    wanted = cfg.get('routes') or (lambda r: True)
    with zipfile.ZipFile(zip_path) as archive:
        routes = {}
        for row in _table(archive, 'routes.txt'):
            row = {k: (v or '').strip() for k, v in row.items() if k}
            row['_type'] = int(row.get('route_type') or 3)
            if is_rail(row['_type']) and wanted(row):
                routes[row['route_id']] = row
        trips = {}
        has_direction = False
        for row in _table(archive, 'trips.txt'):
            route_id = (row.get('route_id') or '').strip()
            if route_id in routes:
                direction = (row.get('direction_id') or '').strip()
                has_direction = has_direction or direction != ''
                trips[row['trip_id'].strip()] = (route_id, direction)
        calls = collections.defaultdict(list)
        for row in _table(archive, 'stop_times.txt'):
            trip_id = row['trip_id'].strip()
            if trip_id in trips:
                calls[trip_id].append((int(row['stop_sequence']), row['stop_id'].strip()))
        patterns = collections.Counter()
        for trip_id, seq in calls.items():
            seq.sort()
            route_id, direction = trips[trip_id]
            patterns[(route_id, direction, tuple(s for _, s in seq))] += 1
        used = {s for (_, _, stops) in patterns for s in stops}
        stops = {}
        rows = {row['stop_id'].strip(): row for row in _table(archive, 'stops.txt')}
        for stop_id in used:
            row = rows.get(stop_id)
            if row is None:
                continue
            parent = (row.get('parent_station') or '').strip()
            parent_row = rows.get(parent) if parent else None
            name = (parent_row or row).get('stop_name') or row.get('stop_name') or stop_id
            try:
                lat, lon = float(row['stop_lat']), float(row['stop_lon'])
            except (KeyError, TypeError, ValueError):
                lat = lon = None
            stops[stop_id] = dict(name=name.strip(), lat=lat, lon=lon, parent=parent)
    model = dict(version=MODEL_VERSION, has_direction=has_direction,
                 routes={rid: {k: v for k, v in r.items()} for rid, r in routes.items()}, stops=stops,
                 patterns=[[r, d, list(s), n] for (r, d, s), n in patterns.items()])
    with open(model_path, 'w', encoding='utf-8') as f:
        json.dump(model, f)
    if os.path.getsize(zip_path) > BIG_ZIP:
        os.remove(zip_path)
    return model


# --- stations ------------------------------------------------------------------------------------------------------

def _metres(a, b):
    if None in (a[0], a[1], b[0], b[1]):
        return 0.0
    x = math.radians(b[1] - a[1]) * math.cos(math.radians((a[0] + b[0]) / 2))
    y = math.radians(b[0] - a[0])
    return 6371000 * math.hypot(x, y)


def _stations(model, cfg):
    """stop_id -> station number, and per station its name, id and place."""
    clean = cfg.get('name') or _plain
    stops = model['stops']
    groups = collections.defaultdict(list)  # the parent station, or the stop itself
    for stop_id, s in stops.items():
        groups[s['parent'] or stop_id].append(stop_id)
    keys = sorted(groups)
    info = {}
    for k in keys:
        members = groups[k]
        pts = [(stops[m]['lat'], stops[m]['lon']) for m in members if stops[m]['lat'] is not None]
        lat = sum(p[0] for p in pts) / len(pts) if pts else None
        lon = sum(p[1] for p in pts) / len(pts) if pts else None
        name = collections.Counter(clean(stops[m]['name']) for m in members).most_common(1)[0][0]
        info[k] = (name, lat, lon)
    # Groups with the same name that lie close together are one station.
    root = {k: k for k in keys}

    def find(k):
        while root[k] != k:
            root[k] = root[root[k]]
            k = root[k]
        return k
    by_name = collections.defaultdict(list)
    for k in keys:
        by_name[stnfile.fold(info[k][0])].append(k)
    limit = cfg.get('merge_m', 400)
    for same in by_name.values():
        for i, a in enumerate(same):
            for b in same[i + 1:]:
                if _metres(info[a][1:], info[b][1:]) <= limit:
                    root[find(b)] = find(a)
    merged = collections.defaultdict(list)
    for k in keys:
        merged[find(k)].extend(groups[k])
    station_of = {}
    stations = []
    for k in sorted(merged):
        members = sorted(merged[k])
        pts = [(stops[m]['lat'], stops[m]['lon']) for m in members if stops[m]['lat'] is not None]
        lat = sum(p[0] for p in pts) / len(pts) if pts else None
        lon = sum(p[1] for p in pts) / len(pts) if pts else None
        for m in members:
            station_of[m] = len(stations)
        stations.append(dict(id=k, name=info[k][0], lat=lat, lon=lon, members=members))
    return station_of, stations


# --- directions ----------------------------------------------------------------------------------------------------

def _fit(ids, limit):
    """As many of the ids (most used first) as fit `limit` bytes joined by commas; and how many were left out."""
    out = []
    size = 0
    for i in ids:
        need = len(i.encode('utf-8')) + (1 if out else 0)
        if size + need > limit:
            break
        out.append(i)
        size += need
    return ','.join(out), len(ids) - len(out)


def _directions(key, station, visits, by_direction, station_of, stations):
    """visits: [(direction_id, stop_id here, later stop_ids, trips)] of one line at one station."""
    notes = NOTES[key]
    cfg = SYSTEMS[key]
    live_ids = cfg.get('live_ids') or (lambda i: [])
    relabel = cfg.get('label') or (lambda n: n)

    def with_live(id_list):
        out = []
        for i in id_list:
            if i not in out:
                out.append(i)
            for extra in live_ids(i):
                if extra and extra not in out:
                    out.append(extra)
        return out
    groups = collections.defaultdict(list)
    if by_direction:
        for v in visits:
            groups[v[0]].append(v)
    else:
        # Same direction = a later station in common.
        parent = list(range(len(visits)))

        def find(i):
            while parent[i] != i:
                parent[i] = parent[parent[i]]
                i = parent[i]
            return i
        first_with = {}
        for i, v in enumerate(visits):
            for s in {station_of[x] for x in v[2]}:
                if s in first_with:
                    parent[find(i)] = find(first_with[s])
                else:
                    first_with[s] = i
        for i, v in enumerate(visits):
            groups[find(i)].append(v)
    total = sum(v[3] for v in visits)
    built = []
    for gkey, members in groups.items():
        trips = sum(v[3] for v in members)
        if not by_direction and trips * 50 < total:
            notes['rare direction left out'] += 1
            continue
        match = collections.Counter()
        ends = collections.Counter()
        before = collections.Counter()
        end_stations = collections.Counter()
        for _, here, later, n in members:
            match[here] += n
            ends[later[-1]] += n
            end_stations[station_of[later[-1]]] += n
            if len(later) > 1:
                before[later[-2]] += n
        built.append(dict(key=gkey, trips=trips, match=match, ends=ends, before=before, end_stations=end_stations))
    if not built:
        return []
    if cfg.get('merge_shared'):
        pending = sorted(built, key=lambda g: -g['trips'])
        built = []
        while pending:
            g = pending.pop(0)
            for m in built:
                if set(m['match']) & set(g['match']):
                    for field in ('match', 'ends', 'before', 'end_stations'):
                        m[field].update(g[field])
                    m['trips'] += g['trips']
                    # What it now shares with the others is settled on the next turns.
                    built.remove(m)
                    pending.insert(0, m)
                    break
            else:
                built.append(g)
    shared = any(set(a['match']) & set(b['match']) for i, a in enumerate(built) for b in built[i + 1:])
    if shared:
        # A terminal both ways (a loop): it stays with the direction that uses it most.
        owner = {}
        for g in built:
            for stn, n in g['end_stations'].items():
                if stn not in owner or n > owner[stn][0]:
                    owner[stn] = (n, id(g))
    out = []
    for g in built:
        names = []
        for stn, _ in g['end_stations'].most_common():
            name = stations[stn]['name']
            if name not in names:
                names.append(name)
        names = list(dict.fromkeys(relabel(n) for n in names))
        label = stnfile.clip(names[0], stnfile.LIMITS['label'])
        detail_names = names[:3]
        while detail_names and len(' · '.join(detail_names).encode('utf-8')) > stnfile.LIMITS['detail']:
            detail_names.pop()
        detail = ' · '.join(detail_names) if len(names) > 1 or names[0] != label else ''
        match_ids = [i for i, _ in g['match'].most_common()]
        match, cut = _fit(with_live(match_ids) if cfg.get('live_match', True) else match_ids,
                          stnfile.LIMITS['match'])
        if cut:
            notes['match ids left out (too long)'] += cut
        ends = ''
        if shared:
            mine = [stn for stn, _ in g['end_stations'].most_common() if owner[stn][1] == id(g)]
            if len(mine) < len(g['end_stations']):
                notes['terminal shared by two directions'] += len(g['end_stations']) - len(mine)
            wide = []
            for stn in mine:
                first = [i for i, _ in g['ends'].most_common() if station_of[i] == stn]
                wide.extend(first + [m for m in stations[stn]['members'] if m not in first])
            narrow = [i for i, _ in g['ends'].most_common() if station_of[i] in mine]
            if cfg.get('ends_back'):
                # The stops before the terminals, unless another direction ends at or before one of them.
                taken = {i for o in built if o is not g for i in list(o['ends']) + list(o['before'])}
                back = [i for i, _ in g['before'].most_common() if i not in taken and i not in g['match']]
                wide = narrow + [i for i in back if i not in narrow] + [i for i in wide if i not in narrow]
                narrow = narrow + [i for i in back if i not in narrow]
            wide, narrow = with_live(wide), with_live(narrow)
            if cfg.get('narrow_ends'):  # a trip ends at its own kind's stop_id (SNCF): the others are no use
                wide = narrow
            ends, cut = _fit(wide, stnfile.LIMITS['ends'])
            if cut:
                ends, cut = _fit(narrow, stnfile.LIMITS['ends'])
                if cut:
                    notes['terminal ids left out (too long)'] += cut
            if not ends:
                notes['direction left out (no terminal fits)'] += 1
                continue
        out.append(dict(g=g, label=label, detail=detail, match=match, ends=ends))
    # Codes: New York's platform letter, else the timetable's direction_id, else 1, 2, ... by label.
    out.sort(key=lambda d: (str(d['g']['key']) if by_direction else '', d['label'], d['match']))
    directions = []
    used = set()
    for n, d in enumerate(out, 1):
        ids = d['match'].split(',')
        if SYSTEMS[key].get('nyc') and all(i[-1:] == ids[0][-1:] for i in ids) and ids[0][-1:] in ('N', 'S'):
            code = ids[0][-1]
        elif by_direction and d['g']['key'] != '':
            code = str(d['g']['key'])
        else:
            code = str(n)
        while code in used:
            code += 'b'
        used.add(code)
        directions.append(stnfile.Direction(code, d['label'], d['detail'], d['match'], d['ends']))
    return directions


def build(key, workdir):
    cfg = SYSTEMS[key]
    NOTES[key].clear()
    model = _load_model(key, workdir)
    station_of, stations = _stations(model, cfg)
    routes = model['routes']
    pseudo = cfg.get('all')
    stop_line = cfg.get('stop_line')  # the line of a visit by the stop_id it calls at (SNCF), not by its route
    lines = {}  # line key -> (line id, mark, name, feed)
    route_line = {}
    if pseudo:
        lines['*'] = ('', pseudo[0], pseudo[1], '')
        route_line = {rid: '*' for rid in routes}
    elif stop_line:
        lines = dict(cfg['lines'])
    else:
        members = collections.defaultdict(list)
        for rid, route in routes.items():
            lkey, line_id, mark, name, feed = cfg['line'](route)
            route_line[rid] = lkey
            members[lkey].append(rid)
            if lkey not in lines or rid == lkey:
                if name is None:
                    name = NYC_SHUTTLES.get(lkey) or _nyc_line_name(route.get('route_long_name') or lkey)
                lines[lkey] = (line_id, mark, stnfile.clip(name, stnfile.LIMITS['line_name']), feed)
        if cfg.get('join_ids'):
            # Every route of the line, its own id first (the reader takes any of them).
            for lkey, rids in members.items():
                ids = sorted(rids, key=lambda r: (r != lkey, r))
                joined, cut = _fit(ids, stnfile.LIMITS['line_id'])
                if cut:
                    NOTES[key]['route ids left out of a line (too long)'] += cut
                lines[lkey] = (joined,) + lines[lkey][1:]
        marks = collections.Counter(l[1] for l in lines.values())
        clash = [k for k, l in lines.items() if marks[l[1]] > 1 and l[1] != 'S']
        if clash:
            NOTES[key]['lines sharing a mark'] += len(clash)
    by_direction = model['has_direction'] and not pseudo and not cfg.get('by_next')
    # Every visit of a pattern to a station it does not end at (its first stop there).
    visits = collections.defaultdict(list)  # (station, line key) -> visits
    for route_id, direction, stops, trips in model['patterns']:
        if any(s not in station_of for s in stops):
            NOTES[key]['patterns with a stop missing from stops.txt'] += 1
            continue
        seen = set()
        for i, stop_id in enumerate(stops[:-1]):
            stn = station_of[stop_id]
            if stn in seen or station_of[stops[-1]] == stn:
                continue
            seen.add(stn)
            lkey = stop_line(stop_id) if stop_line else route_line[route_id]
            if lkey is None:
                NOTES[key]['calls at a stop of no listed kind'] += 1
                continue
            visits[(stn, lkey)].append((direction, stop_id, stops[i + 1:], trips))
    out = []
    for n, st in enumerate(stations):
        station_lines = []
        for lkey in sorted(lines, key=lambda k: (len(lines[k][1]), lines[k][1], k)):
            v = visits.get((n, lkey))
            if not v:
                continue
            directions = _directions(key, st, v, by_direction, station_of, stations)
            if directions:
                line_id, mark, name, feed = lines[lkey]
                station_lines.append(stnfile.Line(line_id, mark, name, feed, directions))
        if not station_lines:
            NOTES[key]['stations with no departures (left out)'] += 1
            continue
        out.append(stnfile.Station(stnfile.clip(st['name'], stnfile.LIMITS['name']), st['id'], st['lat'], st['lon'],
                                   station_lines))
    return out


def _builder(key):
    return lambda workdir: build(key, workdir)


BUILDERS = {key: _builder(key) for key in SYSTEMS}
