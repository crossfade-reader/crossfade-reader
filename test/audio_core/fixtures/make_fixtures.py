#!/usr/bin/env python3
"""Builds the tiny AudioCore test fixtures. Run through make_fixtures.sh (it sets up the venv with lameenc).

Every audio fixture carries the same linear chirp (300 Hz -> 3300 Hz over its whole length), so a test can seek
and then check, from the decoded audio alone, which part of the file it landed in.
"""
import math
import struct
import subprocess
import sys
import wave
import zlib

OUT = sys.argv[1]
TMP = sys.argv[2]
F0, F1 = 300.0, 3300.0


def sweep_wav(path, rate, ch, dur):
    n = int(rate * dur)
    w = wave.open(path, 'wb')
    w.setnchannels(ch)
    w.setsampwidth(2)
    w.setframerate(rate)
    fr = bytearray()
    for i in range(n):
        t = i / rate
        v = int(0.5 * 32767 * math.sin(2 * math.pi * (F0 * t + (F1 - F0) * t * t / (2 * dur))))
        for c in range(ch):
            fr += struct.pack('<h', v if c == 0 else int(v * 0.7))
    w.writeframes(bytes(fr))
    w.close()


def run(*a):
    subprocess.run(a, check=True)


def write(name, data):
    with open(f'{OUT}/{name}', 'wb') as f:
        f.write(data)
    print(f'{name}: {len(data)} bytes')


# ---- cover images -----------------------------------------------------------------------------------------
def make_png():
    w = h = 8
    raw = b''.join(b'\x00' + bytes([(x * 32) & 255, (y * 32) & 255, 128] * 1) * 1 for y in range(h) for x in range(1))
    rows = b''
    for y in range(h):
        rows += b'\x00' + b''.join(bytes([x * 32, y * 32, 128]) for x in range(w))

    def chunk(t, d):
        c = struct.pack('>I', len(d)) + t + d
        return c + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + \
        chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b'')


PNG = make_png()
write('cover.png', PNG)
open(f'{TMP}/cover.png', 'wb').write(PNG)
run('sips', '-s', 'format', 'jpeg', '-s', 'formatOptions', '40', f'{TMP}/cover.png', '--out', f'{TMP}/cover.jpg')
JPG = open(f'{TMP}/cover.jpg', 'rb').read()
assert JPG[:2] == b'\xff\xd8'
write('cover.jpg', JPG)


# ---- MP3 ---------------------------------------------------------------------------------------------------
def lame(rate, ch, kbps, wav):
    import lameenc
    w = wave.open(wav)
    pcm = w.readframes(w.getnframes())
    e = lameenc.Encoder()
    e.set_bit_rate(kbps)
    e.set_in_sample_rate(rate)
    e.set_out_sample_rate(rate)  # otherwise LAME may pick a lower rate for low bitrates
    e.set_channels(ch)
    e.set_quality(2)
    return e.encode(pcm) + e.flush()


def mp3_frames(data):
    """Returns [(offset, size)] of the frames in a header-only CBR stream."""
    br1 = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0]
    br2 = [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0]
    rates = [44100, 48000, 32000]
    out = []
    pos = 0
    while pos + 4 <= len(data):
        h = data[pos:pos + 4]
        assert h[0] == 0xFF and (h[1] & 0xE0) == 0xE0, pos
        ver = (h[1] >> 3) & 3
        mpeg1 = ver == 3
        br = (br1 if mpeg1 else br2)[h[2] >> 4]
        sr = rates[(h[2] >> 2) & 3] // (1 if mpeg1 else (2 if ver == 2 else 4))
        size = (144 if mpeg1 else 72) * br * 1000 // sr + ((h[2] >> 1) & 1)
        if pos + size > len(data):
            break
        out.append((pos, size))
        pos += size
    return out


def syncsafe(n):
    return bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])


def id3_frame(fid, payload):
    return fid + struct.pack('>I', len(payload)) + b'\x00\x00' + payload


def u16(s):
    return b'\x01\xff\xfe' + s.encode('utf-16-le') + b'\x00\x00'


def lat1(s):
    return b'\x00' + s.encode('latin-1') + b'\x00'


def id3v23(frames):
    body = b''.join(frames)
    return b'ID3\x03\x00\x00' + syncsafe(len(body)) + body


