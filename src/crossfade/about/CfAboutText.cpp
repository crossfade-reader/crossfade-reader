#include "CfAboutText.h"

#include <cstdio>
#include <cstring>

namespace cf::about {

const char* upstreamNumber(const char* version, char* out, const size_t cap) {
  if (!out || cap == 0) return out;
  out[0] = '\0';
  if (!version) return out;
  const char* dev = strstr(version, "-dev-");
  const size_t len = dev ? static_cast<size_t>(dev - version) : strlen(version);
  const size_t n = len < cap - 1 ? len : cap - 1;
  memcpy(out, version, n);
  out[n] = '\0';
  return out;
}

const char* shortVersion(const char* version, char* out, const size_t cap) {
  if (!out || cap == 0) return out;
  out[0] = '\0';
  if (!version) return out;
  size_t len = strlen(version);
  if (version[0] >= '0' && version[0] <= '9') {
    const char* end = version + len;
    const char* plus = strchr(version, '+');
    if (plus && plus < end) end = plus;
    const char* dash = strchr(version, '-');
    const char* second = dash ? strchr(dash + 1, '-') : nullptr;
    if (second && second < end) end = second;
    len = static_cast<size_t>(end - version);
  }
  const size_t n = len < cap - 1 ? len : cap - 1;
  memcpy(out, version, n);
  out[n] = '\0';
  return out;
}

const char* earbudsValue(const char* const* names, const int count, const size_t maxChars, char* out,
                         const size_t cap) {
  if (!out || cap == 0) return out;
  out[0] = '\0';
  if (!names || count <= 0) {
    snprintf(out, cap, "None");
    return out;
  }
  size_t total = 0;
  for (int i = 0; i < count; ++i) {
    const char* name = names[i] && names[i][0] ? names[i] : "Unnamed";
    total += strlen(name) + (i ? 2 : 0);
  }
  if (total > maxChars || total >= cap) {
    snprintf(out, cap, "%d remembered", count);
    return out;
  }
  for (int i = 0; i < count; ++i) {
    const char* name = names[i] && names[i][0] ? names[i] : "Unnamed";
    if (i) strncat(out, ", ", cap - strlen(out) - 1);
    strncat(out, name, cap - strlen(out) - 1);
  }
  return out;
}

}  // namespace cf::about
