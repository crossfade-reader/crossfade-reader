#pragma once

// One reader per kind of answer (TransitSystems.h's Reader): each is fed the response in chunks as it arrives and
// keeps only the soonest few arrivals for the stop's line and direction, and for the other direction where the
// same answer holds it. What a stop's fields mean to each reader is written down in scripts/transit/stnfile.py.
// Pure: no Arduino; host-tested against saved real answers (test/cosmos/transit).

#include <cstddef>
#include <cstdint>

#include "CosmosTransit.h"
#include "TransitSystems.h"

namespace cosmos::transit {

class StopReader {
 public:
  virtual ~StopReader() = default;
  virtual void feed(const uint8_t* data, size_t length) = 0;
  // After the last byte (some answers give their clock last).
  virtual void finish() {}
  // The device's clock (UTC epoch seconds; 0 when it has none), before the first byte: for answers that give
  // times of day without a date or a clock of their own (NJ Transit).
  virtual void setNow(int64_t utc) { (void)utc; }
  virtual bool hasError() const = 0;
  const Arrivals& result() const { return arrivals_; }
  const Arrivals& other() const { return other_; }
  const Tally& tally() const { return tally_; }

 protected:
  Arrivals arrivals_;
  Arrivals other_;
  Tally tally_;
};

// The bytes a reader of this kind needs (a few KB: the JSON ones hold a 2 KB token buffer). Take them from PSRAM.
size_t readerBytes(Reader kind);
// Builds the reader for a system's answers in `memory` (readerBytes() of it, aligned as malloc aligns). The stop's
// fields are copied. End it with destroyReader() before freeing the memory. nullptr for a kind not built.
StopReader* makeReader(const SystemInfo& info, const StopSpec& stop, void* memory);
void destroyReader(StopReader* reader);

// Whether a system's reader also collects the stop's other direction from the same answer (given the stop names
// one): the tile then has the other direction's page.
bool readsOtherDirection(const SystemInfo& info, const StopSpec& stop);

}  // namespace cosmos::transit
