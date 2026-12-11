"""Station lists for the systems read one stop at a time (JSON or XML per stop): the five TfL systems,
SEPTA Regional Rail, MBTA, Metro Transit, Portland Streetcar, Irish Rail, Luas, Wiener Linien, SL, Entur,
MTR, MTR Light Rail and NJ Transit Rail (unofficial; its list comes from a table made by hand, see njt()). Each builder asks the system's own keyless API or open-data file and returns
stnfile.Station objects; what id / line id / code / match / ends mean per reader is in stnfile.py.

Used through build_stations.py. Every response is cached in the work folder (delete it to fetch again).
Requests carry a generic User-Agent; Entur also gets the client-name header it asks every caller for.
Nothing here sends a key, a name or an address.
"""
import collections
import csv
import gzip
import io
import json
import math
import os
import re
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

import stnfile
from stnfile import Direction, Line, Station, clip

UA = 'Mozilla/5.0 (compatible; transit-fixture/1.0)'
DOT = ' · '
_last = {}


def get(work, name, url, headers=None, data=None, pause=0.3, want_gzip=False):
    """The body of url as bytes, from the work folder when it is there."""
    os.makedirs(work, exist_ok=True)
    path = os.path.join(work, name)
    if os.path.exists(path) and os.path.getsize(path) > 0:
        with open(path, 'rb') as f:
            return f.read()
    host = urllib.parse.urlsplit(url).netloc
    wait = _last.get(host, 0) + pause - time.time()
    if wait > 0:
        time.sleep(wait)
    h = {'User-Agent': UA}
    if want_gzip:
        h['Accept-Encoding'] = 'gzip'
    h.update(headers or {})
    req = urllib.request.Request(url, data=data, headers=h)
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            body = r.read()
            if r.headers.get('Content-Encoding') == 'gzip':
                body = gzip.decompress(body)
    finally:
        _last[host] = time.time()
    with open(path, 'wb') as f:
        f.write(body)
    return body


def get_json(work, name, url, **kw):
    return json.loads(get(work, name, url, **kw).decode('utf-8-sig'))


def ends_text(names, first_as_label=True):
    """(label, detail) from terminal names, the most used first."""
    names = [n for n in dict.fromkeys(names) if n]
    if not names:
        return '', ''
    if first_as_label:
        return clip(names[0], 27), clip(DOT.join(names[1:4]), 63)
    return '', clip(DOT.join(names[:3]), 63)


def fit_list(items, limit):
    """As many of the items, comma separated, as fit limit bytes (the first ones win)."""
    out = []
    size = 0
    for it in items:
        add = len(it.encode('utf-8')) + (1 if out else 0)
        if size + add > limit:
            break
        out.append(it)
        size += add
    return ','.join(out)


def mark_of(text, fallback='X'):
    m = re.sub(r'[^A-Z0-9]', '', (text or '').upper())[:4]
    return m or fallback


def ranked(counter):
    return [k for k, _ in sorted(counter.items(), key=lambda kv: (-kv[1], kv[0]))]


# ---------------------------------------------------------------- TfL (tube, dlr, overground, elizabeth, trams)

TFL_MARKS = {'bakerloo': 'BAK', 'central': 'CEN', 'circle': 'CIR', 'district': 'DIS', 'hammersmith-city': 'H&C',
             'jubilee': 'JUB', 'metropolitan': 'MET', 'northern': 'NOR', 'piccadilly': 'PIC', 'victoria': 'VIC',
             'waterloo-city': 'W&C', 'elizabeth': 'ELZ', 'dlr': 'DLR', 'liberty': 'LIB', 'lioness': 'LIO',
             'mildmay': 'MIL', 'suffragette': 'SUF', 'weaver': 'WEA', 'windrush': 'WIN', 'tram': 'TRM',
             'london-overground': 'OVG'}
TFL_SUFFIXES = (' Underground Station', ' DLR Station', ' Rail Station', ' Tram Stop', ' Station')


def tfl_name(name):
    name = name.replace(' (London)', '')
    for s in TFL_SUFFIXES:
        if name.endswith(s):
            name = name[:-len(s)]
            break
    return name.strip()


