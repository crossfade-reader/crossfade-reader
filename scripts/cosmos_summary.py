"""Deterministic horoscope summarizer (FreeAstroAPI daily personal V3): the reference lib/Cosmos/CosmosSummary
follows, in every language that has phrases.

Turns one day's response into:
  - blurbs:    1-2 lines for the Home tiles, longest first
  - paragraph: 3-5 sentences for the reading page
  - tip:       one practical line, trimmed from the API's own supporting tips (English, as sent)
  - condensed: one line per transit (boilerplate opener stripped)

Nothing here understands prose. It reads the response's labels (tags, aspect types, planets, scores), groups
transits by the topics their tags, natal points and transiting bodies map to, and fills short hand-written phrases.
The language-free tables are below (tag -> topic, point -> topic, aspect -> tone, score bands); the phrases and each
language's joining rules (how an opener and an advice join, how the theme word goes in, what is lowered after a
connector) are in lib/Cosmos/summary/<language>.yaml. Choices among variants are seeded by the date, so a day always
reads the same and days differ.

Usage: python3 scripts/cosmos_summary.py [response.json ...]
       (default: the sample + variants, written to test/cosmos for the C++ tests, every language)
       python3 scripts/cosmos_summary.py --render <dir>   (the sample days in every language, to read)
"""
import hashlib
import json
import os
import re
import sys
from datetime import datetime, timedelta, timezone

# ---------------------------------------------------------------- tables
# Tag -> topic. Unknown tags are ignored (the fallback covers a day of them).
TAG_TOPIC = {
    # communication
    'communication': 'words', 'dialogue': 'words', 'listening': 'words', 'debate': 'words',
    'misunderstandings': 'words', 'clarity': 'words', 'mental-clarity': 'words',
    'writing': 'words', 'negotiation': 'words',
    # decisions and the mind
    'decision-making': 'mind', 'focus': 'mind', 'planning': 'mind', 'overthinking': 'mind',
    # love and relationships
    'love': 'love', 'romance': 'love', 'affection': 'love', 'relationships': 'love',
    'relationship-tension': 'love', 'commitment': 'love', 'emotional-distance': 'love',
    'intimacy': 'love', 'partnership': 'love',
    # feelings and comfort
    'emotional-needs': 'feelings', 'comfort-seeking': 'feelings', 'self-soothing': 'feelings',
    'mood': 'feelings', 'sensitivity': 'feelings',
    # work and career
    'career': 'work', 'work': 'work', 'ambition': 'work', 'authority': 'work',
    'responsibility': 'work', 'productivity': 'work', 'frustration': 'work',
    # money and worth
    'money': 'money', 'money-stress': 'money', 'finances': 'money', 'spending': 'money',
    'self-worth': 'money', 'resources': 'money',
    # health and energy
    'health': 'energy', 'energy': 'energy', 'vitality': 'energy', 'stress': 'energy',
    'conflict': 'energy', 'drive': 'energy', 'fatigue': 'energy',
    # home and family
    'home': 'home', 'family': 'home', 'roots': 'home', 'nesting': 'home',
    # creativity and play
    'creativity': 'create', 'play': 'create', 'self-expression': 'create', 'joy': 'create',
    # change and intensity
    'intensity': 'change', 'deep-change': 'change', 'shadow-work': 'change',
    'power-dynamics': 'change', 'transformation': 'change', 'endings': 'change',
    # growth and opportunity
    'growth': 'growth', 'opportunity': 'growth', 'confidence': 'growth', 'mentors': 'growth',
    'luck': 'growth', 'generosity': 'growth',
    # rest and reflection
    'rest': 'rest', 'dreams': 'rest', 'reflection': 'rest', 'solitude': 'rest',
    'intuition': 'rest', 'retreat': 'rest',
    # boundaries
    'boundaries': 'limits', 'relationship-boundaries': 'limits', 'patience': 'limits',
    'discipline': 'limits', 'structure': 'limits',
    # travel and learning
    'travel': 'travel', 'travel-plans': 'travel', 'learning': 'travel', 'publishing': 'travel',
    'teaching': 'travel', 'study': 'travel',
}

# Natal point or transiting body -> topic. Every transit names both, so a day
# with tags the bank does not know still has topics. The natal point is the
# stronger signal (what is touched); the transiting body adds its colour.
POINT_TOPIC = {
    'sun': 'self', 'moon': 'feelings', 'mercury': 'words', 'venus': 'love', 'mars': 'energy',
    'jupiter': 'growth', 'saturn': 'limits', 'uranus': 'change', 'neptune': 'rest', 'pluto': 'change',
    'chiron': 'feelings', 'lilith': 'change', 'mean_lilith': 'change',
    'true_node': 'path', 'mean_node': 'path', 'north_node': 'path', 'south_node': 'path', 'node': 'path',
    'ascendant': 'self', 'asc': 'self', 'descendant': 'love', 'dsc': 'love',
    'midheaven': 'work', 'mc': 'work', 'imum_coeli': 'home', 'ic': 'home',
}
NATAL_WEIGHT = 1.0
TRANSIT_WEIGHT = 0.5

