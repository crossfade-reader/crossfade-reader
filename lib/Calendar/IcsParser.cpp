#include "IcsParser.h"

#include <cctype>
#include <climits>
#include <cstdio>
#include <cstring>
#include <new>

#include "CalSubscriptions.h"

namespace cal {

namespace {

bool same(const char* a, const char* b) {
  while (*a && *b) {
    if (toupper(static_cast<unsigned char>(*a)) != toupper(static_cast<unsigned char>(*b))) return false;
    ++a;
    ++b;
  }
  return *a == *b;
}

// The value of parameter `key` in ";KEY=value;KEY2="quoted"" (params starts at the first parameter's name or is
// empty); false when absent.
bool param(const char* params, const char* key, char* out, const size_t cap) {
  const size_t keyLen = strlen(key);
  const char* p = params;
  while (p && *p) {
    const char* end = p;
    bool quoted = false;
    while (*end && (quoted || *end != ';')) {
      if (*end == '"') quoted = !quoted;
      ++end;
    }
    const char* eq = static_cast<const char*>(memchr(p, '=', static_cast<size_t>(end - p)));
    if (eq && static_cast<size_t>(eq - p) == keyLen) {
      bool match = true;
      for (size_t i = 0; i < keyLen; ++i) {
        if (toupper(static_cast<unsigned char>(p[i])) != key[i]) match = false;
      }
      if (match) {
        const char* v = eq + 1;
        size_t len = static_cast<size_t>(end - v);
        if (len >= 2 && v[0] == '"' && v[len - 1] == '"') {
          ++v;
          len -= 2;
        }
        if (len >= cap) len = cap - 1;
        memcpy(out, v, len);
        out[len] = '\0';
        return true;
      }
    }
    p = *end ? end + 1 : end;
  }
  return false;
}

}  // namespace

void unescapeText(const char* value, char* out, const size_t cap) {
  if (cap == 0) return;
  size_t n = 0;
  bool space = true;  // swallow leading spaces
  bool full = false;
  for (const char* p = value; *p && !full; ++p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c == '\\') {
      const char next = p[1];
      if (next == 'n' || next == 'N') {
        c = ' ';
        ++p;
      } else if (next == ',' || next == ';' || next == '\\' || next == '"' || next == ':') {
        c = static_cast<unsigned char>(next);
        ++p;
      } else if (next == '\0') {
        break;
      } else {
        continue;  // a stray backslash
      }
    }
    if (c < 0x20 || c == 0x7F) c = ' ';
    if (c == ' ') {
      if (space) continue;
      space = true;
    } else {
      space = false;
    }
    if (n + 1 >= cap) {
      full = true;
      break;
    }
    out[n++] = static_cast<char>(c);
  }
  // Never leave half a UTF-8 character: drop a trailing lead byte or an incomplete sequence.
  if (full) {
    size_t i = n;
    while (i > 0 && (static_cast<uint8_t>(out[i - 1]) & 0xC0) == 0x80) --i;
    if (i > 0) {
      const uint8_t lead = static_cast<uint8_t>(out[i - 1]);
      const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
      if (n - (i - 1) < need) n = i - 1;
    }
  }
  while (n > 0 && out[n - 1] == ' ') --n;
  out[n] = '\0';
}

IcsParser::IcsParser(EventList& out, const int64_t windowStart, const int windowDays, const LocalOffset localOffset,
                     void* context, const uint8_t calendar)
    : out_(out),
      windowStart_(windowStart),
      windowEnd_(windowStart + static_cast<int64_t>(windowDays < 1 ? 1 : windowDays) * kDay),
      localOffset_(localOffset),
      context_(context),
      calendar_(calendar) {
  line_[0] = '\0';
}

void IcsParser::feed(const char* data, const size_t length) {
  for (size_t i = 0; i < length; ++i) {
    const char c = data[i];
    if (atLineStart_) {
      atLineStart_ = false;
      if (c == ' ' || c == '\t') continue;  // a folded line: it carries on the one before
      if (haveLine_) line();
      haveLine_ = false;
      lineLength_ = 0;
      lineCut_ = false;
    }
    if (c == '\n') {
      atLineStart_ = true;
      haveLine_ = true;
      continue;
    }
    if (c == '\r' || c == '\0') continue;
    if (lineLength_ < kLineMax - 1) {
      line_[lineLength_++] = c;
    } else {
      lineCut_ = true;
    }
    haveLine_ = true;
  }
}

