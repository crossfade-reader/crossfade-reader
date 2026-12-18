#pragma once

#include <cstddef>

#include "audio/AudioConfig.h"

class Activity;

// The audio apps' ties to the rest of the firmware: the player as a
// background service (it runs whatever screen is open), the Music row on
// Home, and the way to open an app's screen. AudioApps.cpp registers the
// service and the Home row at start (CROSSFADE_AUDIO builds only).
namespace apps::audio_apps {

// Opens the app with this id ("music", "audiobooks", "podcasts", "audiocheck") in place of the current
// screen (from Home). Back returns to Home.
// False when it could not be opened (no memory).
bool open(const char* id);
// The same, straight onto the app's player screen when it has something open (Home's recent-audio card).
bool openNowPlaying(const char* id);
// For an app's init(): true once after openNowPlaying() of that app (show the player first).
bool takeOpenOnPlayer(const char* id);
// The app whose screen is open now (nullptr: none); AppActivity tells it. The screen sleep reopens it on waking.
const char* openAppId();
void noteOpenApp(const char* id);
// rc3b: tells the earbud link whether a player screen is open now (leaudio::playerScreen()), except while Podcasts'
// Update holds the search back (podcasts::work::searchHeld()): then nothing is armed until the hold ends.
void tellPlayerScreen();
// Opens it over `host` (from a Settings row). Back returns to host.
void openOver(Activity& host, const char* id);
// Podcasts, when it next opens, shows this show's episodes (Home's Podcasts tile). take: once; false when none.
void requestPodcastsShow(const char* folder);
bool podcastsShowRequested();
bool takePodcastsShow(char* folder, std::size_t cap);
// Before USB Drive hands the SD card to a computer: what plays (from that card) is paused and keeps its place, and
// the card's log says so. Always true since 5i (USB Drive restarts into a mode of its own).
bool releaseForUsbDrive();

}  // namespace apps::audio_apps
