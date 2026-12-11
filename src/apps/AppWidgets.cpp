#include "AppWidgets.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>

#include <cstring>

#include "pomodoro/PomodoroModel.h"
#include "todo/TodoStore.h"

namespace apps::widgets {

namespace {

constexpr int kCached = 8;
constexpr uint32_t kRecheckMs = 30000;

struct TodoCache {
  bool valid = false;
  uint32_t storeVersion = 0;
  uint32_t loadedAt = 0;
  uint32_t changes = 0;  // times a reload found something different
  int open = 0;
  int got = 0;
  todo::Task tasks[kCached];
};
TodoCache g_todo;

void refreshTodo() {
  const uint32_t now = millis();
  if (g_todo.valid && g_todo.storeVersion == todo::version() && now - g_todo.loadedAt < kRecheckMs) return;
  todo::Task fresh[kCached];
  int got = 0;
  const todo::Counts counts = todo::load(0, kCached, fresh, got, true);
  const int open = counts.total - counts.done;
  bool same = g_todo.valid && g_todo.open == open && g_todo.got == got;
  for (int i = 0; same && i < got; ++i) same = strcmp(fresh[i].text, g_todo.tasks[i].text) == 0;
  if (!same) ++g_todo.changes;
  g_todo.open = open;
  g_todo.got = got;
  memcpy(g_todo.tasks, fresh, sizeof(fresh));
  g_todo.valid = true;
  g_todo.storeVersion = todo::version();
  g_todo.loadedAt = now;
}

}  // namespace

int todoOpenCount() {
  refreshTodo();
  return g_todo.open;
}

int todoNext(char out[][64], const int max) {
  refreshTodo();
  int n = 0;
  for (; n < max && n < g_todo.got; ++n) {
    const char* text = g_todo.tasks[n].text;
    size_t len = strlen(text);
    if (len > 63) {
      len = 63;
      while (len > 0 && (static_cast<uint8_t>(text[len]) & 0xC0) == 0x80) --len;
    }
    memcpy(out[n], text, len);
    out[n][len] = '\0';
  }
  return n;
}

bool todoToggle(const int index) {
  refreshTodo();
  if (index < 0 || index >= g_todo.got) return false;
  if (!todo::toggle(g_todo.tasks[index].index)) return false;
  g_todo.valid = false;  // reread on the next question
  return true;
}

bool pomodoro(Pomodoro& out) {
  ::apps::pomodoro::Model& m = ::apps::pomodoro::Model::get();
  const ::apps::pomodoro::RunState state = m.state();
  out.running = state == ::apps::pomodoro::RunState::Running;
  out.paused = state == ::apps::pomodoro::RunState::Paused;
  out.phase = static_cast<uint8_t>(m.phase());
  out.secondsLeft = (m.remainingMs() + 999) / 1000;
  return true;
}

void pomodoroToggle() { ::apps::pomodoro::Model::get().toggle(); }

uint32_t version() {
  refreshTodo();
  Pomodoro p{};
  pomodoro(p);
  const uint32_t minute = p.running ? p.secondsLeft / 60 : 0;
  return todo::version() * 1000003u + g_todo.changes * 7919u + ::apps::pomodoro::Model::get().version() * 131u + minute;
}

}  // namespace apps::widgets

#endif  // CROSSFADE_AUDIO