void IcsParser::finish() {
  if (haveLine_) line();
  haveLine_ = false;
  lineLength_ = 0;
  atLineStart_ = true;
  // An event carrying RECURRENCE-ID stands in for one occurrence of its repeating event: take that one out.
  if (overrideCount_ > 0) {
    const int removed = out_.removeIf([this](const Occurrence& o) {
      if (o.calendar != calendar_ || !(o.flags & Occurrence::kRecurring) || (o.flags & Occurrence::kOverride)) {
        return false;
      }
      for (int i = 0; i < overrideCount_; ++i) {
        const Override& v = overrides_[i];
        if (v.uid != o.uid) continue;
        if (v.dateOnly ? v.day == o.slotDay : v.slot == o.slot) return true;
      }
      return false;
    });
    stats_.overridden += static_cast<uint32_t>(removed);
    overrideCount_ = 0;
  }
}

void IcsParser::line() {
  line_[lineLength_] = '\0';
  if (lineCut_) ++stats_.longLines;
  if (lineLength_ == 0) return;
  // name[;params]:value. The ':' that ends the name part is the first one outside quotes.
  char* p = line_;
  bool quoted = false;
  while (*p && (quoted || *p != ':')) {
    if (*p == '"') quoted = !quoted;
    ++p;
  }
  if (*p != ':') return;  // not a property line
  *p = '\0';
  const char* value = p + 1;
  char* semi = strchr(line_, ';');
  const char* params = "";
  if (semi) {
    *semi = '\0';
    params = semi + 1;
  }
  // "group.NAME" (Apple): the name is what follows the dot.
  const char* name = line_;
  if (const char* dot = strrchr(name, '.')) name = dot + 1;
  property(name, params, value);
}

void IcsParser::property(const char* name, const char* params, const char* value) {
  const bool begin = same(name, "BEGIN");
  const bool end = same(name, "END");
  char what[24];
  if (begin || end) {
    size_t n = 0;
    while (value[n] && value[n] != ' ' && n < sizeof(what) - 1) {
      what[n] = static_cast<char>(toupper(static_cast<unsigned char>(value[n])));
      ++n;
    }
    what[n] = '\0';
  }

  if (block_ == Block::Other) {
    // Inside something not read (an alarm, a to-do): only count the nesting.
    if (begin) {
      ++otherDepth_;
    } else if (end && --otherDepth_ <= 0) {
      block_ = otherReturn_;
    }
    return;
  }
  if (begin) {
    if (block_ == Block::Outside && strcmp(what, "VCALENDAR") == 0) {
      block_ = Block::Calendar;
      stats_.sawCalendar = true;
    } else if (block_ == Block::Calendar && strcmp(what, "VEVENT") == 0) {
      block_ = Block::Event;
      // In place: a Draft is about 2 KB, too much for a temporary on a small task stack.
      new (&draft_) Draft();
      ++stats_.events;
    } else if (block_ == Block::Calendar && strcmp(what, "VTIMEZONE") == 0) {
      block_ = Block::Zone;
      zoneDraft_ = Zone{};
    } else if (block_ == Block::Zone && (strcmp(what, "STANDARD") == 0 || strcmp(what, "DAYLIGHT") == 0)) {
      block_ = Block::Observance;
      observanceDraft_ = Observance{};
      observanceHasFrom_ = observanceHasTo_ = observanceHasStart_ = false;
    } else {
      otherReturn_ = block_;
      otherDepth_ = 1;
      block_ = Block::Other;
    }
    return;
  }
  if (end) {
    switch (block_) {
      case Block::Event:
        if (strcmp(what, "VEVENT") == 0) {
          endEvent();
          block_ = Block::Calendar;
        }
        break;
      case Block::Observance:
        if (strcmp(what, "STANDARD") == 0 || strcmp(what, "DAYLIGHT") == 0) {
          endObservance();
          block_ = Block::Zone;
        }
        break;
      case Block::Zone:
        if (strcmp(what, "VTIMEZONE") == 0) {
          if (zoneDraft_.id[0] && zoneDraft_.count > 0) {
            int slot = -1;
            for (int i = 0; i < zoneCount_; ++i) {
              if (same(zones_[i].id, zoneDraft_.id)) slot = i;
            }
            if (slot < 0 && zoneCount_ < kMaxZones) slot = zoneCount_++;
            if (slot >= 0) {
              zones_[slot] = zoneDraft_;
              zoneFromFeed_[slot] = true;
            }
          }
          block_ = Block::Calendar;
        }
        break;
      case Block::Calendar:
        if (strcmp(what, "VCALENDAR") == 0) {
          block_ = Block::Outside;
          stats_.sawEnd = true;
        }
        break;
      default:
        break;
    }
    return;
  }

  switch (block_) {
    case Block::Calendar:
      if (same(name, "X-WR-CALNAME") && !calendarName_[0]) unescapeText(value, calendarName_, sizeof(calendarName_));
      break;
    case Block::Event:
      eventProperty(name, params, value);
      break;
    case Block::Zone:
      if (same(name, "TZID")) snprintf(zoneDraft_.id, sizeof(zoneDraft_.id), "%s", value);
      break;
    case Block::Observance:
      zoneProperty(name, value);
      break;
    default:
      break;
  }
}

