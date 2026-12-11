#pragma once

#include <cstdint>
#include <atomic>
#include <vector>

#include "AudioOutput.h"
#include "BookLibrary.h"

// The player: what is playing (a book, or a queue of songs), where, how fast,
// how loud, and for how long. One instance for the whole firmware, ticked from
// the main loop, so sound goes on after the Audiobooks or Music app closes.
// The audio apps (and any other screen that shows what plays) read snapshot()
// and call the controls below. Main task only.
namespace audio {

enum class Source : uint8_t { None, Book, Music, Test, Podcast };
enum class PlayState : uint8_t { Stopped, Playing, Paused };
enum class Repeat : uint8_t { Off, All, One };
enum class SleepTimer : uint8_t { Off, Min15, Min30, Min45, Min60, EndOfChapter };

struct NowPlaying {
  Source source = Source::None;
  PlayState state = PlayState::Stopped;
  uint32_t version = 0;   // bumps when anything but the position changes
  char title[160] = {};   // book, song or episode title
  char artist[96] = {};   // author, artist or show
  char album[96] = {};    // album (music), the episode's date (podcasts)
  char chapter[72] = {};  // chapter title (books)
  char bookPath[256] = {};      // the book (books), the audio file (podcasts, music)
  char podcastFolder[64] = {};  // podcasts: the show's folder under /podcasts
  uint32_t episodeId = 0;       // podcasts
  int64_t published = 0;        // podcasts: the episode's date
  bool played = false;          // podcasts: the open episode is marked played
  int index = 0;            // chapter or queue position, 0-based
  int count = 0;            // chapters or songs in the queue
  uint32_t positionMs = 0;  // in the chapter (books) or song
  uint32_t durationMs = 0;
  uint32_t bookPositionMs = 0;  // books: in the whole book
  uint32_t bookDurationMs = 0;
  float speed = 1.0f;
  SleepTimer sleep = SleepTimer::Off;
  uint32_t sleepLeftMs = 0;  // minutes timers
  bool shuffle = false;
  Repeat repeat = Repeat::Off;
  int volume = 20;  // percent of the earphones' range
  bool outputReady = false;
  bool failed = false;  // the last file would not play
  CoverRef cover;
  char formatLine[48] = {};  // books: "MP3 folder · 34 files" / "M4B · 1 file"
};

// A podcast episode to play (Podcasts app): its downloaded file and what the screens show of it.
struct EpisodeToPlay {
  char path[256] = {};
  char title[160] = {};
  char show[96] = {};
  char folder[64] = {};  // the show's folder: where its positions are kept (podcast::Library)
  int64_t published = 0;
  uint32_t id = 0;
  uint32_t durationMs = 0;  // from the feed, 0 unknown
  CoverRef cover;
};

class Player {
 public:
  static Player& get();

  // Main loop, every pass. Also runs the simulator's decoding.
  void tick();
  bool active() const { return state_ != PlayState::Stopped && source_ != Source::None && source_ != Source::Test; }
  void snapshot(NowPlaying& out) const;
  // Sound is going out now (not paused, not stopped).
  bool playing() const { return state_ == PlayState::Playing; }
  // What is loaded: music, a book, an episode (None: nothing).
  Source source() const { return source_; }
  uint32_t version() const { return version_; }

  // Turns the output on (once: the USB host, or the earbuds' feeder and
  // encoder on the Bluetooth route) and starts the decode task. Called when
  // playback starts. False without an output stack.
  bool ensureOutput();
  // When an audio app opens: the saved route is chosen and the earbuds route
  // is started; the wired USB host is NOT (5i: it starts with the first play).
  void prepareOutput();

  // --- Output route (c.9): USB-C earphones or Bluetooth earbuds ---
  // Pauses what plays, switches and remembers the choice (Settings › Sound
  // file). The earbuds route starts its feeder and encoder at once; the USB
  // host waits for a play.
  void setOutputRoute(OutputRoute route);
  OutputRoute outputRoute() const;

  // --- Controls (whatever is playing) ---
  void togglePause();
  void pause();
  void resume();
  void stop();
  // Books: chapter; music: song. Back restarts the item when more than 3 s in.
  void skip(int direction);
  void jump(int seconds);
  void seekInItem(uint32_t ms);
  void volumeStep(int deltaPercent);
  void setVolume(int percent);
  int volume() const { return volume_; }

  // --- Books ---
  // Opens a book where the listener left it and plays (or stays paused).
  bool playBook(const char* bookPath, bool startPaused = false);
  void playChapter(int chapter);
  // The speed of what plays, remembered for audiobooks or for podcasts (audio::speeds()).
  void setSpeed(float speed);
  void setSleepTimer(SleepTimer t);
  // The open book (nullptr when music or nothing plays).
  const BookMeta* book() const { return book_; }
  int currentChapter() const { return chapter_; }