def chap(eid, start_ms, end_ms, title):
    sub = id3_frame(b'TIT2', u16(title))
    return id3_frame(b'CHAP', eid.encode() + b'\x00' + struct.pack('>IIII', start_ms, end_ms, 0xFFFFFFFF, 0xFFFFFFFF) + sub)


def xing_frame(first_hdr, nframes, audio_bytes_without_xing, sizes):
    h = first_hdr
    size = sizes[0]
    f = bytearray(size)
    f[0:4] = h
    mpeg1 = ((h[1] >> 3) & 3) == 3
    mono = (h[3] >> 6) == 3
    side = (17 if mono else 32) if mpeg1 else (9 if mono else 17)
    o = 4 + side
    total = size + audio_bytes_without_xing
    toc = bytearray(100)
    for i in range(100):
        k = int(i / 100 * nframes)
        pos = size + sum(sizes[:k])
        toc[i] = min(255, int(pos / total * 256))
    f[o:o + 4] = b'Xing'
    f[o + 4:o + 8] = struct.pack('>I', 7)
    f[o + 8:o + 12] = struct.pack('>I', nframes)
    f[o + 12:o + 16] = struct.pack('>I', total)
    f[o + 16:o + 116] = toc
    return bytes(f)


sweep_wav(f'{TMP}/s44.wav', 44100, 2, 1.6)
mp3 = lame(44100, 2, 64, f'{TMP}/s44.wav')
frames = mp3_frames(mp3)
sizes = [s for _, s in frames]
audio = mp3[:frames[-1][0] + frames[-1][1]]
xf = xing_frame(audio[:4], len(frames), len(audio), sizes)
tag = id3v23([
    id3_frame(b'TIT2', u16('Sweep étude ☃')),
    id3_frame(b'TPE1', lat1('José Muñoz')),
    id3_frame(b'TPE2', b'\x03' + 'Various Chirps'.encode() + b'\x00'),
    id3_frame(b'TALB', lat1('Chirp Sessions')),
    id3_frame(b'TRCK', lat1('3/12')),
    id3_frame(b'TPOS', lat1('1/2')),
    id3_frame(b'TYER', lat1('2019')),
    id3_frame(b'TCON', lat1('(17)')),
    id3_frame(b'APIC', b'\x00image/jpeg\x00\x03\x00' + JPG),
    chap('ch1', 0, 600, 'Intro'),
    chap('ch2', 600, 1100, 'Middle é'),
    chap('ch3', 1100, 1600, 'End'),
])
write('tagged_xing_44k_st.mp3', tag + xf + audio)

sweep_wav(f'{TMP}/s22.wav', 22050, 1, 1.6)
m22 = lame(22050, 1, 24, f'{TMP}/s22.wav')
f22 = mp3_frames(m22)
m22 = m22[:f22[-1][0] + f22[-1][1]]


def field(s, n):
    return s.encode('latin-1')[:n].ljust(n, b'\x00')


v1 = b'TAG' + field('Mono Chirp', 30) + field('Test Artist', 30) + field('Test Album', 30) + b'1999' + \
    field('', 28) + b'\x00' + bytes([7]) + bytes([13])
write('cbr_22k_mono_v1.mp3', m22 + v1)

# ---- MP4 builder -------------------------------------------------------------------------------------------
CONTAINERS = {b'moov', b'trak', b'mdia', b'minf', b'stbl', b'udta', b'tref', b'dinf'}


class A:
    def __init__(self, t, data=b'', children=None):
        self.t, self.data, self.children = t, data, children
        self.offsets = None   # stco/co64 payload
        self.co64 = False
        self.rel2 = False     # offsets relative to the appended text mdat

    def ser(self, shift, base2):
        if self.offsets is not None:
            offs = [o + (base2 if self.rel2 else shift) for o in self.offsets]
            if self.co64:
                body = struct.pack('>II', 0, len(offs)) + b''.join(struct.pack('>Q', o) for o in offs)
            else:
                body = struct.pack('>II', 0, len(offs)) + b''.join(struct.pack('>I', o) for o in offs)
        elif self.children is not None:
            body = self.data + b''.join(c.ser(shift, base2) for c in self.children)
        else:
            body = self.data
        return struct.pack('>I4s', len(body) + 8, self.t) + body

    def find(self, t):
        for c in self.children or []:
            if c.t == t:
                return c
        return None