# The axis each Tube line names its platforms by (as TfL's arrivals do on most of the line).
TFL_AXIS = {'bakerloo': 'NS', 'northern': 'NS', 'victoria': 'NS', 'metropolitan': 'NS', 'central': 'EW',
            'district': 'EW', 'hammersmith-city': 'EW', 'piccadilly': 'EW', 'waterloo-city': 'EW', 'jubilee': 'EW'}


def compass(a, b, axis=None):
    """'Northbound' ... for travel from (lat, lon) a to b, by the given axis or the longer one."""
    dlat = b[0] - a[0]
    dlon = (b[1] - a[1]) * math.cos(math.radians((a[0] + b[0]) / 2))
    if axis == 'NS' or (axis is None and abs(dlat) >= abs(dlon)):
        return 'Northbound' if dlat >= 0 else 'Southbound'
    return 'Eastbound' if dlon >= 0 else 'Westbound'


def tfl(mode, by_compass):
    def build(work):
        lines = get_json(work, 'lines-%s.json' % mode, 'https://api.tfl.gov.uk/Line/Mode/' + mode)
        stations = {}
        for ln in lines:
            lid = ln['id']
            for direction in ('inbound', 'outbound'):
                try:
                    seq = get_json(work, 'seq-%s-%s.json' % (lid, direction),
                                   'https://api.tfl.gov.uk/Line/%s/Route/Sequence/%s' % (lid, direction))
                except urllib.error.HTTPError:
                    continue
                info = {}
                for sps in seq.get('stopPointSequences', []):
                    for sp in sps.get('stopPoint', []):
                        info[sp['id']] = (tfl_name(sp['name']), sp.get('lat'), sp.get('lon'))
                ends = collections.defaultdict(collections.Counter)
                bounds = collections.defaultdict(collections.Counter)
                for route in seq.get('orderedLineRoutes', []):
                    ids = [i for i in route.get('naptanIds', []) if i in info]
                    if len(ids) < 2:
                        continue
                    a, b = info[ids[0]], info[ids[-1]]
                    for sid in ids[:-1]:
                        ends[sid][info[ids[-1]][0]] += 1
                        # A loop's two ends are the same place: take the bearing to the next stop instead.
                        if ids[0] == ids[-1] or (a[1], a[2]) == (b[1], b[2]):
                            n = info[ids[ids.index(sid) + 1]]
                            bounds[sid][compass((info[sid][1], info[sid][2]), (n[1], n[2]), TFL_AXIS.get(lid))] += 1
                        else:
                            bounds[sid][compass((a[1], a[2]), (b[1], b[2]), TFL_AXIS.get(lid))] += 1
                for sid, terminals in ends.items():
                    name, lat, lon = info[sid]
                    st = stations.setdefault(sid, Station(clip(name, 39), sid, lat, lon))
                    line = next((l for l in st.lines if l.line_id == lid), None)
                    if not line:
                        line = Line(lid, TFL_MARKS.get(lid, mark_of(lid)[:3]), clip(ln['name'], 27))
                        st.lines.append(line)
                    names = ranked(terminals)
                    if by_compass:
                        label, detail = ranked(bounds[sid])[0], ends_text(names, False)[1]
                    else:
                        label, detail = ends_text(names)
                    line.directions.append(Direction(direction, label, detail))
        return list(stations.values())
    return build


# ---------------------------------------------------------------- SEPTA Regional Rail

def septa(work):
    text = get(work, 'station_id_name.csv', 'https://www3.septa.org/api/Arrivals/station_id_name.csv').decode('utf-8-sig')
    where = {}
    # The locations API answers with the nearest 50: ask around the network's centre and its ends.
    for n, (lat, lon) in enumerate([(39.95, -75.16), (40.15, -75.25), (40.20, -74.90), (39.80, -75.45),
                                    (40.05, -75.55), (40.30, -75.10), (39.75, -75.60), (40.05, -75.05)]):
        try:
            for loc in get_json(work, 'locations-%d.json' % n,
                                'https://www3.septa.org/api/locations/get_locations.php?lon=%s&lat=%s'
                                '&type=rail_stations&radius=60' % (lon, lat)):
                where[str(loc['location_id'])] = (float(loc['location_lat']), float(loc['location_lon']))
        except (urllib.error.URLError, ValueError, KeyError):
            pass
    out = []
    for row in list(csv.reader(io.StringIO(text)))[1:]:
        if len(row) < 2 or not row[1].strip():
            continue
        sid, name = row[0].strip(), row[1].strip()
        lat, lon = where.get(sid, (None, None))
        out.append(Station(clip(name, 39), name, lat, lon, [Line('', 'RR', 'Regional Rail', '', [
            Direction('N', 'Northbound'), Direction('S', 'Southbound')])]))
    return out


