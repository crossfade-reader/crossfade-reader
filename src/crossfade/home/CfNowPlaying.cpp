#include "CfNowPlaying.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstring>
#include <new>

#include "activities/RenderLock.h"
#include "apps/AppRegistry.h"
#include "apps/AudioApps.h"
#include "audio/AudioDevice.h"
#include "audio/AudioPlayer.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

void NowPlayingBar::read() {
  audio::Player& player = audio::Player::get();
  const bool shown = audio::deviceSupported() && player.active();
  // A NowPlaying is about 1 KB: PSRAM, not the task stack.
  auto* np = shown ? static_cast<audio::NowPlaying*>(heap_caps_malloc(sizeof(audio::NowPlaying), MALLOC_CAP_SPIRAM))
                   : nullptr;
  if (np) {
    new (np) audio::NowPlaying();
    player.snapshot(*np);
  }
  // The render task draws from these: change them under the render lock (callers run on the main task).
  RenderLock lock;
  version_ = player.version();
  shown_ = shown && np;
  if (!np) return;
  playing_ = np->state == audio::PlayState::Playing;
  snprintf(title_, sizeof(title_), "%s", np->title);
  snprintf(artist_, sizeof(artist_), "%s", np->artist);
  np->~NowPlaying();
  free(np);
}

bool NowPlayingBar::poll() {
  if (millis() - lastPoll_ < 1000) return false;
  lastPoll_ = millis();
  audio::Player& player = audio::Player::get();
  const bool shown = audio::deviceSupported() && player.active();
  if (player.version() == version_ && shown == shown_) return false;
  const bool wasShown = shown_;
  const bool wasPlaying = playing_;
  char before[sizeof(title_)];
  memcpy(before, title_, sizeof(before));
  read();
  return wasShown != shown_ || wasPlaying != playing_ || strcmp(before, title_) != 0;
}

void NowPlayingBar::draw(const GfxRenderer& r, ui::HitTable& hits, const int idText, const int idButton,
                         const int idClose, ui::HitTable* rings) const {
  if (!shown_) return;
  ui::nowPlayingBar(r, title_, artist_, playing_);
  hits.add(0, ui::nowPlayingTop() + 2, ui::kNowPlayingTextX - 4, 64, idClose);
  hits.add(ui::kNowPlayingTextX - 4, ui::nowPlayingTop() + 2, ui::nowPlayingButtonX() - ui::kNowPlayingTextX + 4, 64, idText);
  hits.add(ui::nowPlayingButtonX(), ui::nowPlayingButtonY(), 48, 48, idButton);
  if (!rings) return;
  // The rings: around the X's and the button's 48 px boxes and the text, clear of the bar's rule.
  const int top = ui::nowPlayingTop() + 6;
  const int h = ui::kNowPlayingH - 8;
  rings->add(ui::kNowPlayingCloseX - 5, top, 58, h, idClose);
  rings->add(ui::kNowPlayingTextX - 8, top, ui::nowPlayingButtonX() - ui::kNowPlayingTextX, h, idText);
  rings->add(ui::nowPlayingButtonX() - 5, top, 58, h, idButton);
}

void NowPlayingBar::tapButton() {
  audio::Player::get().togglePause();
  read();
}

void NowPlayingBar::tapClose() {
  audio::Player::get().stop();
  read();
}

void NowPlayingBar::tapText() {
  // The bar grows into the full player of whatever is playing.
  static audio::NowPlaying np;  // too large for the stack; main task only
  audio::Player::get().snapshot(np);
  const char* app = np.source == audio::Source::Book      ? "audiobooks"
                    : np.source == audio::Source::Podcast ? "podcasts"
                                                          : "music";
  if (!apps::findApp(app)) app = "music";
  apps::audio_apps::openNowPlaying(app);
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
