#include "TodoStore.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cstring>

#include "TodoLine.h"
#include "apps/AppLineReader.h"

namespace apps::todo {

namespace {

uint32_t g_version = 1;

// Copies src into out (size bytes), cut at a character boundary.
void copyText(const char* src, char* out, const size_t size) {
  size_t len = std::min(strlen(src), size - 1);
  while (len > 0 && len < strlen(src) && (static_cast<uint8_t>(src[len]) & 0xC0) == 0x80) --len;
  memcpy(out, src, len);
  out[len] = '\0';
}

// Copies up to count bytes from in to out (UINT32_MAX: to the end).
bool copyBytes(HalFile& in, HalFile& out, uint32_t count, char* buf, const size_t cap) {
  while (count > 0) {
    const size_t want = std::min<uint32_t>(count, static_cast<uint32_t>(cap));
    const int n = in.read(buf, want);
    if (n < 0) return false;
    if (n == 0) return count == UINT32_MAX;
    if (out.write(buf, static_cast<size_t>(n)) != static_cast<size_t>(n)) return false;
    if (count != UINT32_MAX) count -= static_cast<uint32_t>(n);
  }
  return true;
}

// A finished rewrite that lost power before its rename is kept.
void recoverTemp() {
  if (!Storage.exists(kPath) && Storage.exists(kTempPath)) Storage.rename(kTempPath, kPath);
}

}  // namespace

Counts load(const int first, const int max, Task* out, int& got, const bool onlyOpen) {
  Counts counts;
  got = 0;
  recoverTemp();
  HalFile file;
  if (!Storage.openFileForRead("TODO", kPath, file)) return counts;
  char line[256];
  LineReader<HalFile> reader(file);
  LineReader<HalFile>::Line info{};
  int open = 0;
  while (reader.next(line, sizeof(line), info)) {
    TodoLine task;
    if (!parseTodoLine(line, task)) continue;
    const int position = onlyOpen ? open : counts.total;
    if (out && got < max && position >= first && (!onlyOpen || !task.done)) {
      Task& t = out[got++];
      copyText(task.text, t.text, sizeof(t.text));
      t.done = task.done;
      t.priority = static_cast<uint8_t>(task.priority);
      t.index = counts.total;
    }
    if (!task.done) ++open;
    if (task.done) ++counts.done;
    ++counts.total;
  }
  file.close();
  return counts;
}

bool toggle(const int index) {
  if (index < 0) return false;
  recoverTemp();
  HalFile in;
  if (!Storage.openFileForRead("TODO", kPath, in)) return false;
  // Find the line.
  char buf[256];
  uint32_t offset = 0;
  bool hasMarker = false;
  bool nowDone = false;
  bool found = false;
  {
    LineReader<HalFile> reader(in);
    LineReader<HalFile>::Line info{};
    int n = 0;
    while (reader.next(buf, sizeof(buf), info)) {
      TodoLine task;
      if (!parseTodoLine(buf, task)) continue;
      if (n++ != index) continue;
      offset = info.offset;
      hasMarker = task.hasMarker;
      nowDone = !task.done;
      found = true;
      break;
    }
  }
  if (!found || !in.seekSet(0)) {
    in.close();
    return false;
  }
  HalFile out;
  if (!Storage.openFileForWrite("TODO", kTempPath, out)) {
    in.close();
    return false;
  }
  bool ok = copyBytes(in, out, offset, buf, sizeof(buf));
  if (ok) ok = out.write(nowDone ? "X " : "- ", 2) == 2;
  if (ok && hasMarker) ok = in.seekSet(offset + 2);
  if (ok) ok = copyBytes(in, out, UINT32_MAX, buf, sizeof(buf));
  out.flush();
  out.close();
  in.close();
  if (!ok || !Storage.remove(kPath) || !Storage.rename(kTempPath, kPath)) {
    LOG_ERR("TODO", "Cannot rewrite %s", kPath);
    Storage.remove(kTempPath);
    return false;
  }
  ++g_version;
  return true;
}

bool append(const char* text) {
  if (!text) return false;
  while (*text == ' ') ++text;
  size_t len = strlen(text);
  while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\n' || text[len - 1] == '\r')) --len;
  if (len == 0) return false;
  if (len > kMaxNewTask) len = kMaxNewTask;
  Storage.mkdir(kDir);
  recoverTemp();
  HalFile out;
  if (!Storage.openFileForWrite("TODO", kTempPath, out)) return false;
  bool ok = true;
  char last = '\n';
  char buf[256];
  HalFile in;
  if (Storage.openFileForRead("TODO", kPath, in)) {
    for (int n; ok && (n = in.read(buf, sizeof(buf))) > 0;) {
      ok = out.write(buf, static_cast<size_t>(n)) == static_cast<size_t>(n);
      last = buf[n - 1];
    }
    in.close();
  }
  if (ok && last != '\n') ok = out.write("\n", 1) == 1;
  ok = ok && out.write("- ", 2) == 2 && out.write(text, len) == len && out.write("\n", 1) == 1;
  out.flush();
  out.close();
  if (!ok || (Storage.exists(kPath) && !Storage.remove(kPath)) || !Storage.rename(kTempPath, kPath)) {
    LOG_ERR("TODO", "Cannot add to %s", kPath);
    Storage.remove(kTempPath);
    return false;
  }
  ++g_version;
  return true;
}

uint32_t version() { return g_version; }

}  // namespace apps::todo

#endif