# Aspect -> tone. Conjunctions intensify, oppositions pull two ways, squares
# rub, trines and sextiles flow.
ASPECT_TONE = {
    'conjunction': 'intense', 'opposition': 'tension', 'square': 'tension',
    'trine': 'ease', 'sextile': 'ease', 'quincunx': 'tension',
}

# The phrases and the joining rules, one file a language: lib/Cosmos/summary/<language>.yaml (english.yaml is the
# reference; the file names are those of lib/I18n/translations).
TOPICS = ['words', 'mind', 'love', 'feelings', 'work', 'money', 'energy', 'home', 'create', 'change', 'growth', 'rest',
          'limits', 'travel', 'path', 'self']
TONES = ['ease', 'tension', 'intense']
NOTE_PLANETS = ['moon', 'saturn', 'jupiter', 'pluto']
# Score categories (the API's names) as SCORE_WORD keys; overall is not woven in.
SCORE_KEYS = ['love', 'career', 'money', 'health']
HIGH = 70
LOW = 35
# Variants of each list (every language has as many as English).
LISTS = {'SECOND': 3, 'THIRD_EASE': 2, 'THIRD_OTHER': 2, 'SCORE_BOTH': 2, 'SCORE_HIGH': 2, 'SCORE_HIGH_CAUTION': 2,
         'SCORE_LOW': 2, 'SCORE_NONE': 1, 'HOME_HIGH': 2, 'HOME_LOW': 1, 'FALLBACK_LINE': 2, 'FALLBACK_PARA': 2}
RULES = ['RULE_LINE_ADVICE_TAIL', 'RULE_LINE_ADVICE', 'RULE_LINE_TAIL', 'RULE_LINE', 'RULE_ADVICE_PAIR', 'RULE_LIST',
         'RULE_LIST_LAST', 'RULE_VERB_ONE', 'RULE_VERB_MANY', 'RULE_TODAY', 'RULE_LOWER_AFTER_CONNECTOR',
         'RULE_THEME_LOWER', 'RULE_TURKIC_I']
FLAGS = ['RULE_LOWER_AFTER_CONNECTOR', 'RULE_THEME_LOWER', 'RULE_TURKIC_I']

HERE = os.path.dirname(os.path.abspath(__file__))
PHRASES_DIR = os.path.join(HERE, '..', 'lib', 'Cosmos', 'summary')
I18N_DIR = os.path.join(HERE, '..', 'lib', 'I18n', 'translations')
YAML_LINE = re.compile(r'^([A-Za-z_]\w*)\s*:\s*"(.*)"$')


def phrase_keys():
    """Every phrase key, in the order the C++ table numbers them."""
    keys = []
    for name in ('HOME_LINE', 'HOME_ADVICE', 'PARA'):
        keys += [f'{name}_{t.upper()}_{tone.upper()}_{i}' for t in TOPICS for tone in TONES for i in (1, 2)]
    keys += [f'HOME_EASE_{t.upper()}_{i}' for t in TOPICS for i in (1, 2)]
    keys += [f'PLANET_NOTE_{p.upper()}_{i}' for p in NOTE_PLANETS for i in (1, 2)]
    for name, n in LISTS.items():
        keys += [f'{name}_{i}' for i in range(1, n + 1)]
    keys += [f'SCORE_WORD_{k.upper()}' for k in SCORE_KEYS]
    return keys + RULES


def read_yaml(path):
    """KEY: "value" lines, as scripts/gen_i18n.py reads them (\\, \" and \n escapes)."""
    out = {}
    for n, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.rstrip('\n')
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        m = YAML_LINE.match(line)
        if not m:
            raise ValueError(f'{path}:{n}: bad line: {line!r}')
        if m.group(1) in out:
            raise ValueError(f'{path}:{n}: {m.group(1)} twice')
        out[m.group(1)] = m.group(2).replace('\\"', '"').replace('\\n', '\n').replace('\\\\', '\\')
    return out


PLACEHOLDER = re.compile(r'\{[a-z]+\}')