# ---------------------------------------------------------------- MBTA

MBTA_MARKS = {'Red': 'RED', 'Orange': 'ORG', 'Blue': 'BLU', 'Mattapan': 'M', 'Green-B': 'GRB', 'Green-C': 'GRC',
              'Green-D': 'GRD', 'Green-E': 'GRE'}


def mbta(work):
    routes = get_json(work, 'routes.json', 'https://api-v3.mbta.com/routes?filter%5Btype%5D=0,1,2'
                      '&fields%5Broute%5D=short_name,long_name,direction_names,direction_destinations,type')['data']
    stations = {}
    for r in routes:
        rid = r['id']
        a = r['attributes']
        # 20 requests a minute without a key.
        stops = get_json(work, 'stops-%s.json' % rid, 'https://api-v3.mbta.com/stops?filter%5Broute%5D=' +
                         urllib.parse.quote(rid) + '&fields%5Bstop%5D=name,latitude,longitude', pause=3.5)['data']
        mark = MBTA_MARKS.get(rid, 'CR' if a['type'] == 2 else mark_of(rid))
        for s in stops:
            sa = s['attributes']
            st = stations.setdefault(s['id'], Station(clip(sa['name'], 39), s['id'], sa.get('latitude'),
                                                      sa.get('longitude')))
            dirs = []
            for code in (0, 1):
                dest = (a['direction_destinations'] or ['', ''])[code] or ''
                word = (a['direction_names'] or ['', ''])[code] or ''
                if dest == sa['name']:
                    continue  # trains end here
                if word in ('North', 'South', 'East', 'West'):
                    word += 'bound'
                dirs.append(Direction(str(code), clip(dest or word, 27), word if dest else ''))
            if dirs:
                st.lines.append(Line(rid, mark, clip(a['long_name'], 27), '', dirs))
    return [s for s in stations.values() if s.lines]


# ---------------------------------------------------------------- Metro Transit (NexTrip)

# Route 888 (once the Northstar train) is listed by the API as a bus route now: left out.
NEXTRIP = {'901': 'BLU', '902': 'GRN'}


def metro_transit(work):
    base = 'https://svc.metrotransit.org/nextrip'
    labels = {r['route_id']: r['route_label'] for r in get_json(work, 'routes.json', base + '/routes')}
    stations = {}
    for rid, mark in NEXTRIP.items():
        if rid not in labels:
            continue
        for d in get_json(work, 'directions-%s.json' % rid, '%s/directions/%s' % (base, rid)):
            code = str(d['direction_id'])
            stops = get_json(work, 'stops-%s-%s.json' % (rid, code), '%s/stops/%s/%s' % (base, rid, code))
            if not stops:
                continue
            last = re.sub(r' Platform \d+$', '', stops[-1]['description'].replace(' Station', ''))
            for s in stops[:-1]:
                pc = s['place_code']
                st = stations.get(pc)
                if not st:
                    lat = lon = None
                    try:
                        one = get_json(work, 'place-%s.json' % pc, '%s/%s/%s/%s' % (base, rid, code, pc))
                        if one.get('stops'):
                            lat, lon = one['stops'][0]['latitude'], one['stops'][0]['longitude']
                    except (urllib.error.URLError, ValueError):
                        pass
                    st = stations[pc] = Station(clip(s['description'].replace(' Station', ''), 39), pc, lat, lon)
                line = next((l for l in st.lines if l.line_id == rid), None)
                if not line:
                    line = Line(rid, mark, clip(labels[rid], 27))
                    st.lines.append(line)
                line.directions.append(Direction(code, d['direction_name'], clip(last, 63)))
    return list(stations.values())


