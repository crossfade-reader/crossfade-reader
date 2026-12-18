#pragma once

// The two version numbers a CrossFade build carries. CrossFade's own ([crossfade] version in platformio.ini) is what
// the screens, the web pages (/api/status) and CrossFade's own requests show as "the firmware"; CrossPoint's
// ([crosspoint] version, CROSSPOINT_VERSION) stays for CrossPoint's own code (the plug-in catalogs' {firmware_version},
// the requests to services that know the device as CrossPoint) and is shown as the base in Device info.
//   release builds:     "1.0.0"                            and  "2.0.0"
//   development builds: "1.0.0-dev-<branch>-<short sha>"   and  "2.0.0-dev-<branch>-<short sha>"
// The macros are defined per env (platformio.ini) or by scripts/git_branch.py, which hands them only to the
// source files that name them: CfVersion.cpp holds them, everything else asks these functions.

namespace cf::about {

const char* crossfadeVersion();
const char* crosspointVersion();
// What CrossFade's own requests send as their User-Agent (weather, transit, the reading, calendars, podcasts, the
// update check, and since 7a-16 everything on the radio's network code: stations, the station directory, Podcasts'
// Find and downloads, the Library's Find): "CrossFade/1.0.0 (+https://crossfade.cc)", the public site as the contact.
// Requests to services that know the device as CrossPoint (OPDS catalogs, the plug-in hubs, LCP, Calibre, KOReader
// sync) keep theirs.
const char* userAgent();

}  // namespace cf::about