  // --- Podcasts ---
  // Plays a downloaded episode from where it was left (from the top when it was played to the end).
  bool playEpisode(const EpisodeToPlay& episode, bool startPaused = false);
  // The episode open in the player (nullptr when it is not a podcast).
  const EpisodeToPlay* episode() const { return source_ == Source::Podcast ? episode_ : nullptr; }
  // Marks the open episode played (MENU) or not; played also stops it.
  void markEpisodePlayed(bool played);

  // --- Music ---
  // Plays `ids` (library track ids) from `start`; shuffle mixes the rest.
  // everySong: this is Shuffle Songs (the whole library, mixed), not an album, artist or playlist someone picked.
  void playSongs(const std::vector<uint32_t>& ids, int start, bool shuffle, bool everySong = false);
  // Goes up by one each time playSongs() starts a list: what plays now was started on purpose then, and the songs
  // that follow by themselves belong to the same start (Home's carousel records the start, not each song).
  uint32_t songStarts() const { return songStarts_.load(); }
  bool everySong() const { return everySong_.load(); }
  void setShuffle(bool on);
  void setRepeat(Repeat r);
  int queueSize() const { return static_cast<int>(order_.size()); }
  int queuePosition() const { return queuePos_; }
  uint32_t queueTrack(int position) const;  // library id at a queue position
  uint32_t currentTrack() const;

  // --- Settings › Sound ---
  void playTestSound();

  // --- Sleep ---
  // True while sound plays, or was paused less than a minute ago: the Picco
  // then sleeps with the screen only (sound goes on, Power wakes).
  bool keepsAwake() const;
  // The sleep timer ran out: the Picco should go to sleep now (asked once).
  bool takeSleepRequest();
  // Saves the book position (pause, sleep, close).
  void saveNow();

 private:
  Player() = default;
  void startFile(int file, uint32_t positionMs, bool paused);
  void startSong(int queuePos, uint32_t positionMs, bool paused);
  void startEpisode(uint32_t positionMs, bool paused);
  void noteRecent();
  void queueNext();
  void onEngine();
  void applyStartingVolume(Source s);
  void bump() { version_++; }
  void loadBookIntoMeta();
  int fileForSerial(uint32_t serial) const;
  void restoreAfterTest();

  Source source_ = Source::None;
  PlayState state_ = PlayState::Stopped;
  uint32_t version_ = 1;
  int volume_ = -1;  // -1: not set since boot (the starting volume applies)
  float speed_ = 1.0f;
  SleepTimer sleep_ = SleepTimer::Off;
  unsigned long sleepDeadline_ = 0;
  bool sleepRequest_ = false;
  unsigned long pausedAt_ = 0;
  unsigned long lastSave_ = 0;
  unsigned long lastLog_ = 0;
  uint32_t serialBase_ = 0;  // engine serial of the file/song started last
  int itemAtBase_ = 0;       // its file (books) or queue position (music)
  int item_ = 0;             // the audible file / queue position
  uint32_t positionMs_ = 0;  // audible position in it
  uint32_t durationMs_ = 0;
  int chapter_ = 0;
  bool failed_ = false;
  bool outputWasReady_ = false;
  uint32_t outputVersion_ = 0;
  uint32_t deviceVolumeSerial_ = 0;  // the earbuds' own volume changes taken over
  // 4c: playing was held because the earbuds were not there (a play that found none connected, or they dropped off
  // while it played). It goes on by itself when the link brings a stream up on its own (OutputStatus::leAutoStreams
  // moves); a pause, a stop, another start or another output ends the wait.
  bool leWaiting_ = false;
  uint32_t leAutoSeen_ = 0;
  void leWaitMark();  // remember the link's count now (at a start, and when the earbuds go)
  void leWaitArm();   // wait from here on (earbuds route, a book or music)
  // Books
  BookMeta* book_ = nullptr;
  BookState bookState_;
  // Podcasts (PSRAM, made on the first episode)
  EpisodeToPlay* episode_ = nullptr;
  bool episodePlayed_ = false;
  // Music
  std::vector<uint32_t> queue_;  // library ids as given
  std::vector<uint32_t> order_;  // play order (indexes into queue_)
  int queuePos_ = 0;
  bool shuffle_ = false;
  uint32_t pauseSaveDue_ = 0;  // millis() at which a pause's place is written to the card (0: nothing due)
  std::atomic<uint32_t> songStarts_{0};
  std::atomic<bool> everySong_{false};
  Repeat repeat_ = Repeat::All;
  // Settings › Sound test sound
  Source testResume_ = Source::None;
  uint32_t testResumeMs_ = 0;
  int testResumeItem_ = 0;
};

const char* sleepTimerLabel(SleepTimer t);

}  // namespace audio