# ---------------------------------------------------------------- Portland Streetcar (Umo / NextBus XML)

def portland_streetcar(work):
    base = 'https://webservices.umoiq.com/service/publicXMLFeed?a=portland-sc&command='
    routes = ET.fromstring(get(work, 'routeList.xml', base + 'routeList'))
    stations = {}
    for r in routes.findall('route'):
        tag, title = r.get('tag'), r.get('title')
        cfg = ET.fromstring(get(work, 'routeConfig-%s.xml' % tag, base + 'routeConfig&r=' + tag)).find('route')
        stops = {s.get('tag'): s for s in cfg.findall('stop')}
        name = title + (' Line' if title == 'NS' else ' Loop')
        for d in cfg.findall('direction'):
            if d.get('useForUI') == 'false':
                continue
            tags = [s.get('tag') for s in d.findall('stop')]
            code = d.get('name') or d.get('tag').split('_')[1]
            label = d.get('title')
            label = label.split(' to ', 1)[1] if ' to ' in label else label
            for t in tags[:-1]:
                s = stops.get(t)
                if s is None:
                    continue
                st = stations.setdefault(s.get('title'), Station(clip(s.get('title'), 39), t, float(s.get('lat')),
                                                                 float(s.get('lon'))))
                line = next((l for l in st.lines if l.line_id == tag), None)
                if not line:
                    line = Line(tag, mark_of(title), name)
                    st.lines.append(line)
                same = next((x for x in line.directions if x.code == code), None)
                if same:
                    if t not in same.match.split(','):
                        same.match += ',' + t
                else:
                    line.directions.append(Direction(code, clip(label, 27), '', t))
    return list(stations.values())


# ---------------------------------------------------------------- Irish Rail

def _ir_stations(xml):
    ns = '{http://api.irishrail.ie/realtime/}'
    out = {}
    for o in ET.fromstring(xml).findall(ns + 'objStation'):
        code = (o.findtext(ns + 'StationCode') or '').strip()
        if code:
            out[code] = ((o.findtext(ns + 'StationDesc') or '').strip(), float(o.findtext(ns + 'StationLatitude') or 0),
                         float(o.findtext(ns + 'StationLongitude') or 0))
    return out


def irish_rail(work):
    base = 'https://api.irishrail.ie/realtime/realtime.asmx/'
    every = _ir_stations(get(work, 'all.xml', base + 'getAllStationsXML'))
    dart = _ir_stations(get(work, 'dart.xml', base + 'getAllStationsXML_WithStationType?StationType=D'))
    out = []
    for code, (name, lat, lon) in every.items():
        if lat == 0 and lon == 0:
            lat = lon = None
        both = [Direction('Northbound', 'Northbound'), Direction('Southbound', 'Southbound')]
        lines = []
        if code in dart:
            lines.append(Line('DART', 'DART', 'DART', '', both))
            lines.append(Line('', 'IR', 'All trains', '', [Direction('', 'All trains')] + [
                Direction(d.code, d.label) for d in both]))
        else:
            lines.append(Line('', 'IR', 'All trains', '', [Direction('', 'All trains')]))
        out.append(Station(clip(name, 39), code, lat, lon, lines))
    return out


# ---------------------------------------------------------------- Luas

LUAS = {'Luas Red Line': ('red', 'RED', 'Red Line', {'Inbound': ('The Point', 'Connolly'), 'Outbound': ('Tallaght', 'Saggart')}),
        'Luas Green Line': ('green', 'GRN', 'Green Line', {'Inbound': ('Broombridge', 'Parnell'),
                                                             'Outbound': ('Brides Glen', 'Sandyford')})}
LUAS_LAST = {'red': {'Inbound': ('TPT', 'CON'), 'Outbound': ('TAL', 'SAG')},
             'green': {'Inbound': ('BRO',), 'Outbound': ('BRI',)}}