int IcsParser::zoneIndex(const char* tzid) {
  for (int i = 0; i < zoneCount_; ++i) {
    if (same(zones_[i].id, tzid)) return i;
  }
  if (zoneCount_ >= kMaxZones) return -1;
  if (!builtinZone(tzid, zones_[zoneCount_])) return -1;
  zoneFromFeed_[zoneCount_] = false;
  return zoneCount_++;
}

bool IcsParser::readStamp(const char* params, const char* value, Stamp& out, const bool countUnknown) {
  DateValue v;
  if (!parseDateValue(value, v)) {
    ++stats_.badLines;
    return false;
  }
  out = Stamp{};
  out.wall = v.wall;
  if (v.isDate) {
    out.kind = Kind::Date;
    return true;
  }
  if (v.isUtc) {
    out.kind = Kind::Utc;
    return true;
  }
  char tzid[64];
  if (param(params, "TZID", tzid, sizeof(tzid)) && tzid[0]) {
    const int zone = zoneIndex(tzid);
    if (zone >= 0) {
      out.kind = Kind::Zoned;
      out.zone = static_cast<int8_t>(zone);
      return true;
    }
    if (countUnknown) {
      ++stats_.unknownZoneTimes;
      int known = -1;
      for (int i = 0; i < stats_.unknownZoneCount; ++i) {
        if (same(stats_.unknownZones[i].id, tzid)) known = i;
      }
      if (known < 0 && stats_.unknownZoneCount < IcsStats::kMaxUnknownZones) {
        known = stats_.unknownZoneCount++;
        snprintf(stats_.unknownZones[known].id, sizeof(stats_.unknownZones[known].id), "%s", tzid);
      }
      if (known >= 0) ++stats_.unknownZones[known].events;
    }
  }
  out.kind = Kind::Floating;
  return true;
}

int64_t IcsParser::slotOf(const Stamp& stamp) const {
  if (stamp.kind == Kind::Zoned && stamp.zone >= 0) return stamp.wall - zoneOffsetForWall(zones_[stamp.zone], stamp.wall);
  return stamp.wall;
}

int64_t IcsParser::deviceWall(const Stamp& like, const int64_t slot) const {
  if (like.kind == Kind::Utc || like.kind == Kind::Zoned) {
    return slot + (localOffset_ ? localOffset_(slot, context_) : 0);
  }
  return slot;
}

void IcsParser::eventProperty(const char* name, const char* params, const char* value) {
  Draft& d = draft_;
  if (same(name, "SUMMARY")) {
    unescapeText(value, d.title, sizeof(d.title));
  } else if (same(name, "LOCATION")) {
    unescapeText(value, d.location, sizeof(d.location));
  } else if (same(name, "DTSTART")) {
    readStamp(params, value, d.start, true);
  } else if (same(name, "DTEND")) {
    readStamp(params, value, d.end, false);
  } else if (same(name, "DURATION")) {
    if (parseDuration(value, d.duration)) {
      d.hasDuration = true;
    } else {
      ++stats_.badLines;
    }
  } else if (same(name, "STATUS")) {
    char status[16];
    unescapeText(value, status, sizeof(status));
    if (same(status, "CANCELLED")) d.cancelled = true;
  } else if (same(name, "UID")) {
    d.uid = hashText(value, strlen(value));
  } else if (same(name, "RRULE")) {
    if (parseRRule(value, d.rule)) {
      d.hasRule = true;
    } else {
      ++stats_.badLines;
    }
  } else if (same(name, "RECURRENCE-ID")) {
    readStamp(params, value, d.recurrenceId, false);
  } else if (same(name, "EXDATE")) {
    // One or more values, comma-separated; only those near the window can matter.
    const char* p = value;
    while (*p) {
      const char* comma = strchr(p, ',');
      const size_t len = comma ? static_cast<size_t>(comma - p) : strlen(p);
      char one[20];
      if (len < sizeof(one)) {
        memcpy(one, p, len);
        one[len] = '\0';
        Stamp s;
        if (readStamp(params, one, s, false)) {
          const int64_t slot = slotOf(s);
          if (slot > windowStart_ - 3 * kDay && slot < windowEnd_ + 3 * kDay && d.excludedCount < Draft::kMaxExcluded) {
            d.excluded[d.excludedCount++] = Excluded{slot, dayOf(s.wall), s.kind == Kind::Date};
          }
        }
      } else {
        ++stats_.badLines;
      }
      if (!comma) break;
      p = comma + 1;
    }
  }
}

