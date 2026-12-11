#include <gtest/gtest.h>

#include <string>

#include "CrossFadeFiles.h"
#include "network/ProtectedPaths.h"

using crossfadefiles::isOwn;
using crossfadefiles::Use;

namespace {

bool inLibrary(const std::string& path) { return !isOwn(path, Use::Library); }
bool inBrowser(const std::string& path) { return !isOwn(path, Use::FileBrowser); }

}  // namespace

TEST(CrossFadeFiles, LibraryLeavesOutTheAudioFolders) {
  for (const char* path : {"/music", "/music/Artist/Album/01 Song.flac", "/music/playlists/Evening.m3u",
                           "/music/liner notes.txt", "/audiobooks/Book/notes.txt", "/audiobooks/companion.epub",
                           "/podcasts/Show/episode.mp3", "/podcasts/Show/show notes.txt", "/podcasts/Show/show.bin"}) {
    EXPECT_FALSE(inLibrary(path)) << path;
  }
}

TEST(CrossFadeFiles, LibraryLeavesOutSetUpFilesDataAndLogs) {
  for (const char* path :
       {"/podcasts/feeds.txt", "/podcasts/feeds.sample.txt", "/data/todo.txt", "/data/calendars.txt",
        "/data/calendars.sample.txt", "/cosmos/freeastro-key.txt", "/transit/nyc-subway.stn", "/crossword/puzzles.txt",
        "/calendars.txt", "/calendars.txt.txt", "/audio-log.txt", "/audio-log.1.txt", "/audio-link.txt",
        "/audio-link.1.txt", "/audio-trace.txt",
        "/audio-trace.prev.txt", "/audio-check.txt", "/crash_report.txt", "/Vocabulary.txt"}) {
    EXPECT_FALSE(inLibrary(path)) << path;
  }
}

TEST(CrossFadeFiles, MatchesInAnyCaseAndFromEitherRootSpelling) {
  EXPECT_FALSE(inLibrary("/Podcasts/Feeds.TXT"));
  EXPECT_FALSE(inLibrary("/MUSIC/x.txt"));
  EXPECT_FALSE(inLibrary("/AUDIO-LOG.TXT"));
  EXPECT_FALSE(inLibrary("/vocabulary.txt"));
  EXPECT_FALSE(inLibrary("data/todo.txt"));
  EXPECT_FALSE(inLibrary("./data/todo.txt"));
  EXPECT_FALSE(inLibrary("//data/todo.txt"));
  EXPECT_FALSE(inLibrary("/./podcasts/x/y.txt"));
}

TEST(CrossFadeFiles, LibraryKeepsTheReadersOwnBooks) {
  for (const char* path : {"/Book.txt",
                           "/Notes.txt",
                           "/Plain Story.txt",
                           "/books/Novel.epub",
                           "/books/music/Score.epub",
                           "/books/podcasts/feeds.txt",
                           "/books/audio-log.txt",
                           "/books/data/todo.txt",
                           "/Essays/crash_report.txt.epub",
                           "/music.txt",
                           "/musical/Book.epub",
                           "/data.epub",
                           "/database/notes.txt",
                           "/podcasts.epub",
                           "/audio-logbook.txt",
                           "/audio-log",
                           "/calendars",
                           "/feeds.txt",
                           "/todo.txt",
                           "/crossword.txt",
                           "/cosmos-notes.txt",
                           "/Vocabulary.txt.epub",
                           "/books/Vocabulary.txt",
                           "/transitions/Book.epub"}) {
    EXPECT_TRUE(inLibrary(path)) << path;
  }
}

TEST(CrossFadeFiles, FileBrowserShowsTheAudioFoldersButNotTheSetUpFiles) {
  for (const char* path : {"/music", "/audiobooks", "/podcasts", "/podcasts/Show", "/podcasts/Show/cover.jpg",
                           "/music/Artist/Album/cover.jpg", "/Vocabulary.txt", "/Book.txt"}) {
    EXPECT_TRUE(inBrowser(path)) << path;
  }
  for (const char* path : {"/podcasts/feeds.txt", "/podcasts/feeds.sample.txt", "/data", "/data/todo.txt", "/cosmos",
                           "/cosmos/freeastro-key.txt", "/transit", "/crossword", "/calendars.txt", "/audio-log.txt",
                           "/audio-trace.prev.txt", "/audio-check.txt", "/crash_report.txt"}) {
    EXPECT_FALSE(inBrowser(path)) << path;
  }
}