def luas(work):
    root = ET.fromstring(get(work, 'stops.xml', 'https://luasforecasts.rpa.ie/xml/get.ashx?action=stops&encrypt=false'))
    stations = {}
    for ln in root.findall('line'):
        if ln.get('name') not in LUAS:
            continue
        lid, mark, name, ends = LUAS[ln.get('name')]
        for s in ln.findall('stop'):
            ab = s.get('abrev')
            st = stations.setdefault(ab, Station(clip((s.text or '').strip(), 39), ab.lower(), float(s.get('lat')),
                                                 float(s.get('long'))))
            dirs = [Direction(word, word, DOT.join(ends[word])) for word in ('Inbound', 'Outbound')
                    if ab not in LUAS_LAST[lid][word]]
            st.lines.append(Line(lid, mark, name, '', dirs))
    return list(stations.values())


# ---------------------------------------------------------------- Wiener Linien

def wiener_linien(work):
    base = 'https://www.wienerlinien.at/ogd_realtime/doku/ogd/wienerlinien-ogd-'

    def table(name):
        text = get(work, name + '.csv', base + name + '.csv').decode('utf-8-sig')
        return list(csv.DictReader(io.StringIO(text), delimiter=';'))

    lines = {r['LineID']: r for r in table('linien') if r['MeansOfTransport'] in ('ptMetro', 'ptTram', 'ptTramWLB')}
    places = {r['DIVA']: r for r in table('haltestellen')}
    points = {r['StopID']: r for r in table('haltepunkte') if r.get('DIVA')}
    patterns = collections.defaultdict(list)
    for r in table('fahrwegverlaeufe'):
        if r['LineID'] in lines and r.get('Direction'):  # the file ends with a few short rows
            patterns[(r['LineID'], r['PatternID'], r['Direction'])].append((int(r['StopSeqCount']), r['StopID']))
    # (DIVA, line, direction) -> RBL numbers and where the trains end
    rbls = collections.defaultdict(collections.Counter)
    ends = collections.defaultdict(collections.Counter)
    regular = {}
    for (lid, pattern, direction) in patterns:
        regular[(lid, direction)] = min(regular.get((lid, direction), 10 ** 9), int(pattern))
    for (lid, pattern, direction), seq in patterns.items():
        # The file also lists every short run, depot run and diversion: the first pattern of each direction is the
        # line's regular run.
        if int(pattern) != regular[(lid, direction)]:
            continue
        ids = [s for _, s in sorted(seq)]
        ids = [s for s in ids if s in points]
        if len(ids) < 2:
            continue
        last = points[ids[-1]]
        last_name = places.get(last['DIVA'], {}).get('PlatformText') or last['StopText']
        for sid in ids[:-1]:
            key = (points[sid]['DIVA'], lid, direction)
            rbls[key][sid] += 1
            ends[key][last_name] += len(ids)  # the long runs name the direction
    stations = {}
    for (diva, lid, direction) in sorted(rbls, key=lambda k: (k[0], int(lines[k[1]]['SortingHelp'] or 0), k[2])):
        place = places.get(diva)
        if not place:
            continue
        try:
            lat, lon = float(place['Latitude']), float(place['Longitude'])
        except ValueError:
            lat = lon = None
        st = stations.setdefault(diva, Station(clip(place['PlatformText'], 39), diva, lat, lon))
        text = lines[lid]['LineText']
        line = next((l for l in st.lines if l.line_id == text), None)
        if not line:
            kind = 'U-Bahn' if lines[lid]['MeansOfTransport'] == 'ptMetro' else 'Tram'
            line = Line(text, mark_of(text), clip('%s %s' % (kind, text), 27))
            st.lines.append(line)
        code = 'H' if direction == '1' else 'R'
        if any(d.code == code for d in line.directions):
            continue
        label, detail = ends_text(ranked(ends[(diva, lid, direction)]))
        line.directions.append(Direction(code, label, detail, fit_list(ranked(rbls[(diva, lid, direction)]), 119)))
    return list(stations.values())


# ---------------------------------------------------------------- SL (Stockholm)