void IcsParser::zoneProperty(const char* name, const char* value) {
  Observance& o = observanceDraft_;
  if (same(name, "TZOFFSETFROM")) {
    observanceHasFrom_ = parseUtcOffset(value, o.offsetFrom);
  } else if (same(name, "TZOFFSETTO")) {
    observanceHasTo_ = parseUtcOffset(value, o.offsetTo);
  } else if (same(name, "DTSTART")) {
    DateValue v;
    if (parseDateValue(value, v)) {
      o.first = v.wall;
      observanceHasStart_ = true;
    }
  } else if (same(name, "RRULE")) {
    RRule r;
    if (parseRRule(value, r) && r.freq == Freq::Yearly && !r.unsupported && r.interval == 1) {
      o.yearly = true;
      for (int m = 1; m <= 12; ++m) {
        if (r.byMonth & (1 << m)) {
          o.month = static_cast<int8_t>(m);
          break;
        }
      }
      if (r.byDayCount > 0 && r.byDay[0].ordinal != 0) {
        o.ordinal = r.byDay[0].ordinal;
        o.weekday = r.byDay[0].weekday;
      }
      if (r.hasUntil) {
        // UNTIL is UTC here; a day of slack either way never reaches the next change.
        o.until = r.until.wall + kDay;
      }
    }
  }
}

void IcsParser::endObservance() {
  if (!observanceHasFrom_ || !observanceHasTo_ || !observanceHasStart_) return;
  zoneDraft_.add(observanceDraft_);
}

bool IcsParser::excludedAt(const int64_t slot, const int32_t day) const {
  for (int i = 0; i < draft_.excludedCount; ++i) {
    const Excluded& e = draft_.excluded[i];
    if (e.dateOnly ? e.day == day : e.slot == slot) return true;
  }
  return false;
}

void IcsParser::addOccurrence(const int64_t startWall, const int32_t slotDay, const uint8_t flags) {
  // startWall is on the event's own clock.
  Stamp at = draft_.start;
  at.wall = startWall;
  const int64_t slot = slotOf(at);
  Occurrence o;
  o.start = deviceWall(draft_.start, slot);
  o.end = draft_.start.kind == Kind::Date ? o.start + draftLength_ : deviceWall(draft_.start, slot + draftLength_);
  if (o.end < o.start) o.end = o.start;
  // In the window: it starts before the end, and has not ended before the start.
  if (o.start >= windowEnd_) return;
  if (o.end > o.start ? o.end <= windowStart_ : o.start < windowStart_) return;
  o.slot = slot;
  o.slotDay = slotDay;
  o.uid = draft_.uid;
  o.calendar = calendar_;
  o.flags = static_cast<uint8_t>(flags | (draft_.start.kind == Kind::Date ? Occurrence::kAllDay : 0));
  memcpy(o.title, draft_.title, sizeof(o.title));
  memcpy(o.location, draft_.location, sizeof(o.location));
  ++stats_.added;
  out_.add(o);
  if (trace_ && traceLeft_ > 0) {
    --traceLeft_;
    const Kind kind = draft_.start.kind;
    int y, m, d;
    civilFromDays(dayOf(startWall), y, m, d);
    const int second = secondOfDay(startWall);
    char written[112];
    if (kind == Kind::Date) {
      snprintf(written, sizeof(written), "%04d-%02d-%02d (all day)", y, m, d);
    } else {
      snprintf(written, sizeof(written), "%04d-%02d-%02d %02d:%02d %s", y, m, d, second / 3600, second % 3600 / 60,
               kind == Kind::Utc ? "Z" : kind == Kind::Zoned && draft_.start.zone >= 0 ? zones_[draft_.start.zone].id
                                                                                    : "(no zone)");
    }
    trace_(traceContext_, written, kind == Kind::Utc || kind == Kind::Zoned, slot, o.start);
  }
}

