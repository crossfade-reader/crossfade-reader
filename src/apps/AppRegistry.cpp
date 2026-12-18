#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Memory.h>

#include <cstring>

#include "AppRegistry.h"
#include "audiobooks/AudiobooksApp.h"
#include "audiocheck/AudioCheckApp.h"
#include "checkers/CheckersApp.h"
#include "chess/ChessApp.h"
#include "crossword/CrosswordApp.h"
#include "music/MusicApp.h"
#include "podcasts/PodcastsApp.h"
#include "pomodoro/PomodoroApp.h"
#include "todo/TodoApp.h"
#include "tools/CalculatorApp.h"
#include "solitaire/SolitaireApp.h"
#include "wordsearch/WordSearchApp.h"

namespace apps {

namespace {

template <typename T>
std::unique_ptr<App> make(AppCanvas& canvas) {
  return makeUniqueNoThrow<T>(canvas);
}

// One line per app.
constexpr AppEntry kApps[] = {
    // name                factory              save folder
    {StrId::STR_APP_MUSIC, &make<music::MusicApp>, "music"},
    {StrId::STR_APP_AUDIOBOOKS, &make<audiobooks::AudiobooksApp>, "audiobooks"},
    {StrId::STR_APP_PODCASTS, &make<podcasts::PodcastsApp>, "podcasts"},
#if CF_TEST_TOOLS  // a test tool: development builds only (audio/AudioConfig.h)
    {StrId::STR_APP_AUDIO_CHECK, &make<audiocheck::AudioCheckApp>, "audiocheck"},
#endif
    // Apps and games (Home > More > Apps lists every entry that is not an audio app, the games last)
    {StrId::STR_PAPP_TODO, &make<todo::TodoApp>, "todo"},
    {StrId::STR_PAPP_POMODORO, &make<pomodoro::PomodoroApp>, "pomodoro"},
    {StrId::STR_PAPP_CALCULATOR, &make<tools::CalculatorApp>, "calculator"},
    // Games (touch, full screen; src/apps/GameKit.h)
    {StrId::STR_GAME_SOLITAIRE, &make<solitaire::SolitaireApp>, "solitaire"},
    {StrId::STR_GAME_CHECKERS, &make<checkers::CheckersApp>, "checkers"},
    {StrId::STR_GAME_CHESS, &make<chess::ChessApp>, "chess"},
    {StrId::STR_GAME_CROSSWORD, &make<crossword::CrosswordApp>, "crossword"},
    {StrId::STR_GAME_WORDSEARCH, &make<wordsearch::WordSearchApp>, "wordsearch"},
};

}  // namespace

const AppEntry* appEntries() { return kApps; }

size_t appCount() { return sizeof(kApps) / sizeof(kApps[0]); }

bool isAudioApp(const AppEntry& entry) {
  static constexpr const char* kAudioIds[] = {"music", "audiobooks", "podcasts", "audiocheck"};
  for (const char* id : kAudioIds) {
    if (strcmp(entry.id, id) == 0) return true;
  }
  return false;
}

bool isGame(const AppEntry& entry) {
  static constexpr const char* kGameIds[] = {"solitaire", "checkers", "chess", "crossword", "wordsearch"};
  for (const char* id : kGameIds) {
    if (strcmp(entry.id, id) == 0) return true;
  }
  return false;
}

const AppEntry* findApp(const char* id) {
  for (const AppEntry& entry : kApps) {
    if (id && strcmp(entry.id, id) == 0) return &entry;
  }
  return nullptr;
}

}  // namespace apps

#endif  // CROSSFADE_AUDIO