def sl(work):
    base = 'https://transport.integration.sl.se/v1/'
    sites = get_json(work, 'sites.json', base + 'sites?expand=true')
    points = get_json(work, 'stop-points.json', base + 'stop-points')
    all_lines = get_json(work, 'lines.json', base + 'lines?transport_authority_id=1')
    line_names = {}
    for mode, rows in all_lines.items():
        for r in rows:
            line_names[(r['transport_mode'], r['designation'])] = r.get('group_of_lines') or r.get('name') or ''
    kinds = collections.defaultdict(set)
    for p in points:
        kinds[p['stop_area']['id']].add(p['stop_area']['type'])
    rail = {'METROSTN', 'TRAMSTN', 'RAILWSTN'}
    out = []
    for site in sites:
        if not any(kinds.get(a, set()) & rail for a in site.get('stop_areas', [])):
            continue
        try:
            dep = get_json(work, 'dep-%d.json' % site['id'], '%ssites/%d/departures?forecast=1200' % (base, site['id']),
                           pause=0.25)
        except (urllib.error.URLError, ValueError):
            continue
        found = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
        for d in dep.get('departures', []):
            ln = d.get('line') or {}
            if ln.get('transport_mode') not in ('METRO', 'TRAIN', 'TRAM'):
                continue
            found[(ln['transport_mode'], str(ln['designation']))][str(d['direction_code'])][d['destination']] += 1
        if not found:
            continue
        st = Station(clip(site['name'], 39), str(site['id']), site.get('lat'), site.get('lon'))
        order = {'METRO': 0, 'TRAIN': 1, 'TRAM': 2}
        for (mode, des) in sorted(found, key=lambda k: (order[k[0]], k[1])):
            name = line_names.get((mode, des)) or {'METRO': 'Tunnelbana', 'TRAIN': 'Pendeltåg', 'TRAM': 'Spårväg'}[mode]
            dirs = []
            for code in sorted(found[(mode, des)]):
                label, detail = ends_text(ranked(found[(mode, des)][code]))
                dirs.append(Direction(code, label, detail))
            st.lines.append(Line(des, mark_of(des), clip(name, 27), '', dirs))
        out.append(st)
    return out


# ---------------------------------------------------------------- Entur (Norway)

ENTUR_QUERY = ('{lines(transportModes:[%s]){id publicCode name transportMode journeyPatterns{directionType '
               'quays{id stopPlace{id name latitude longitude transportMode}}}}}')


def entur(work):
    stations = {}
    # (stop place, public code, direction) -> quays, ends
    quays = collections.defaultdict(collections.Counter)
    ends = collections.defaultdict(collections.Counter)
    line_name = {}
    order = []
    words = {'metro': 'Metro', 'tram': 'Tram', 'rail': 'Train'}
    for mode in ('metro', 'tram', 'rail'):
        body = json.dumps({'query': ENTUR_QUERY % mode}).encode()
        data = get_json(work, 'lines2-%s.json' % mode, 'https://api.entur.io/journey-planner/v3/graphql', data=body,
                        headers={'ET-Client-Name': 'transit-fixture', 'Content-Type': 'application/json'}, pause=2)
        by_code = collections.defaultdict(list)
        for ln in (data.get('data') or {}).get('lines') or []:
            code = (ln.get('publicCode') or '').strip()
            if not code or len(code.encode()) > 39:
                continue
            name = ln.get('name') or ''
            line_name.setdefault(code, name if name and len(name.encode()) <= 27 else '%s %s' % (words[mode], code))
            for jp in ln.get('journeyPatterns') or []:
                # Runs of replacement buses are listed under the line too: only its own kind of stop counts.
                qs = [q for q in jp.get('quays') or []
                      if q.get('stopPlace') and mode in (q['stopPlace'].get('transportMode') or [mode])]
                if len(qs) >= 2:
                    by_code[code].append((jp.get('directionType') or 'unknown', qs))
        for code, pats in by_code.items():
            # Most railway lines give no direction: the way each run goes along the line's longest run tells them
            # apart ("1" the same way, "2" against it).
            ref = max((qs for _, qs in pats), key=len)
            pos = {}
            for i, q in enumerate(ref):
                pos.setdefault(q['stopPlace']['id'], i)
            for direction, qs in pats:
                if direction not in ('inbound', 'outbound'):
                    on = [pos[q['stopPlace']['id']] for q in qs if q['stopPlace']['id'] in pos]
                    direction = '2' if len(on) >= 2 and on[-1] < on[0] else '1'
                last = qs[-1]['stopPlace']
                for q in qs[:-1]:
                    sp = q['stopPlace']
                    if sp['id'] == last['id']:
                        continue
                    if sp['id'] not in stations:
                        stations[sp['id']] = Station(clip(sp['name'], 39), sp['id'], sp.get('latitude'),
                                                     sp.get('longitude'))
                    key = (sp['id'], code, direction)
                    if key not in quays:
                        order.append(key)
                    quays[key][q['id']] += 1
                    ends[key][last['name']] += 1
    # A platform used both ways by a line stays with the way that uses it more.
    before = {key: collections.Counter(quays[key]) for key in order}
    for key in order:
        sid, code, direction = key
        for other in order:
            if other[:2] == (sid, code) and other[2] != direction:
                for q in list(quays[key]):
                    theirs = before[other].get(q, 0)
                    if theirs > before[key][q] or (theirs == before[key][q] and other[2] < direction):
                        del quays[key][q]
    # A way left with no platform of its own (a single-track station): its ends are named under the other way,
    # which then stands for every train of the line there.
    for key in order:
        if quays[key]:
            continue
        for other in order:
            if other[:2] == key[:2] and other != key and quays[other] and set(before[key]) & set(quays[other]):
                for name, n in ends[key].items():
                    if name not in ends[other]:
                        ends[other][name] = 0  # after the way's own ends
                break
    for key in order:
        sid, code, direction = key
        if not quays[key]:
            continue
        st = stations[sid]
        line = next((l for l in st.lines if l.line_id == code), None)
        if not line:
            line = Line(code, mark_of(code), clip(line_name[code], 27))
            st.lines.append(line)
        label, detail = ends_text(ranked(ends[key]))
        line.directions.append(Direction(clip(direction, 15), label, detail, fit_list(ranked(quays[key]), 119)))
    return [s for s in stations.values() if s.lines]