def check_language(name, data, english):
    """Every key, no others, the same {pieces} as English (any order), yes/no flags, a blob that fits."""
    problems = []
    keys = phrase_keys()
    for k in keys:
        if k not in data:
            problems.append(f'{name}: no {k}')
    for k in data:
        if not k.startswith('_') and k not in keys:
            problems.append(f'{name}: unknown key {k}')
    whole = '{advice}' not in data.get('RULE_LINE_ADVICE', '{advice}')
    for k in keys:
        if k not in data:
            continue
        if sorted(PLACEHOLDER.findall(data[k])) != sorted(PLACEHOLDER.findall(english[k])):
            problems.append(f'{name}: {k} has {PLACEHOLDER.findall(data[k])}, English {PLACEHOLDER.findall(english[k])}')
        empty_ok = k == 'RULE_TODAY' or (whole and k.startswith('HOME_ADVICE_'))
        if not data[k] and not empty_ok:
            problems.append(f'{name}: {k} is empty')
    for k in FLAGS:
        if data.get(k) not in ('yes', 'no'):
            problems.append(f'{name}: {k} must be yes or no')
    if not data.get('_language_code'):
        problems.append(f'{name}: no _language_code')
    return problems


def load_lang(name='english'):
    """A language's tables, as the summarizer reads them. The file name is the language's file in
    lib/I18n/translations ('spanish'); 'english' is the reference."""
    english = read_yaml(os.path.join(PHRASES_DIR, 'english.yaml'))
    data = english if name == 'english' else read_yaml(os.path.join(PHRASES_DIR, f'{name}.yaml'))
    problems = check_language(name, data, english)
    if problems:
        raise ValueError('\n'.join(problems))
    lang = {'name': name, 'code': data['_language_code'], 'raw': data}
    for table in ('HOME_LINE', 'HOME_ADVICE', 'PARA'):
        lang[table] = {t: {tone: [data[f'{table}_{t.upper()}_{tone.upper()}_{i}'] for i in (1, 2)] for tone in TONES}
                       for t in TOPICS}
    lang['HOME_EASE'] = {t: [data[f'HOME_EASE_{t.upper()}_{i}'] for i in (1, 2)] for t in TOPICS}
    lang['PLANET_NOTE'] = {p: [data[f'PLANET_NOTE_{p.upper()}_{i}'] for i in (1, 2)] for p in NOTE_PLANETS}
    for list_name, n in LISTS.items():
        lang[list_name] = [data[f'{list_name}_{i}'] for i in range(1, n + 1)]
    lang['SCORE_WORD'] = {k: data[f'SCORE_WORD_{k.upper()}'] for k in SCORE_KEYS}
    for rule in RULES:
        lang[rule] = data[rule]
    lang['turkic'] = data['RULE_TURKIC_I'] == 'yes'
    # The horoscope vocabulary of the UI language (src/crossfade/cosmos/CosmosVocab): theme words.
    i18n = os.path.join(I18N_DIR, f'{name}.yaml')
    words = read_yaml(i18n) if os.path.exists(i18n) else {}
    has_vocab = name != 'english' and words.get('STR_HORO_VOCAB', 'en') != 'en'
    lang['words'] = {k[len('STR_HORO_K_'):].lower(): v for k, v in words.items()
                     if has_vocab and k.startswith('STR_HORO_K_')}
    return lang


def languages():
    """The languages with a phrase file, English first."""
    names = sorted(f[:-5] for f in os.listdir(PHRASES_DIR) if f.endswith('.yaml') and f != 'english.yaml')
    return ['english'] + names


ENGLISH = None  # load_lang('english'), on first use

OPENERS = re.compile(r'^(When this (influence|period|transit) is active|During this (period|transit|time)|'
                     r'While this (influence|transit) lasts|At this time),\s*', re.I)

GLYPH = {'sun': '☉', 'moon': '☽', 'mercury': '☿', 'venus': '♀', 'mars': '♂',
         'jupiter': '♃', 'saturn': '♄', 'uranus': '♅', 'neptune': '♆', 'pluto': '♇',
         'conjunction': '☌', 'opposition': '☍', 'trine': '△', 'square': '□',
         'sextile': '⚹'}
SIGN_GLYPH = {s: chr(0x2648 + i) for i, s in enumerate(
    'aries taurus gemini cancer leo virgo libra scorpio sagittarius capricorn aquarius pisces'.split())}


# ---------------------------------------------------------------- logic
def seed_of(date):
    return int(hashlib.md5(date.encode()).hexdigest()[:8], 16)


def pick(options, seed, salt=0):
    return options[(seed + salt * 7919) % len(options)]