def parse(d, pos, end):
    out = []
    while pos + 8 <= end:
        sz, t = struct.unpack('>I4s', d[pos:pos + 8])
        body = d[pos + 8:pos + sz]
        if t in CONTAINERS:
            a = A(t, children=parse(d, pos + 8, pos + sz))
        elif t in (b'stco', b'co64'):
            a = A(t)
            n = struct.unpack('>I', body[4:8])[0]
            if t == b'stco':
                a.offsets = list(struct.unpack(f'>{n}I', body[8:8 + 4 * n]))
            else:
                a.offsets = list(struct.unpack(f'>{n}Q', body[8:8 + 8 * n]))
                a.co64 = True
        else:
            a = A(t, body)
        out.append(a)
        pos += sz
    return out


def load_m4(path):
    d = open(path, 'rb').read()
    top = []
    pos = 0
    while pos + 8 <= len(d):
        sz, t = struct.unpack('>I4s', d[pos:pos + 8])
        raw = d[pos:pos + sz]
        if t == b'moov':
            top.append(A(t, children=parse(d, pos + 8, pos + sz)))
        else:
            top.append(('raw', t, raw))
        pos += sz
    return top


def assemble(top, moov_last=False, extra_mdat=None):
    ftyp = next(x[2] for x in top if isinstance(x, tuple) and x[1] == b'ftyp')
    mdat = next(x[2] for x in top if isinstance(x, tuple) and x[1] == b'mdat')
    moov = next(x for x in top if isinstance(x, A))
    # original mdat payload offset convention: chunk offsets in the source point into the original file,
    # where mdat started at src_mdat_start; we store them relative to that start by the caller (see rebase).
    mdat_start_guess = len(ftyp) + (0 if moov_last else len(moov.ser(0, 0)))
    for _ in range(2):
        shift = mdat_start_guess
        m = moov.ser(shift, 0)
        mdat_start_guess = len(ftyp) + (0 if moov_last else len(m))
    shift = mdat_start_guess
    # text mdat is placed after the original mdat (before moov when moov_last)
    if moov_last:
        base2 = len(ftyp) + len(mdat) + 8
        m = moov.ser(shift, base2)
        return ftyp + mdat + (extra_mdat or b'') + m
    base2 = len(ftyp) + len(moov.ser(shift, 0)) + len(mdat) + 8
    m = moov.ser(shift, base2)
    return ftyp + m + mdat + (extra_mdat or b'')


def rebase(top):
    """Make the chunk offsets relative to the start of the original mdat payload-including-header."""
    mdat_pos = 0
    pos = 0
    for x in top:
        if isinstance(x, tuple):
            if x[1] == b'mdat':
                mdat_pos = pos
            pos += len(x[2])
        else:
            pos += len(x.ser(0, 0))
    for trak in [c for c in next(x for x in top if isinstance(x, A)).children if c.t == b'trak']:
        stbl = trak.find(b'mdia').find(b'minf').find(b'stbl')
        for t in (b'stco', b'co64'):
            s = stbl.find(t)
            if s:
                s.offsets = [o - mdat_pos for o in s.offsets]


def data_atom(dtype, payload):
    return struct.pack('>I4sII', 16 + len(payload), b'data', dtype, 0) + payload


def item(t, dtype, payload):
    d = data_atom(dtype, payload)
    return A(t, children=None, data=struct.pack('>I', 0)[:0] + d)


def ilst_item(t, dtype, payload):
    return A(t, data=data_atom(dtype, payload))


def tags_udta():
    items = [
        ilst_item(b'\xa9nam', 1, 'Sweep étude'.encode()),
        ilst_item(b'\xa9ART', 1, 'José Muñoz'.encode()),
        ilst_item(b'aART', 1, b'Various Chirps'),
        ilst_item(b'\xa9alb', 1, b'Chirp Sessions'),
        ilst_item(b'\xa9gen', 1, b'Test'),
        ilst_item(b'\xa9day', 1, b'2021-05-04'),
        ilst_item(b'trkn', 0, struct.pack('>HHHH', 0, 5, 9, 0)),
        ilst_item(b'disk', 0, struct.pack('>HHH', 0, 1, 2)),
        ilst_item(b'covr', 13, JPG),
    ]
    ilst = A(b'ilst', children=items)
    hdlr = A(b'hdlr', struct.pack('>I4s4sIII', 0, b'', b'mdir', 0, 0, 0) + b'\x00')
    meta = A(b'meta', data=struct.pack('>I', 0), children=[hdlr, ilst])
    return A(b'udta', children=[meta])


