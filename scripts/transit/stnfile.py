"""CrossFade station-list files (.stn): the format, a writer and a checker.

One file per transit system, copied to the SD card as /transit/<system key>.stn. The reader's set-up
screens search it (lib/Cosmos/TransitStations.h) one line at a time, so the file is never held in memory.

The file is UTF-8 text, LF line ends, fields separated by one TAB. No field holds a TAB or a line break.

    CFSTN <TAB> 1 <TAB> <system key> <TAB> <YYYY-MM-DD built> <TAB> <station count>
    S <TAB> name <TAB> id <TAB> lat <TAB> lon <TAB> marks <TAB> key
    L <TAB> line id <TAB> mark <TAB> line name <TAB> feed
    D <TAB> code <TAB> label <TAB> detail <TAB> match <TAB> ends

S  a station. Its L lines follow it, and after each L its D lines. Stations are sorted by key.
     name    as the screens show it ("Times Sq-42 St"), at most 39 bytes
     id      the station's id for the system's reader (see below), at most 47 bytes
     lat lon decimal degrees, 4 places ("40.7554"); both empty when unknown
     marks   the marks of its lines, space separated, in L order
     key     the name for searching: ASCII lower case letters, digits and single spaces only
             ("times sq 42 st"; "krakow glowny" for "Kraków Główny")
L  a line that stops at the station.
     line id what the reader filters by (see below), at most 39 bytes; may be empty
     mark    1 to 4 ASCII capitals or digits drawn in the line's glyph ("A", "VIC", "BAB")
     name    the line's name ("8 Av Express", "Victoria", "Babylon Branch"), at most 39 bytes
     feed    only where the system has one feed per line group (New York: "-ace"); else empty
D  a direction of that line at that station (one or more).
     code    the direction's value for the reader, at most 15 bytes, unique within the line
     label   the direction as its row names it ("Manhattan", "Northbound", "Grand Central"), <= 27 bytes
     detail  the line under it: where the trains end ("Inwood-207 St"), <= 63 bytes; may be empty
     match   at most 119 bytes; ends at most 159 bytes; both reader-specific, may be empty

What id, line id, code, match and ends mean, per reader:

gtfsrt      id: not used by the reader (the parent station's id, for people).
            line id: the feed's route_id; several separated by commas (any of them); empty = every route.
            match: the stop_ids (as the feed writes them) of this station for this direction, comma separated.
            ends: stop_ids, comma separated. When not empty, a trip counts only when the stop_id of its
            last stop_time_update is one of them. A trip whose last stop is the matched stop does not count
            (it ends here), unless ends names that stop too: BART and Metro Bilbao leave the terminal out of
            each trip, so at the last station before a terminal the trip's last listed stop is the station.
            SNCF's feed names no routes and its stop_ids are per kind of train at a station: its lines are
            the kinds (TER, TGV INOUI, ...), each with line id empty and its own stop_id as match.
tfl         id: StopPoint id (940GZZLUOXC). line id: TfL line id (victoria). code: inbound / outbound
            (the prediction's "direction"). match: empty, or the platform's word (Northbound), which a
            prediction that names no direction is matched by (the set-up fills it from the label when the
            label is such a word). ends: empty.
septa       id: the station name the Arrivals API takes ("Suburban Station"). line id: the "line" value
            ("Warminster") or empty. code: N / S.
mbta        id: place-pktrm. line id: route id (Red, Green-B, CR-Fitchburg). code: direction_id 0 / 1.
            (A prediction counts at its departure_time; one with none is a train that ends here.)
nextrip     id: place code (38HI). line id: route id (901). code: direction_id 0 / 1.
umo         id: not used. line id: route tag (193). code: 0 / 1. match: the stop tag for that direction.
irishrail   id: station code (PERSE). line id: empty, or the "Traintype" value (DART). code: the
            "Direction" value (Northbound), or empty for every train.
luas        id: stop abbreviation (ran). line id: red / green (not filtered). code: Inbound / Outbound.
wl          id: not used. line id: line name (U1). code: H / R ("direction"). match: the RBL numbers
            of this line and direction, comma separated.
sl          id: site id (9001). line id: line designation (14). code: direction_code 1 / 2.
entur       id: NSR:StopPlace:337. line id: the line's publicCode (L1). code: any token.
            match: the quay ids (NSR:Quay:568) of this line and direction at the station, comma separated.
hkmtr       id: station code (CEN). line id: line code (TWL). code: UP / DOWN.
hklr        id: station_id (001). line id: route_no (507) or empty. code: platform_id (2).
njt         (unofficial: NJ Transit's website departure board.) id: the station's code (NP). line id: the board's
            "line" value (Northeast Corrdr) or empty. code: any token. match: words of the destinations of this
            direction's trains, comma separated (New York,Hoboken); empty takes every train.

A reader that is given another direction of the same line (the tile's second page) reads it from the same answer,
except nextrip and umo, whose address is for one direction.
"""
import datetime
import re
import unicodedata

LIMITS = dict(name=39, id=47, mark=4, line_id=39, line_name=39, feed=11, code=15, label=27, detail=63,
              match=119, ends=159)