# First-letter case as lib/Cosmos/CosmosCase.cpp does it (the same letters, so the C++ port matches byte for byte):
# ASCII, Latin-1, Latin Extended-A, some of Latin Extended-B and Additional (Romanian, Azerbaijani, Vietnamese),
# Cyrillic. turkic: i and I as in Turkish.
CASE_PAIRS = [(0x0100, 0x012F, True), (0x0132, 0x0137, True), (0x0139, 0x0148, False), (0x014A, 0x0177, True),
              (0x0179, 0x017E, False), (0x01A0, 0x01A1, True), (0x01AF, 0x01B0, False), (0x0218, 0x021B, True),
              (0x0460, 0x0481, True), (0x048A, 0x04BF, True), (0x04C1, 0x04CE, False), (0x04D0, 0x04FF, True),
              (0x1E00, 0x1E95, True), (0x1EA0, 0x1EFF, True)]


def _paired(cp, want_lower):
    for lo, hi, even_upper in CASE_PAIRS:
        if lo <= cp <= hi:
            is_upper = ((cp & 1) == 0) == even_upper
            if is_upper == want_lower:
                return cp + 1 if want_lower else cp - 1
            return cp
    return cp


def upper_cp(cp, turkic=False):
    if ord('a') <= cp <= ord('z'):
        return 0x0130 if turkic and cp == ord('i') else cp - 32
    if turkic and cp == 0x0131:
        return ord('I')
    if 0xE0 <= cp <= 0xFE and cp != 0xF7:
        return cp - 32
    if 0x0430 <= cp <= 0x044F:
        return cp - 32
    if 0x0450 <= cp <= 0x045F:
        return cp - 80
    if cp == 0x0259:
        return 0x018F
    return _paired(cp, False)


def lower_cp(cp, turkic=False):
    if ord('A') <= cp <= ord('Z'):
        return 0x0131 if turkic and cp == ord('I') else cp + 32
    if turkic and cp == 0x0130:
        return ord('i')
    if 0xC0 <= cp <= 0xDE and cp != 0xD7:
        return cp + 32
    if 0x0410 <= cp <= 0x042F:
        return cp + 32
    if 0x0400 <= cp <= 0x040F:
        return cp + 80
    if cp == 0x018F:
        return 0x0259
    return _paired(cp, True)


def cap(s, turkic=False):
    return chr(upper_cp(ord(s[0]), turkic)) + s[1:] if s else s


def low1(s, turkic=False):
    return chr(lower_cp(ord(s[0]), turkic)) + s[1:] if s else s


def lower_all(s, turkic=False):
    return ''.join(chr(lower_cp(ord(c), turkic)) for c in s)


def fill(pattern, **pieces):
    """{name} pieces filled; anything else as it stands."""
    return re.sub(r'\{([a-z]+)\}', lambda m: pieces[m.group(1)] if m.group(1) in pieces else m.group(0), pattern)


def join_words(words, lang):
    if len(words) == 1:
        return words[0]
    return lang['RULE_LIST'].join(words[:-1]) + lang['RULE_LIST_LAST'] + words[-1]


def theme_word(theme, lang):
    """The theme in the reading's language where the UI vocabulary has it (CosmosVocab::word), else as sent."""
    word = lang['words'].get(theme.lower()) if lang['name'] != 'english' else None
    if not word:
        return theme
    return cap(word, lang['turkic']) if 'A' <= theme[:1] <= 'Z' else word


def key_of(v):
    # The API sends {"key": "mercury", "label": "Mercury"}.
    return (v.get('key') if isinstance(v, dict) else (v or '')).lower()


def transits_of(data):
    out = []
    for t in data['personal'].get('transits_top', []):
        e = t.get('explanation') or {}
        out.append({
            'planet': key_of(t.get('transit_planet')),
            'natal': key_of(t.get('natal_planet')),
            'aspect': key_of(t.get('aspect')),
            'label': t.get('label', ''),
            'score': float(t.get('score') or 0),
            'exact_at': t.get('exact_at'),
            'main': e.get('main', ''),
            'supporting': e.get('supporting') or [],
            'tags': e.get('tags') or [],
        })
    return out


def condense(main):
    first = re.split(r'(?<=[.!?])\s', OPENERS.sub('', main.strip()), maxsplit=1)[0]
    return cap(first)


def point_topic(key):
    """A natal point's or transiting body's topic ('' when unknown)."""
    key = (key or '').lower()
    if key in POINT_TOPIC:
        return POINT_TOPIC[key]
    return 'path' if 'node' in key else ''