TEST(CrossFadeFiles, FolderAndNameFormAgreesWithTheWholePath) {
  EXPECT_TRUE(isOwn("/", "audio-log.txt", Use::FileBrowser));
  EXPECT_TRUE(isOwn("/", "data", Use::FileBrowser));
  EXPECT_TRUE(isOwn("", "Data", Use::FileBrowser));
  EXPECT_TRUE(isOwn("/podcasts", "feeds.txt", Use::FileBrowser));
  EXPECT_TRUE(isOwn("/podcasts/", "feeds.txt", Use::FileBrowser));
  EXPECT_TRUE(isOwn("/podcasts/Show", "notes.txt", Use::Library));
  EXPECT_FALSE(isOwn("/podcasts/Show", "notes.txt", Use::FileBrowser));
  EXPECT_TRUE(isOwn("/", "music", Use::Library));
  EXPECT_FALSE(isOwn("/", "music", Use::FileBrowser));
  EXPECT_FALSE(isOwn("/books", "audio-log.txt", Use::Library));
  EXPECT_FALSE(isOwn("/books", "data", Use::FileBrowser));
  EXPECT_FALSE(isOwn("/", "Book.txt", Use::Library));
  EXPECT_FALSE(isOwn("/", "", Use::Library));
}

// Every CrossFade file that ProtectedPaths.h keeps off the network is also none of the Library's business, and the
// file browser hides the ones it would list (text files). Hidden (dot) folders are left out by both already.
TEST(CrossFadeFiles, CoversEveryCrossFadeProtectedFile) {
  // A file each entry (a prefix) covers: "/audio-log" -> "/audio-log.txt", "/data/calendars." -> "...calendars.txt".
  const auto sample = [](std::string entry) {
    for (size_t star; (star = entry.find('*')) != std::string::npos;) entry.replace(star, 1, "Show");
    if (entry.back() == '/') return entry + "x.txt";
    if (entry.back() == '.') return entry + "txt";
    return entry.find('.', entry.rfind('/')) == std::string::npos ? entry + ".txt" : entry;
  };
  const auto hasTxt = [](const std::string& p) { return p.size() > 4 && p.compare(p.size() - 4, 4, ".txt") == 0; };
  for (const char* entry : protectedpaths::SENSITIVE_FILES) {
    if (protectedpaths::hasHiddenComponent(entry)) continue;
    const std::string path = sample(entry);
    EXPECT_FALSE(inLibrary(path)) << path;
    if (hasTxt(path)) EXPECT_FALSE(inBrowser(path)) << path;
  }
  for (const char* entry : protectedpaths::CREATE_ONLY_FILES) {
    EXPECT_FALSE(inLibrary(entry)) << entry;
    EXPECT_FALSE(inBrowser(entry)) << entry;
  }
}

// 6i: the Podcasts app's Downloading group on the card (src/apps/podcasts/PodcastDownloads.h): neither a book nor
// anything the file browser lists; a show folder of the same name is still a show folder.
TEST(CrossFadeFiles, ThePodcastDownloadListIsHidden) {
  for (const char* path : {"/podcasts/downloads.bin", "/podcasts/downloads.bin.tmp", "/Podcasts/Downloads.BIN"}) {
    EXPECT_FALSE(inLibrary(path)) << path;
    EXPECT_FALSE(inBrowser(path)) << path;
  }
  EXPECT_TRUE(isOwn("/podcasts", "downloads.bin", Use::FileBrowser));
  EXPECT_TRUE(inBrowser("/podcasts/Downloads Weekly"));
  EXPECT_TRUE(inBrowser("/podcasts/Show/downloads.bin"));  // only the one at the top of /podcasts
}