def chpl_atom(chs):
    body = struct.pack('>I', 0x01000000) + struct.pack('>I', 0) + bytes([len(chs)])
    for ms, title in chs:
        tb = title.encode()
        body += struct.pack('>Q', ms * 10000) + bytes([len(tb)]) + tb
    return A(b'chpl', body)


def replace_udta(moov, udta):
    moov.children = [c for c in moov.children if c.t != b'udta'] + [udta]


def co64_convert(moov):
    for trak in [c for c in moov.children if c.t == b'trak']:
        stbl = trak.find(b'mdia').find(b'minf').find(b'stbl')
        s = stbl.find(b'stco')
        if s:
            s.t = b'co64'
            s.co64 = True


def qt_chapter_track(audio_track_id, chs, total_ms):
    tid = audio_track_id + 1
    texts = [struct.pack('>H', len(t.encode())) + t.encode() for _, t in chs]
    # two samples in the first chunk, the rest in their own chunks (exercises stsc runs)
    chunks = [[0, 1], [2]] if len(texts) >= 3 else [[i] for i in range(len(texts))]
    payload = b''
    offs, sizes = [], []
    for ch in chunks:
        offs.append(len(payload))
        for i in ch:
            payload += texts[i]
            sizes.append(len(texts[i]))
    stts = struct.pack('>II', 0, len(chs))
    for i, (ms, _) in enumerate(chs):
        nxt = chs[i + 1][0] if i + 1 < len(chs) else total_ms
        stts += struct.pack('>II', 1, nxt - ms)
    stsc_entries = [(1, 2, 1), (2, 1, 1)] if len(texts) >= 3 else [(1, 1, 1)]
    stsc = struct.pack('>II', 0, len(stsc_entries)) + b''.join(struct.pack('>III', *e) for e in stsc_entries)
    stsz = struct.pack('>III', 0, 0, len(sizes)) + b''.join(struct.pack('>I', s) for s in sizes)
    stco = A(b'stco')
    stco.offsets = offs
    stco.rel2 = True
    stsd = struct.pack('>II', 0, 1) + struct.pack('>I4s6xH', 16 + 43, b'text', 1) + bytes(43)
    stbl = A(b'stbl', children=[A(b'stsd', stsd), A(b'stts', stts), A(b'stsc', stsc), A(b'stsz', stsz), stco])
    minf = A(b'minf', children=[stbl])
    mdhd = A(b'mdhd', struct.pack('>IIIIHH', 0, 0, 0, 1000, total_ms, 0) if False else
             struct.pack('>I', 0) + struct.pack('>IIII', 0, 0, 1000, total_ms) + struct.pack('>HH', 0x55C4, 0))
    hdlr = A(b'hdlr', struct.pack('>I4s4sIII', 0, b'', b'text', 0, 0, 0) + b'\x00')
    mdia = A(b'mdia', children=[mdhd, hdlr, minf])
    tkhd = A(b'tkhd', struct.pack('>IIIII', 0x0000000F, 0, 0, tid, 0) + struct.pack('>I', total_ms) + bytes(60))
    return A(b'trak', children=[tkhd, mdia]), payload, tid


def audio_track_id(moov):
    for trak in [c for c in moov.children if c.t == b'trak']:
        tk = trak.find(b'tkhd')
        return struct.unpack('>I', tk.data[12:16])[0] if tk.data[0] == 0 else struct.unpack('>I', tk.data[20:24])[0]