def summarize(resp, lang=None):
    """One day's reading in a language (load_lang(); English by default)."""
    global ENGLISH
    if lang is None:
        ENGLISH = ENGLISH or load_lang('english')
        lang = ENGLISH
    turkic = lang['turkic']
    data = resp['data']
    date = data.get('date') or '2026-11-07'
    seed = seed_of(date)
    trs = transits_of(data)[:5]  # The device keeps the five strongest.

    # Topic weights. Each transit adds its score to the topics its tags hit
    # (more tags on one topic pull harder), to its natal point's topic, and at
    # half weight to its transiting body's topic. The strongest transit on a
    # topic leads it (sets its tone).
    weight, lead, order = {}, {}, []
    own = [{} for _ in trs]  # Each transit's own pull on each topic.

    def add(topic, i, amount):
        if topic not in weight:
            weight[topic] = 0.0
            order.append(topic)
        weight[topic] += amount
        own[i][topic] = own[i].get(topic, 0.0) + amount
        if topic not in lead or trs[i]['score'] > trs[lead[topic]]['score']:
            lead[topic] = i

    for i, t in enumerate(trs):
        hits = {}
        for tag in t['tags']:
            topic = TAG_TOPIC.get(tag)
            if topic:
                hits[topic] = hits.get(topic, 0) + 1
        for topic, n in hits.items():
            add(topic, i, t['score'] * (1 + 0.25 * (n - 1)))
        natal = point_topic(t['natal'])
        if natal:
            add(natal, i, t['score'] * NATAL_WEIGHT)
        body = point_topic(t['planet'])
        if body:
            add(body, i, t['score'] * TRANSIT_WEIGHT)
    ranked = sorted(order, key=lambda k: -weight[k])  # Stable: ties keep first-seen order.

    def tone_of(i):
        return ASPECT_TONE.get(trs[i]['aspect'], 'intense')

    # The day's threads, at most three, each a (topic, transit) pair: the
    # leading topic with the transit that pulls on it hardest, then each other
    # transit in the API's order by its own strongest topic. A transit whose
    # strongest topic is already a thread only reinforces it; it adds its next
    # topic only when that pulls at least half as hard.
    threads = []
    if ranked:
        top = ranked[0]
        threads.append((top, max(range(len(trs)), key=lambda i: (own[i].get(top, 0.0), -i))))
    for i in range(len(trs)):
        if len(threads) == 3:
            break
        if any(i == j for _, j in threads):
            continue
        mine = sorted(own[i], key=lambda k: (-own[i][k], order.index(k)))
        used = {k for k, _ in threads}
        if not mine:
            continue
        if mine[0] not in used:
            threads.append((mine[0], i))
        else:
            spare = next((k for k in mine[1:] if k not in used), None)
            if spare and own[i][spare] >= 0.5 * own[i][mine[0]]:
                threads.append((spare, i))
    tense = sum(1 for i in range(len(trs)) if tone_of(i) == 'tension')
    main_tone = tone_of(threads[0][1]) if threads else None
    # Tone wins over scores: a tense day keeps its caution.
    caution = tense >= 2 or main_tone == 'tension'

    scores = {k: v for k, v in (data.get('scores') or {}).items() if k in SCORE_KEYS}
    highs = sorted([k for k, v in scores.items() if v >= HIGH], key=lambda k: -scores[k])
    lows = sorted([k for k, v in scores.items() if v <= LOW], key=lambda k: scores[k])
    hw = [lang['SCORE_WORD'][k] for k in highs]
    lw = [lang['SCORE_WORD'][k] for k in lows]

    if highs and lows:
        score_s = cap(fill(pick(lang['SCORE_BOTH'], seed, 3), high=join_words(hw, lang), low=join_words(lw, lang)), turkic)
    elif highs:
        table = lang['SCORE_HIGH_CAUTION'] if caution else lang['SCORE_HIGH']
        verb = lang['RULE_VERB_MANY'] if len(hw) > 1 else lang['RULE_VERB_ONE']
        score_s = cap(fill(pick(table, seed, 3), high=join_words(hw, lang), verb=verb), turkic)
    elif lows:
        score_s = cap(fill(pick(lang['SCORE_LOW'], seed, 3), low=join_words(lw, lang)), turkic)
    else:
        score_s = pick(lang['SCORE_NONE'], seed, 3)

    if highs:
        home_score = cap(fill(pick(lang['HOME_HIGH'], seed, 4), high=hw[0]), turkic)
    elif lows:
        home_score = cap(fill(pick(lang['HOME_LOW'], seed, 4), low=lw[0]), turkic)
    else:
        home_score = ''

    theme = (data.get('content') or {}).get('theme') or 'balance'
    # The theme as the reading says it: the language's own word where the vocabulary has it, lowered as it asks.
    said = theme_word(theme, lang)
    if lang['RULE_THEME_LOWER'] == 'yes':
        said = lower_all(said, turkic)
    # The tip: the first transit (strongest first) that has a supporting line.
    tip = ''
    for t in trs:
        if t['supporting'] and t['supporting'][0]:
            tip = cap(re.split(r'[;:—]', t['supporting'][0])[0].strip().rstrip('.')) + '.'
            break

    if not threads:  # Fallback: no transits we know how to read.
        line = cap(fill(pick(lang['FALLBACK_LINE'], seed, 1), theme=said), turkic)
        blurb = fill(lang['RULE_LINE_TAIL'], line=line, tail=home_score) if home_score else fill(lang['RULE_LINE'], line=line)
        blurbs = [blurb, fill(lang['RULE_LINE'], line=line)]
        para = fill(pick(lang['FALLBACK_PARA'], seed, 2), theme=cap(said, turkic), score=score_s)
        main_topic, tone = None, None
    else:
        main_topic = threads[0][0]
        tone = main_tone
        line = pick(lang['HOME_LINE'][main_topic][tone], seed, 1)
        advice = pick(lang['HOME_ADVICE'][main_topic][tone], seed, 2)
        # A second tense thread adds its own advice: "choose one path, and
        # don't overcommit".
        if len(threads) > 1 and tone_of(threads[1][1]) == 'tension' and tone == 'tension':
            advice2 = pick(lang['HOME_ADVICE'][threads[1][0]]['tension'], seed, 9)
            both = fill(lang['RULE_ADVICE_PAIR'], a=advice, b=advice2)
        else:
            both = advice
        # The tail: an easy thread's lift, else the bright (or low) score.
        easy = next((k for k, i in threads[1:] if tone_of(i) == 'ease'), None)
        tail = pick(lang['HOME_EASE'][easy], seed, 10) if easy else home_score
        # Longest first: the screen keeps the first that fits two lines.
        blurbs = []
        full = [fill(lang['RULE_LINE_ADVICE_TAIL'], line=line, advice=both, tail=tail)] if tail else []
        for b in full + [fill(lang['RULE_LINE_ADVICE'], line=line, advice=both),
                         fill(lang['RULE_LINE_ADVICE'], line=line, advice=advice), fill(lang['RULE_LINE'], line=line)]:
            if b not in blurbs:
                blurbs.append(b)
        blurb = blurbs[0]
        sentences = [pick(lang['PARA'][main_topic][tone], seed, 5)]
        note = lang['PLANET_NOTE'].get(trs[threads[0][1]]['planet'])
        if note:
            sentences.append(pick(note, seed, 6))
        for n, (topic, i) in enumerate(threads[1:]):
            tone_n = tone_of(i)
            # The main sentence already said "today"; drop it from the others.
            sentence = pick(lang['PARA'][topic][tone_n], seed, 8 + 3 * n)
            if lang['RULE_TODAY']:
                sentence = sentence.replace(lang['RULE_TODAY'], '', 1)
            if lang['RULE_LOWER_AFTER_CONNECTOR'] == 'yes':
                sentence = low1(sentence, turkic)
            if n == 0:
                connector = pick(lang['SECOND'], seed, 7)
            elif tone_n == 'ease' and caution:
                connector = pick(lang['THIRD_EASE'], seed, 11)
            else:
                connector = pick(lang['THIRD_OTHER'], seed, 11)
            sentences.append(connector + sentence)
        sentences.append(score_s)
        para = ' '.join(sentences)

    return {
        'date': date, 'sign': data.get('sign', ''), 'theme': theme,
        'keywords': (data.get('content') or {}).get('keywords', []),
        'scores': data.get('scores') or {},
        'main_topic': main_topic, 'tone': tone, 'topics': ranked,
        'blurb': blurb, 'blurbs': blurbs, 'home_line': line, 'paragraph': para, 'tip': tip,
        'transits': [dict(t, condensed=condense(t['main'])) for t in trs],
    }