# ---------------------------------------------------------------- Hong Kong MTR

MTR_LINES = {'AEL': 'Airport Express', 'TCL': 'Tung Chung Line', 'TML': 'Tuen Ma Line', 'TKL': 'Tseung Kwan O Line',
             'EAL': 'East Rail Line', 'SIL': 'South Island Line', 'TWL': 'Tsuen Wan Line', 'ISL': 'Island Line',
             'KTL': 'Kwun Tong Line', 'DRL': 'Disneyland Resort Line'}


def mtr(work):
    text = get(work, 'mtr_lines_and_stations.csv',
               'https://opendata.mtr.com.hk/data/mtr_lines_and_stations.csv').decode('utf-8-sig')
    runs = collections.defaultdict(list)
    for r in csv.DictReader(io.StringIO(text)):
        if not r.get('Line Code') or r['Line Code'] not in MTR_LINES:
            continue
        runs[(r['Line Code'], r['Direction'])].append((float(r['Sequence']), r['Station Code'], r['English Name']))
    stations = {}
    ends = collections.defaultdict(list)
    for (lid, direction), seq in runs.items():
        seq.sort()
        code = 'UP' if direction.endswith('UT') else 'DOWN'
        for _, sta, name in seq[:-1]:
            stations.setdefault(sta, Station(clip(name, 39), sta))
            if seq[-1][2] not in ends[(sta, lid, code)]:
                ends[(sta, lid, code)].append(seq[-1][2])
        stations.setdefault(seq[-1][1], Station(clip(seq[-1][2], 39), seq[-1][1]))
    for (sta, lid, code) in sorted(ends, key=lambda k: (k[0], list(MTR_LINES).index(k[1]), k[2] != 'UP')):
        st = stations[sta]
        line = next((l for l in st.lines if l.line_id == lid), None)
        if not line:
            line = Line(lid, lid, MTR_LINES[lid])
            st.lines.append(line)
        label, detail = ends_text(ends[(sta, lid, code)])
        line.directions.append(Direction(code, label, detail))
    return [s for s in stations.values() if s.lines]


# ---------------------------------------------------------------- Hong Kong MTR Light Rail