bool IcsParser::recurVisit(void* context, const int32_t day) {
  IcsParser& self = *static_cast<IcsParser*>(context);
  const Draft& d = self.draft_;
  Stamp at = d.start;
  at.wall = static_cast<int64_t>(day) * kDay + secondOfDay(d.start.wall);
  if (self.excludedAt(self.slotOf(at), day)) return true;
  self.addOccurrence(at.wall, day, Occurrence::kRecurring);
  return true;
}

void IcsParser::endEvent() {
  Draft& d = draft_;
  const bool isOverride = d.recurrenceId.kind != Kind::None;
  if (isOverride && d.uid != 0) {
    // Whatever becomes of this event, the occurrence it names is no longer the rule's.
    // Only occurrences in the list can be replaced, and those lie in the window (their length aside): keep the
    // ones from a year before it on, which covers any event shorter than that.
    const int64_t slot = slotOf(d.recurrenceId);
    if (slot > windowStart_ - 366 * kDay && slot < windowEnd_ + 3 * kDay && overrideCount_ < kMaxOverrides) {
      overrides_[overrideCount_++] =
          Override{d.uid, slot, dayOf(d.recurrenceId.wall), d.recurrenceId.kind == Kind::Date};
    }
  }
  if (d.cancelled) {
    ++stats_.cancelled;
    return;
  }
  if (d.start.kind == Kind::None) {
    ++stats_.malformed;
    return;
  }
  const bool allDay = d.start.kind == Kind::Date;
  // The event's length.
  int64_t length = 0;
  if (d.end.kind != Kind::None) {
    if (allDay) {
      length = d.end.kind == Kind::Date ? d.end.wall - d.start.wall : 0;
    } else if (d.end.kind == Kind::Date) {
      length = 0;
    } else {
      // Both ends as instants where they are instants (the two may name different zones).
      const bool startInstant = d.start.kind == Kind::Utc || d.start.kind == Kind::Zoned;
      const bool endInstant = d.end.kind == Kind::Utc || d.end.kind == Kind::Zoned;
      length = startInstant == endInstant ? slotOf(d.end) - slotOf(d.start) : d.end.wall - d.start.wall;
    }
  } else if (d.hasDuration) {
    length = d.duration;
  }
  if (length < 0) length = 0;
  if (allDay) {
    // Whole days, at least one.
    length = (length + kDay - 1) / kDay * kDay;
    if (length == 0) length = kDay;
  }
  if (length > 400 * kDay) length = 400 * kDay;
  draftLength_ = length;

  const int32_t startDay = dayOf(d.start.wall);
  if (isOverride) {
    addOccurrence(d.start.wall, startDay, Occurrence::kOverride);
    return;
  }
  if (!d.hasRule) {
    addOccurrence(d.start.wall, startDay, 0);
    return;
  }
  if (d.rule.unsupported) {
    ++stats_.unsupportedRules;
    addOccurrence(d.start.wall, startDay, 0);
    return;
  }
  // The rule runs on the event's own clock, which can be most of a day off the device's: two days of slack.
  int64_t untilWall = INT64_MAX;
  if (d.rule.hasUntil) {
    const DateValue& u = d.rule.until;
    if (u.isDate) {
      untilWall = u.wall + kDay - 1;
    } else if (u.isUtc && d.start.kind == Kind::Zoned && d.start.zone >= 0) {
      untilWall = u.wall + zoneOffsetForUtc(zones_[d.start.zone], u.wall);
    } else {
      untilWall = u.wall;
    }
  }
  const int32_t fromDay = dayOf(windowStart_ - length) - 2;
  const int32_t toDay = dayOf(windowEnd_) + 2;
  expandRRule(d.rule, startDay, secondOfDay(d.start.wall), untilWall, fromDay, toDay, &IcsParser::recurVisit, this,
              scratch_);
}

}  // namespace cal