def local_time(iso, offset_hours=-5):
    if not iso:
        return None
    t = datetime.fromisoformat(iso.replace('Z', '+00:00')).astimezone(timezone(timedelta(hours=offset_hours)))
    return t.strftime('%a %-I:%M %p').replace('AM', 'am').replace('PM', 'pm')


# ---------------------------------------------------------------- variants
def variant(base, date, scores, theme, transits):
    r = json.loads(json.dumps(base))
    d = r['data']
    d['date'] = date
    d['scores'] = scores
    d['content'] = {'theme': theme, 'keywords': [theme]}
    d['personal']['transits_top'] = [
        {'transit_planet': {'key': p}, 'natal_planet': {'key': n}, 'aspect': {'key': a}, 'label': f'{cap(p)} {cap(a)} Natal {cap(n)}',
         'score': s, 'exact_at': ex, 'explanation': {'main': m, 'supporting': sup, 'tags': tags}}
        for (p, a, n, s, ex, m, sup, tags) in transits]
    return r


def real_day(base):
    r = variant(base, '2026-11-07', {'overall': 68, 'love': 92, 'career': 55, 'money': 54, 'health': 73},
                'Nurturing', [
        ('sun', 'opposition', 'true_node', 90, '2026-11-08T11:49:00Z',
         'During this period, a spotlight from other people can challenge your sense of direction. Encounters '
         'may feel fated, pressuring you to choose between familiar comfort and a more demanding path forward. '
         'Feedback, invitations, or conflicts can reveal where you’ve been coasting. Let relationships mirror '
         'your priorities, then make one clear commitment aligned with long-term growth.', [], []),
        ('mars', 'opposition', 'jupiter', 85, None,
         'When this influence is active, drive and confidence can surge, making it tempting to '
         'overextend—spending too much, promising too much, or pushing a plan faster than it can hold. Others '
         'may mirror your intensity through competition, critique, or inflated expectations. Aim for bold but '
         'bounded action: choose one priority, set limits, and verify assumptions before escalating.', [], []),
        ('venus', 'trine', 'midheaven', 80, None,
         'Across this window, transiting Venus flows through your natal Midheaven, bringing connection, '
         'attraction, pleasure, values, and mutual consideration into career direction, reputation, visibility, '
         'authority, and public contribution. The flow is supportive, but it still needs intention if you want '
         'the ease to become something concrete. Treat it as a weekly timing signal: lead with tact, name what '
         'you value.', [], [])])
    d = r['data']
    d['sign'] = 'cancer'
    d['content'] = {'theme': 'Nurturing', 'keywords': ['Nurturing', 'emotion', 'intuition']}
    labels = ['Sun Opposition Natal True Node', 'Mars Opposition Natal Jupiter', 'Venus Trine Natal Midheaven']
    for t, label in zip(d['personal']['transits_top'], labels):
        t['label'] = label
    return r


