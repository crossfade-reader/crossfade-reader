#pragma once

// 7b2: after a screen's update (cf::cosmos::refresh(), a calendar update): Back or Home made while it ran ended it
// (NetSession.cpp reads them as it goes), and the screen is now left that way. True: it is being left, the caller
// returns at once. Main task.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "network/NetSession.h"

inline bool leaveAfterUpdate(Activity&) {
  switch (net::takeLeave()) {
    case net::Leave::Back:
      Activity::finish();
      return true;
    case net::Leave::Home:
      activityManager.goHome();
      return true;
    case net::Leave::None:
      break;
  }
  return false;
}

#endif  // CROSSFADE_AUDIO