def mtr_lr(work):
    text = get(work, 'light_rail_routes_and_stops.csv',
               'https://opendata.mtr.com.hk/data/light_rail_routes_and_stops.csv').decode('utf-8-sig')
    stops = {}
    for r in csv.DictReader(io.StringIO(text)):
        if r.get('Stop ID'):
            stops[int(float(r['Stop ID']))] = r['English Name']
    out = []
    for sid in sorted(stops):
        ident = '%03d' % sid
        # The open data has no table of platforms: they are read from the stop's own schedule, so a route that was
        # not running when the list was built is missing here.
        try:
            sched = get_json(work, 'schedule-%s.json' % ident,
                             'https://rt.data.gov.hk/v1/transport/mtr/lrt/getSchedule?station_id=%d' % sid, pause=0.3)
        except (urllib.error.URLError, ValueError):
            continue
        by_route = collections.defaultdict(lambda: collections.defaultdict(list))
        by_platform = collections.defaultdict(list)
        for p in sched.get('platform_list') or []:
            for r in p.get('route_list') or []:
                if r.get('stop') == 1 or not r.get('route_no'):
                    continue
                pid = str(p['platform_id'])
                if r['dest_en'] not in by_route[r['route_no']][pid]:
                    by_route[r['route_no']][pid].append(r['dest_en'])
                if r['dest_en'] not in by_platform[pid]:
                    by_platform[pid].append(r['dest_en'])
        if not by_platform:
            continue
        st = Station(clip(stops[sid], 39), ident)
        for route in sorted(by_route):
            dirs = [Direction(pid, *ends_text(by_route[route][pid])) for pid in sorted(by_route[route])]
            st.lines.append(Line(route, mark_of(route), 'Route ' + route, '', dirs))
        st.lines.append(Line('', 'LR', 'All routes', '', [
            Direction(pid, 'Platform ' + pid, ends_text(by_platform[pid], False)[1]) for pid in sorted(by_platform)]))
        out.append(st)
    return out


# ---------------------------------------------------------------- NJ Transit Rail (unofficial)

def njt(work):
    """From a table made by hand, njt-stations.tsv in the work folder: NJ Transit's departure board (the
    website's own query, which the reader asks) has no station list, and its official data needs a developer
    account. One row per station and line, tab separated, '#' starts a comment:

        name  code  lat  lon  line  mark  line name  label 0  words 0  label 1  words 1

    code: the station's code the board takes (two letters, as on the website's departure board pages).
    line: the "line" value the board writes ("Northeast Corrdr"), or empty for every train.
    label N / words N: a direction as its row names it ("New York") and the words of its trains' destinations,
    comma separated ("New York,Hoboken"); the second direction may be left empty.
    Unofficial: the board's answer may change or stop without notice."""
    path = os.path.join(work, 'njt-stations.tsv')
    if not os.path.exists(path):
        raise SystemExit('njt: write %s first (see perstop.njt)' % path)
    stations = collections.OrderedDict()
    with open(path, encoding='utf-8') as f:
        for raw in f:
            if not raw.strip() or raw.lstrip().startswith('#'):
                continue
            cols = (raw.rstrip('\n').split('\t') + [''] * 11)[:11]
            name, code, lat, lon, line, mark, line_name, l0, w0, l1, w1 = [c.strip() for c in cols]
            st = stations.setdefault(code, Station(clip(name, 39), code, float(lat) if lat else None,
                                                   float(lon) if lon else None))
            dirs = [Direction('0', clip(l0, 27), '', clip(w0, 119))]
            if l1:
                dirs.append(Direction('1', clip(l1, 27), '', clip(w1, 119)))
            st.lines.append(Line(clip(line, 39), mark_of(mark or line_name, 'NJT'), clip(line_name, 39), '', dirs))
    return list(stations.values())


BUILDERS = {
    'tube': tfl('tube', True),
    'dlr': tfl('dlr', False),
    'overground': tfl('overground', False),
    'elizabeth': tfl('elizabeth-line', False),
    'london-trams': tfl('tram', False),
    'septa': septa,
    'mbta': mbta,
    'metro-transit': metro_transit,
    'portland-streetcar': portland_streetcar,
    'irish-rail': irish_rail,
    'luas': luas,
    'wiener-linien': wiener_linien,
    'sl': sl,
    'entur': entur,
    'mtr': mtr,
    'mtr-lr': mtr_lr,
    'njt': njt,
}