def variants(base):
    return {
        'love-ease': variant(base, '2026-11-12', {'overall': 74, 'love': 88, 'career': 52, 'money': 71, 'health': 60},
                             'Tenderness', [
            ('venus', 'trine', 'moon', 96, '2026-11-12T16:20:00Z',
             'During this period, affection flows easily and small kindnesses feel nourishing. Shared meals, '
             'gentle touch and simple plans bring people closer.',
             ['Invite someone for an unhurried meal.', 'Say thank you out loud; it lands well today.'],
             ['affection', 'emotional-needs', 'romance']),
            ('moon', 'sextile', 'venus', 81, '2026-11-12T21:05:00Z',
             'When this influence is active, your mood softens and you notice beauty in small things.',
             ['Wear or make something you find beautiful.'], ['mood', 'creativity', 'joy'])]),
        'work-friction': variant(base, '2026-11-15', {'overall': 41, 'love': 62, 'career': 28, 'money': 44, 'health': 33},
                                 'Patience', [
            ('mars', 'square', 'saturn', 97, '2026-11-15T14:40:00Z',
             'When this influence is active, effort meets resistance. Delays, rules or other people’s caution '
             'can feel like walls, and frustration builds when you push harder.',
             ['Break the task into the smallest next step; finish that one.', 'Move your body before a hard conversation.'],
             ['frustration', 'work', 'patience', 'discipline']),
            ('sun', 'square', 'mars', 85, None,
             'During this period, energy runs hot and tempers are quick. Competition can bring out your best or your worst.',
             ['Count to five before replying to anything that stings.'], ['energy', 'conflict', 'drive'])]),
        'growth-travel': variant(base, '2026-11-19', {'overall': 82, 'love': 64, 'career': 79, 'money': 66, 'health': 72},
                                 'Expansion', [
            ('jupiter', 'trine', 'sun', 99, None,
             'During this period, confidence grows and doors open through learning, travel and generous people.',
             ['Apply, pitch or ask; the answer is likelier to be yes.', 'Plan one trip or course you have been putting off.'],
             ['growth', 'opportunity', 'travel-plans', 'confidence']),
            ('mercury', 'sextile', 'jupiter', 78, '2026-11-19T18:30:00Z',
             'When this influence is active, ideas connect quickly and conversations open new doors.',
             ['Read something outside your usual field.'], ['learning', 'communication', 'teaching'])]),
        # The user's real day, transcribed from the device photos of build -07i:
        # labels, texts, exact time, theme and scores as shown. The API's
        # transit scores, tags and tips were not visible (no tips showed), so
        # the scores are stand-ins in the order shown and tags and tips are
        # empty; the Venus text stops where the photo's page ends.
        'real-nov-7': real_day(base),
        'unknown-tags': variant(base, '2026-11-22', {'overall': 60, 'love': 58, 'career': 55, 'money': 76, 'health': 50},
                                'Renewal', [
            ('uranus', 'quincunx', 'venus', 70, None,
             'During this period, small adjustments feel strangely necessary.',
             ['Change one small thing in your routine.'], ['recalibration', 'odd-timing'])]),
    }