_EXTRA = {'ł': 'l', 'Ł': 'l', 'ø': 'o', 'Ø': 'o', 'æ': 'ae', 'Æ': 'ae', 'ß': 'ss', 'đ': 'd', 'Đ': 'd', 'þ': 'th',
          'ð': 'd', 'œ': 'oe', 'Œ': 'oe', 'ı': 'i'}


def fold(name):
    """The search key of a name: ASCII lower case letters and digits, single spaces."""
    s = ''.join(_EXTRA.get(c, c) for c in name)
    s = unicodedata.normalize('NFKD', s)
    s = ''.join(c for c in s if not unicodedata.combining(c))
    s = re.sub(r'[^a-z0-9]+', ' ', s.lower()).strip()
    return s


def clip(text, limit):
    """Shortens text to at most limit UTF-8 bytes, on a character boundary."""
    b = text.encode('utf-8')
    if len(b) <= limit:
        return text
    return b[:limit].decode('utf-8', 'ignore').rstrip()


class Direction:
    def __init__(self, code, label, detail='', match='', ends=''):
        self.code, self.label, self.detail, self.match, self.ends = code, label, detail, match, ends


class Line:
    def __init__(self, line_id, mark, name, feed='', directions=None):
        self.line_id, self.mark, self.name, self.feed = line_id, mark, name, feed
        self.directions = directions or []


class Station:
    def __init__(self, name, station_id, lat=None, lon=None, lines=None):
        self.name, self.id, self.lat, self.lon = name, station_id, lat, lon
        self.lines = lines or []


def _field(value, what, limit, where):
    value = '' if value is None else str(value)
    if '\t' in value or '\n' in value or '\r' in value:
        raise ValueError('%s: %s holds a tab or line break' % (where, what))
    if len(value.encode('utf-8')) > limit:
        raise ValueError('%s: %s is %d bytes, over %d: %r' % (where, what, len(value.encode('utf-8')), limit, value))
    return value


def write(path, system_key, stations, built=None):
    """Writes the stations (sorted here) and returns (station count, bytes). Raises ValueError on a bad field."""
    built = built or datetime.date.today().isoformat()
    rows = []
    for st in sorted(stations, key=lambda s: (fold(s.name), s.id)):
        where = '%s/%s' % (system_key, st.name)
        if not st.lines:
            raise ValueError(where + ': no lines')
        key = fold(st.name)
        if not key:
            raise ValueError(where + ': empty search key')
        marks = ' '.join(dict.fromkeys(l.mark for l in st.lines))
        lat = '' if st.lat is None else '%.4f' % st.lat
        lon = '' if st.lon is None else '%.4f' % st.lon
        rows.append('\t'.join(['S', _field(st.name, 'name', LIMITS['name'], where),
                               _field(st.id, 'id', LIMITS['id'], where), lat, lon, marks, key]))
        for ln in st.lines:
            if not re.fullmatch(r'[A-Z0-9&]{1,4}', ln.mark or ''):
                raise ValueError('%s: mark %r is not 1-4 capitals or digits' % (where, ln.mark))
            if not ln.directions:
                raise ValueError('%s: line %r has no directions' % (where, ln.name))
            rows.append('\t'.join(['L', _field(ln.line_id, 'line id', LIMITS['line_id'], where), ln.mark,
                                   _field(ln.name, 'line name', LIMITS['line_name'], where),
                                   _field(ln.feed, 'feed', LIMITS['feed'], where)]))
            codes = set()
            for d in ln.directions:
                if d.code in codes:
                    raise ValueError('%s: line %r repeats direction code %r' % (where, ln.name, d.code))
                codes.add(d.code)
                rows.append('\t'.join(['D', _field(d.code, 'code', LIMITS['code'], where),
                                       _field(d.label, 'label', LIMITS['label'], where),
                                       _field(d.detail, 'detail', LIMITS['detail'], where),
                                       _field(d.match, 'match', LIMITS['match'], where),
                                       _field(d.ends, 'ends', LIMITS['ends'], where)]))
    head = '\t'.join(['CFSTN', '1', system_key, built, str(len(stations))])
    data = ('\n'.join([head] + rows) + '\n').encode('utf-8')
    with open(path, 'wb') as f:
        f.write(data)
    return len(stations), len(data)


def read(path):
    """Reads a file back: (system key, built, [Station]). Raises ValueError when it is not well formed."""
    stations = []
    with open(path, encoding='utf-8', newline='\n') as f:
        head = f.readline().rstrip('\n').split('\t')
        if len(head) != 5 or head[0] != 'CFSTN' or head[1] != '1':
            raise ValueError('not a CFSTN 1 file')
        for n, raw in enumerate(f, 2):
            p = raw.rstrip('\n').split('\t')
            if p[0] == 'S' and len(p) == 7:
                stations.append(Station(p[1], p[2], float(p[3]) if p[3] else None, float(p[4]) if p[4] else None))
            elif p[0] == 'L' and len(p) == 5 and stations:
                stations[-1].lines.append(Line(p[1], p[2], p[3], p[4]))
            elif p[0] == 'D' and len(p) == 6 and stations and stations[-1].lines:
                stations[-1].lines[-1].directions.append(Direction(p[1], p[2], p[3], p[4], p[5]))
            else:
                raise ValueError('line %d is not well formed' % n)
    if len(stations) != int(head[4]):
        raise ValueError('header says %s stations, file has %d' % (head[4], len(stations)))
    return head[2], head[3], stations
