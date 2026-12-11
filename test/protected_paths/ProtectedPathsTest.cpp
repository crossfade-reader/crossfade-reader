#include <gtest/gtest.h>

#include "network/ProtectedPaths.h"

using protectedpaths::hasHiddenComponent;
using protectedpaths::isCreateOnlyPath;
using protectedpaths::isPluginPath;
using protectedpaths::isSensitivePath;

TEST(ProtectedPaths, CredentialStoresAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/opds.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/koreader.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/opds_tokens.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/lcp_passphrases.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/lcp_device.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json.tmp"));
  EXPECT_TRUE(isSensitivePath("/.CrossPoint/WIFI.json"));
}

TEST(ProtectedPaths, CrossFadePrivateFilesAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/cosmos/freeastro-key.txt"));
  EXPECT_TRUE(isSensitivePath("/cosmos/freeastro-key.txt.tmp"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/cosmos/settings.txt"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/cosmos/reading.bin"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/cosmos/cache.bin"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/cosmos"));  // the folder: not listed, not removed
  EXPECT_TRUE(isSensitivePath("/data/calendars.txt"));
  EXPECT_TRUE(isSensitivePath("/Data/Calendars.TXT"));
  EXPECT_TRUE(isSensitivePath("/data/calendars.txt.rtf"));
  EXPECT_TRUE(isSensitivePath("/data/calendars.rtfd/TXT.rtf"));
  EXPECT_TRUE(isSensitivePath("/data/calendar.txt"));
  EXPECT_TRUE(isSensitivePath("/calendars.txt"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/crossfade/calendar.bin"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/crossfade/calendar.tmp"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/crossfade/calendar-status.txt"));
  EXPECT_TRUE(isSensitivePath("/podcasts/feeds.txt"));
  EXPECT_TRUE(isSensitivePath("/podcasts/feeds.txt.tmp"));
  EXPECT_TRUE(isSensitivePath("/podcasts/The Daily/show.bin"));
  EXPECT_TRUE(isSensitivePath("/podcasts/The Daily/episodes.bin.bak"));
  EXPECT_TRUE(isSensitivePath("/PODCASTS/The Daily/EPISODES.BIN"));
  EXPECT_TRUE(isSensitivePath("/audio-log.txt"));
  EXPECT_TRUE(isSensitivePath("/audio-log.1.txt"));
  EXPECT_TRUE(isSensitivePath("/audio-link.txt"));
  EXPECT_TRUE(isSensitivePath("/audio-link.1.txt"));
  EXPECT_TRUE(isSensitivePath("/audio-trace.prev.txt"));
  EXPECT_TRUE(isSensitivePath("/crash_report.txt"));
}

TEST(ProtectedPaths, SpellingVariantsCannotDodgeTheMatch) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/./wifi.json"));
  EXPECT_TRUE(isSensitivePath("//.crosspoint//wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/plugins/../wifi.json"));
  EXPECT_TRUE(isSensitivePath(".crosspoint/opds.json"));
  EXPECT_TRUE(isSensitivePath("/books/../cosmos/freeastro-key.txt"));
  EXPECT_TRUE(isSensitivePath("//podcasts///feeds.txt"));
  EXPECT_TRUE(isSensitivePath("/podcasts/./x/../feeds.txt"));
  EXPECT_TRUE(isSensitivePath("/../../data/calendars.txt"));
  EXPECT_TRUE(isSensitivePath("/podcasts/The Daily/./show.bin"));
}

TEST(ProtectedPaths, NamesSdFatWouldTrimOrAliasStillMatch) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json."));
  EXPECT_TRUE(isSensitivePath("/.crosspoint./wifi.json"));
  EXPECT_TRUE(isSensitivePath("/ .crosspoint/ wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint ./opds.json"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/WIFI~1.JSO"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1/WIFI~1.JSO"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1"));  // WebDAV PROPFIND would list the stores
  EXPECT_TRUE(isSensitivePath("/cosmos/freeastro-key.txt. . "));
  EXPECT_TRUE(isSensitivePath("/cosmos /freeastro-key.txt"));
  EXPECT_TRUE(isSensitivePath("/ podcasts/feeds.txt..."));
  EXPECT_TRUE(isSensitivePath("/cosmos/FREEAS~1.TXT"));
  EXPECT_TRUE(isSensitivePath("/data/CALEND~1.TXT"));
  EXPECT_TRUE(isSensitivePath("/podcasts/THEDAI~1/show.bin"));  // the show folder's alias
  EXPECT_TRUE(isSensitivePath("/podcasts/The Daily/EPISOD~1.BIN"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/crossfade/CALEND~1.BIN"));
  EXPECT_TRUE(isSensitivePath("/AUDIO-~1.TXT"));
  EXPECT_FALSE(isSensitivePath("/Books/Photos/IMG~1.JPG"));  // no protected file in that folder
  EXPECT_FALSE(isSensitivePath("/music/Album/TRACK~1.MP3"));
  EXPECT_FALSE(isSensitivePath("/Books/a~b.epub"));
}

TEST(ProtectedPaths, EverythingElseStaysReachable) {
  EXPECT_FALSE(isSensitivePath("/.crosspoint/settings.json"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint/library.idx"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint/month-wallpaper.json"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint/crossfade/home-tiles.bin"));
  EXPECT_FALSE(isSensitivePath("/.fonts/Noto/Noto_14.cpfont"));
  EXPECT_FALSE(isSensitivePath("/Books/wifi.json"));
  EXPECT_FALSE(isSensitivePath("/Books/feeds.txt"));
  EXPECT_FALSE(isSensitivePath("/cosmos"));
  EXPECT_FALSE(isSensitivePath("/data"));
  EXPECT_FALSE(isSensitivePath("/data/todo.txt"));
  EXPECT_FALSE(isSensitivePath("/podcasts"));
  EXPECT_FALSE(isSensitivePath("/podcasts/The Daily"));
  EXPECT_FALSE(isSensitivePath("/podcasts/The Daily/2026-11-25 Episode.mp3"));
  EXPECT_FALSE(isSensitivePath("/podcasts/The Daily/cover.jpg"));
  EXPECT_FALSE(isSensitivePath("/podcasts/show.bin"));  // not in a show's folder
  EXPECT_FALSE(isSensitivePath("/music/Album/01 Track.flac"));
  EXPECT_FALSE(isSensitivePath("/audiobooks/Book/Book.m4b"));
  EXPECT_FALSE(isSensitivePath("/audio-check.txt"));
}

TEST(ProtectedPaths, SetUpFilesMayBeCreatedOnly) {
  EXPECT_TRUE(isCreateOnlyPath("/data/calendars.txt"));
  EXPECT_TRUE(isCreateOnlyPath("/Data/calendars.TXT"));
  EXPECT_TRUE(isCreateOnlyPath("/podcasts/feeds.txt"));
  EXPECT_TRUE(isCreateOnlyPath("/podcasts//feeds.txt."));
  EXPECT_TRUE(isCreateOnlyPath("/cosmos/freeastro-key.txt"));
  EXPECT_FALSE(isCreateOnlyPath("/podcasts/feeds.txt.tmp"));
  EXPECT_FALSE(isCreateOnlyPath("/data/calendars.txt.rtf"));
  EXPECT_FALSE(isCreateOnlyPath("/data/CALEND~1.TXT"));
  EXPECT_FALSE(isCreateOnlyPath("/.crosspoint/cosmos/settings.txt"));
  EXPECT_FALSE(isCreateOnlyPath("/podcasts/The Daily/show.bin"));
  EXPECT_FALSE(isCreateOnlyPath("/Books/feeds.txt"));
}

TEST(ProtectedPaths, AnyHiddenComponentIsHidden) {
  EXPECT_TRUE(hasHiddenComponent("/.crosspoint/cosmos/settings.txt"));
  EXPECT_TRUE(hasHiddenComponent("/music/.picco-index/library.pmix"));
  EXPECT_TRUE(hasHiddenComponent("/.hidden"));
  EXPECT_TRUE(hasHiddenComponent("/Books/ .x/a.epub"));
  EXPECT_TRUE(hasHiddenComponent("/Books/./a.epub"));
  EXPECT_FALSE(hasHiddenComponent("/Books/a.epub"));
  EXPECT_FALSE(hasHiddenComponent("/Books/x.y/a.b.epub"));
  EXPECT_FALSE(hasHiddenComponent("/"));
}

TEST(ProtectedPaths, PluginPathRules) {
  EXPECT_FALSE(isPluginPath("/.crosspoint/plugins/../wifi.json"));
  EXPECT_FALSE(isPluginPath("/.crosspoint/./koreader.json"));
  EXPECT_FALSE(isPluginPath("/cosmos/freeastro-key.txt"));
  EXPECT_FALSE(isPluginPath("/podcasts/feeds.txt"));
  EXPECT_FALSE(isPluginPath("/data/calendars.txt"));
  EXPECT_FALSE(isPluginPath("relative/path"));
  EXPECT_FALSE(isPluginPath("/"));
  EXPECT_TRUE(isPluginPath("/.crosspoint/month-wallpaper.json"));
  EXPECT_TRUE(isPluginPath("/Books/new.epub"));
}