def fallback_days(base):
    """Two days with no transit the summary knows (the fallback, with the theme in it), for the other languages:
    a theme the vocabulary has and one it does not."""
    odd = [('eris', 'semisquare', 'vertex', 60, None, 'During this period, small things shift.', [], ['odd-timing'])]
    return {
        'fallback-known': variant(base, '2026-11-25', {'overall': 70, 'love': 81, 'career': 50, 'money': 30,
                                                       'health': 52}, 'Stability', odd),
        'fallback-unknown': variant(base, '2026-11-26', {'overall': 50, 'love': 50, 'career': 50, 'money': 50,
                                                         'health': 50}, 'Serendipity', odd),
    }


def write_expected(path, out):
    """key=value lines for the C++ test (no JSON reader there)."""
    with open(path, 'w', encoding='utf-8') as f:
        for name, s in out.items():
            f.write(f'day={name}\n')
            for i, b in enumerate(s['blurbs']):
                f.write(f'blurb{i}={b}\n')
            f.write(f"paragraph={s['paragraph']}\ntip={s['tip']}\n")
            f.write(f"main={s['main_topic'] or ''}\ntone={s['tone'] or ''}\ntopics={','.join(s['topics'])}\n")
            for i, t in enumerate(s['transits']):
                f.write(f"condensed{i}={t['condensed']}\n")


def render(lang, days, path):
    """The sample days as the screens would show the reading: each Home blurb, longest first, then the paragraph."""
    with open(path, 'w', encoding='utf-8') as f:
        f.write(f"{lang['name']} ({lang['code']}): the device's own horoscope reading for the sample days\n")
        f.write('Home blurbs come longest first; a tile shows the longest that fits its lines.\n\n')
        for name, resp in days.items():
            s = summarize(resp, lang)
            theme = theme_word(s['theme'], lang)
            f.write(f"== {name} ({resp['data']['date']}, theme {s['theme']!r} shown as {theme!r})\n")
            for i, b in enumerate(s['blurbs']):
                f.write(f'Home {i + 1}: {b}\n')
            f.write(f"Paragraph: {s['paragraph']}\n\n")


def main():
    """Without arguments: summarizes the real sample and the synthetic days, and writes them (inputs and expected
    output) to test/cosmos for the C++ tests: summary-expected.txt / .json in English, summary-expected-<code>.txt
    for every other language with a phrase file (the sample days and two fallback days).
    --render <dir>: the sample days in every language as plain text, one file a language, to read them.
    Paths of response files: those days in English, printed."""
    args = sys.argv[1:]
    render_dir = None
    if args[:1] == ['--render']:
        render_dir, args = args[1], args[2:]
    paths = args
    tests = os.path.join(HERE, '..', 'test', 'cosmos')
    base = json.load(open(os.path.join(tests, 'freeastro-daily-sample.json')))
    days = {'sample': base} if not paths else {p: json.load(open(p)) for p in paths}
    if not paths:
        days.update(variants(base))
    if render_dir:
        os.makedirs(render_dir, exist_ok=True)
        extra = dict(days, **fallback_days(base))
        for name in languages():
            lang = load_lang(name)
            render(lang, extra, os.path.join(render_dir, f'{name}.txt'))
        print('wrote', len(languages()), 'files to', render_dir)
        return
    out = {}
    for name, resp in days.items():
        s = summarize(resp)
        out[name] = s
        print(f'== {name}  [{s["main_topic"]}/{s["tone"]}; topics {s["topics"]}]')
        print('HOME :', s['blurb'])
        print('SHORT:', s['paragraph'])
        print('TIP  :', s['tip'])
        for t in s['transits']:
            print('  -', t['label'], '|', t['condensed'])
        print()
    if not paths:
        extra = fallback_days(base)
        for name, resp in list(days.items()) + list(extra.items()):
            if name != 'sample':
                json.dump(resp, open(os.path.join(tests, f'summary-day-{name}.json'), 'w'), ensure_ascii=False)
        json.dump(out, open(os.path.join(tests, 'summary-expected.json'), 'w'), indent=1, ensure_ascii=False)
        write_expected(os.path.join(tests, 'summary-expected.txt'), out)
        for name in languages()[1:]:
            lang = load_lang(name)
            all_days = dict(days, **extra)
            write_expected(os.path.join(tests, f"summary-expected-{lang['code']}.txt"),
                           {d: summarize(r, lang) for d, r in all_days.items()})


if __name__ == '__main__':
    main()