def make_m4(src, name, tags=False, chpl=None, qt=None, co64=False, moov_last=False):
    top = load_m4(src)
    rebase(top)
    moov = next(x for x in top if isinstance(x, A))
    # drop the encoder's free atom; the sizes are recomputed
    top = [x for x in top if not (isinstance(x, tuple) and x[1] == b'free')]
    if tags or chpl:
        ud = tags_udta() if tags else A(b'udta', children=[])
        if chpl:
            ud.children.append(chpl_atom(chpl))
        replace_udta(moov, ud)
    if co64:
        co64_convert(moov)
    extra = None
    if qt:
        atid = audio_track_id(moov)
        trak, payload, tid = qt_chapter_track(atid, qt, 1600)
        audio = [c for c in moov.children if c.t == b'trak'][0]
        audio.children.insert(1, A(b'tref', children=[A(b'chap', struct.pack('>I', tid))]))
        moov.children.append(trak)
        extra = struct.pack('>I4s', len(payload) + 8, b'mdat') + payload
    write(name, assemble(top, moov_last, extra))


def afc(wav, out, fmt, *args):
    # fmt = (container, codec@rate); the explicit rate stops afconvert from resampling low-bitrate encodes
    run('afconvert', '-f', fmt[0], '-d', fmt[1], *args, wav, out)


afc(f'{TMP}/s44.wav', f'{TMP}/a.m4a', ('m4af', 'aac@44100'), '-b', '64000')
make_m4(f'{TMP}/a.m4a', 'sweep_44k_st.m4a', tags=True)
afc(f'{TMP}/s22.wav', f'{TMP}/b.m4a', ('m4af', 'aac@22050'), '-b', '32000')
make_m4(f'{TMP}/b.m4a', 'sweep_22k_mono_moovlast.m4a', moov_last=True)
afc(f'{TMP}/s44.wav', f'{TMP}/he.m4a', ('m4af', 'aach@44100'), '-b', '48000')
make_m4(f'{TMP}/he.m4a', 'he_aac_44k_st.m4a')
CH = [(0, 'Opening'), (600, 'Second é part'), (1100, 'Closing')]
make_m4(f'{TMP}/a.m4a', 'book_chpl.m4b', chpl=CH, co64=True)
make_m4(f'{TMP}/a.m4a', 'book_qt.m4b', qt=CH)

# ---- FLAC --------------------------------------------------------------------------------------------------
def flac_with_tags(src, name, comments, pictures):
    d = open(src, 'rb').read()
    assert d[:4] == b'fLaC'
    pos = 4
    blocks = []
    while True:
        h = d[pos]
        n = int.from_bytes(d[pos + 1:pos + 4], 'big')
        blocks.append((h & 0x7F, d[pos + 4:pos + 4 + n]))
        pos += 4 + n
        if h & 0x80:
            break
    audio = d[pos:]
    keep = [b for b in blocks if b[0] == 0]
    vend = b'AudioCore fixtures'
    vc = struct.pack('<I', len(vend)) + vend + struct.pack('<I', len(comments))
    for c in comments:
        cb = c.encode()
        vc += struct.pack('<I', len(cb)) + cb
    keep.append((4, vc))
    for ptype, mime, img in pictures:
        pic = struct.pack('>I', ptype) + struct.pack('>I', len(mime)) + mime + struct.pack('>I', 0) + \
            struct.pack('>IIII', 8, 8, 24, 0) + struct.pack('>I', len(img)) + img
        keep.append((6, pic))
    out = b'fLaC'
    for i, (t, body) in enumerate(keep):
        last = 0x80 if i == len(keep) - 1 else 0
        out += bytes([t | last]) + len(body).to_bytes(3, 'big') + body
    write(name, out + audio)


sweep_wav(f'{TMP}/f22.wav', 22050, 1, 1.0)
run('afconvert', '-f', 'flac', '-d', 'flac', f'{TMP}/f22.wav', f'{TMP}/f22.flac')
flac_with_tags(f'{TMP}/f22.flac', 'tagged_22k_mono.flac',
               ['TITLE=Sweep étude', 'artist=José Muñoz', 'ALBUMARTIST=Various Chirps', 'ALBUM=Chirp Sessions',
                'GENRE=Test', 'DATE=2020-02-03', 'TRACKNUMBER=4/10', 'DISCNUMBER=2'],
               [(0, b'image/png', PNG), (3, b'image/jpeg', JPG)])
sweep_wav(f'{TMP}/f44.wav', 44100, 2, 0.3)
run('afconvert', '-f', 'flac', '-d', 'flac', f'{TMP}/f44.wav', f'{TMP}/f44.flac')
write('sweep_44k_st.flac', open(f'{TMP}/f44.flac', 'rb').read())
