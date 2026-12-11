#pragma once

/**
 * Audio Check: can USB-C earbuds, plugged in through a powered
 * splitter, play sound? The first screen explains the hookup; Start turns the
 * USB-C port into a USB host (UsbAudioProbe) and lists what is connected,
 * down to each audio format, on screen and in /audio-check.txt on the SD
 * card. When the earbuds speak USB Audio 1.0 or 2.0, Play tone / Play sweep stream a
 * quiet test sound, with Quieter / Louder.
 *
 * Host mode cannot be undone: the USB cable (serial, USB drive) works again
 * only after a restart. The host belongs to the audio output and stays up for
 * the audio apps, so leaving this app does not restart.
 */

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "AudioCheckText.h"
#include "UsbAudioProbe.h"
#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "audio/AudioConfig.h"
#if CROSSFADE_AUDIO
#include "audio/AudioPlayer.h"
#endif
#ifndef SIMULATOR
#include "SilentRestart.h"
#endif

namespace apps::audiocheck {

// The firmware's version string (AudioCheckVersion.cpp).
const char* firmwareVersion();

class AudioCheckApp final : public App {
 public:
  explicit AudioCheckApp(AppCanvas& canvas) : d_(canvas) {}

  void init(const int width, const int height) override {
    width_ = width;
    height_ = height;
  }

  void exit() override {
    // Closed or put to sleep while host mode runs: only a restart brings
    // USB-Serial-JTAG back.
    if (hostLive()) restartNow();
  }

  bool handleInput(const AppButton button) override {
    if (restarting_) return true;
    switch (button) {
      case AppButton::Back:
        if (!hostLive()) return false;
        restarting_ = true;
        return true;
      case AppButton::Confirm:
        if (!probe().started()) {
          startProbe();
        } else {
          playSound(ProbeSound::Tone);
        }
        return true;
      case AppButton::Up:
      case AppButton::Left:
        page_ = std::max(0, page_ - 1);
        return true;
      case AppButton::Down:
      case AppButton::Right:
        page_++;  // clamped in draw()
        return true;
    }
    return true;
  }

  bool handlePowerPress() override {
    if (!hostLive()) return false;
    restarting_ = true;
    return true;
  }

  bool keepAwake() const override { return true; }

  bool tick() override {
    if (restarting_) {
      if (restartShown_) restartNow();
      return false;
    }
    if (!probe().started()) return false;
    const unsigned long now = millis();
    if (now - lastPollMs_ < kPollMs) return false;
    lastPollMs_ = now;
    ProbeSnapshot next;
    probe().snapshot(next, snap_.version);
    if (next.version == snap_.version && next.phase == snap_.phase) return maybeRedraw(now);
    if (next.report.empty()) {
      next.report = snap_.report;
      next.raw = snap_.raw;
    }
    snap_ = std::move(next);
    dirty_ = true;
    fileDirty_ = true;
    if (snap_.saveRequest != savedRequest_) {
      // The probe is about to open or start the earbuds and waits for this:
      // the report (with the raw descriptors) must be on the card first.
      writeReportFile(true);
      savedRequest_ = snap_.saveRequest;
      probe().reportSaved(savedRequest_);
    }
    return maybeRedraw(now);
  }

  AppTap tapTarget(const int id, int, int, const bool held) override {
    if (held || restarting_) return AppTap::None;
    switch (id) {
      case kStartTarget:
        startProbe();
        return AppTap::Handled;
      case kToneTarget:
        playSound(ProbeSound::Tone);
        return AppTap::Handled;
      case kSweepTarget:
        playSound(ProbeSound::Sweep);
        return AppTap::Handled;
      case kQuieterTarget:
        probe().quieter();
        return AppTap::Handled;
      case kLouderTarget:
        probe().louder();
        return AppTap::Handled;
      case kPrevTarget:
        page_ = std::max(0, page_ - 1);
        return AppTap::Handled;
      case kNextTarget:
        page_++;
        return AppTap::Handled;
      default:
        return AppTap::None;
    }
  }

  void draw() override {
    d_.setFontRole(AppFont::Body);
    lineH_ = d_.getLineHeight() + 2;
    if (restarting_) {
      drawWrapped(text::RESTARTING, kMargin, lineH_, width_ - 2 * kMargin, height_);
      restartShown_ = true;
      return;
    }
    if (!probe().started()) {
      drawIntro();
    } else {
      drawReport();
    }
  }

  // Touch: a sideways swipe only turns pages here (App::swipePages()).
  bool swipePages() const override { return probe().started(); }
  // Touch boards: Power / held Up are Confirm only where a cursor is drawn (App::keyConfirm()).
  bool keyConfirm() const override { return false; }
  AppHints hints() const override {
    AppHints hints;
    hints.back = hostLive() ? text::RESTART : tr(STR_BACK);
    if (!probe().started()) {
      hints.confirm = text::START;
    } else if (snap_.phase == ProbePhase::Ready) {
      hints.confirm = text::PLAY_TONE;
    }
    if (probe().started()) {
      hints.left = tr(STR_DIR_UP);
      hints.right = tr(STR_DIR_DOWN);
    }
    return hints;
  }

 private:
  static constexpr int kMargin = 8;
  static constexpr unsigned long kPollMs = 300;
  static constexpr unsigned long kMinRedrawMs = 1200;
  static constexpr unsigned long kMinFileMs = 1000;
  static constexpr const char* kReportPath = "/audio-check.txt";
  enum Target : int {
    kStartTarget = 1,
    kToneTarget,
    kSweepTarget,
    kQuieterTarget,
    kLouderTarget,
    kPrevTarget,
    kNextTarget
  };

  static UsbAudioProbe& probe() { return UsbAudioProbe::instance(); }

  // The USB host belongs to the audio output and stays up for the audio apps,
  // so leaving Audio Check does not restart (the USB cable comes back after
  // the next restart).
  static bool hostLive() { return false; }

  void startProbe() {
    if (probe().started()) return;
    probe().start();
    page_ = 0;
    lastPollMs_ = 0;
    dirty_ = true;
  }

  // The test sound takes the earphones away from the player. A book or song
  // that is playing is paused first, so it keeps its place (until c.8.3 it
  // ran on in silence to its end).
  void playSound(const ProbeSound sound) {
    if (snap_.phase != ProbePhase::Ready) return;
#if CROSSFADE_AUDIO
    audio::Player::get().pause();
#endif
    probe().play(sound);
  }

  void restartNow() {
    writeReportFile(true);
#ifndef SIMULATOR
    silentRestart();  // esp_restart(), straight to Home
#endif
  }

  // Redraws are fast refreshes; space them out while the report streams in.
  bool maybeRedraw(const unsigned long now) {
    writeReportFile(false);
    if (!dirty_ || now - lastRedrawMs_ < kMinRedrawMs) return false;
    dirty_ = false;
    lastRedrawMs_ = now;
    return true;
  }

  void writeReportFile(const bool force) {
    if (!fileDirty_ || snap_.report.empty()) return;
    const unsigned long now = millis();
    if (!force && now - lastFileMs_ < kMinFileMs) return;
    lastFileMs_ = now;
    fileDirty_ = false;
    std::string out = tr(STR_APP_AUDIO_CHECK);
    out += " - CrossFade ";
    out += firmwareVersion();
    out += "\n\n";
    out += snap_.report;
    if (!snap_.raw.empty()) {
      out += "\n";
      out += text::R_RAW_HEADER;
      out += "\n";
      out += snap_.raw;
    }
    Storage.writeFile(kReportPath, String(out.c_str()));
  }

  // Text centered in a box, vertically by its ascender.
  void drawTextCentered(const char* label, const int x, const int y, const int w, const int h) {
    const int tw = d_.getTextWidth(label);
    d_.setCursor(x + (w - tw) / 2, y + (h + d_.getAscender()) / 2);
    d_.print(label);
  }

  // Draws text wrapped to w from the top-left baseline y; returns the next y.
  int drawWrapped(const char* text, const int x, int y, const int w, const int maxY) {
    std::string para;
    const char* p = text;
    while (true) {
      const char* nl = strchr(p, '\n');
      para.assign(p, nl ? static_cast<size_t>(nl - p) : strlen(p));
      if (para.empty()) {
        y += lineH_ / 2;
      } else {
        for (const auto& line : d_.wrapText(para.c_str(), w)) {
          if (y > maxY) return y;
          d_.setCursor(x, y);
          d_.print(line.c_str());
          y += lineH_;
        }
      }
      if (!nl) break;
      p = nl + 1;
    }
    return y;
  }

  void drawButton(const char* label, const int x, const int y, const int w, const int h, const int id,
                  const bool enabled = true) {
    d_.drawRect(x, y, w, h, true);
    d_.drawRect(x + 1, y + 1, w - 2, h - 2, true);
    if (!enabled) d_.fillRectGray(x + 2, y + 2, w - 4, h - 4);
    drawTextCentered(label, x, y, w, h);
    if (enabled) d_.addTarget(x, y, w, h, id);
  }

  void drawIntro() {
    const int btnH = lineH_ * 2;
    const int btnY = height_ - btnH - kMargin;
    drawWrapped(text::INTRO, kMargin, lineH_, width_ - 2 * kMargin, btnY - lineH_);
    drawButton(text::START, kMargin, btnY, width_ - 2 * kMargin, btnH, kStartTarget);
  }

  const char* statusText() const {
    switch (snap_.phase) {
      case ProbePhase::Idle:
        return text::STATUS_STARTING;
      case ProbePhase::Failed:
        return text::STATUS_FAILED;
      case ProbePhase::Waiting:
        // Plugged in but USB setup failed: it never became a device to read.
        if (snap_.enumFailed && !snap_.described) return text::STATUS_ENUM_FAILED;
        if (snap_.devices == 0) return text::STATUS_WAITING;
        return snap_.sawAudio ? text::STATUS_AUDIO_NOT_PLAYABLE : text::STATUS_NO_AUDIO;
      case ProbePhase::Ready:
        return text::STATUS_READY;
      case ProbePhase::Playing:
        return text::STATUS_PLAYING;
    }
    return "";
  }

  void drawReport() {
    const int innerW = width_ - 2 * kMargin;
    int y = lineH_;
    d_.setFontRole(AppFont::Body, true);
    y = drawWrapped(statusText(), kMargin, y, innerW, height_);
    d_.setFontRole(AppFont::Body);
    if (!snap_.problem.empty()) y = drawWrapped(snap_.problem.c_str(), kMargin, y, innerW, height_);

    const bool playable = snap_.phase == ProbePhase::Ready || snap_.phase == ProbePhase::Playing;
    char row[96];
    if (playable) {
      if (snap_.deviceVolume) {
        snprintf(row, sizeof(row), text::LEVEL_DEVICE_FORMAT, snap_.volumePercent, snap_.toneDb);
      } else {
        snprintf(row, sizeof(row), text::LEVEL_SAMPLES_FORMAT, snap_.toneDb);
      }
      y = drawWrapped(row, kMargin, y, innerW, height_);
    }

    // Bottom: the play and level buttons, the page buttons, the exit note.
    const int btnH = lineH_ + lineH_ / 2 + 8;
    const int gap = 8;
    const int halfW = (innerW - gap) / 2;
    // The exit note: two lines at most, wrapped.
    int bottom = height_ - kMargin - 2 * lineH_;
    drawWrapped(text::EXIT_NOTE, kMargin, bottom + lineH_ - 6, innerW, height_);
    if (playable) {
      const bool idle = snap_.phase == ProbePhase::Ready;
      bottom -= btnH + gap;
      drawButton(text::QUIETER, kMargin, bottom, halfW, btnH, kQuieterTarget);
      drawButton(text::LOUDER, kMargin + halfW + gap, bottom, halfW, btnH, kLouderTarget);
      bottom -= btnH + gap;
      drawButton(text::PLAY_TONE, kMargin, bottom, halfW, btnH, kToneTarget, idle);
      drawButton(text::PLAY_SWEEP, kMargin + halfW + gap, bottom, halfW, btnH, kSweepTarget, idle);
    }
    bottom -= btnH + gap;
    const int pageBarY = bottom;

    // The report, wrapped, one page at a time.
    y += lineH_ / 2;
    d_.drawFastHLine(kMargin, y - lineH_ + 4, innerW, true);
    std::vector<std::string> lines;
    const char* p = snap_.report.c_str();
    std::string para;
    while (*p) {
      const char* nl = strchr(p, '\n');
      para.assign(p, nl ? static_cast<size_t>(nl - p) : strlen(p));
      for (auto& line : d_.wrapText(para.c_str(), innerW)) lines.push_back(std::move(line));
      if (!nl) break;
      p = nl + 1;
    }
    const int perPage = std::max(1, (pageBarY - y) / lineH_);
    const int pages = std::max(1, (static_cast<int>(lines.size()) + perPage - 1) / perPage);
    page_ = std::min(page_, pages - 1);
    for (int i = page_ * perPage; i < static_cast<int>(lines.size()) && i < (page_ + 1) * perPage; i++) {
      d_.setCursor(kMargin, y);
      d_.print(lines[i].c_str());
      y += lineH_;
    }
    snprintf(row, sizeof(row), text::PAGE_FORMAT, page_ + 1, pages);
    drawButton("<", kMargin, pageBarY, btnH * 2, btnH, kPrevTarget, page_ > 0);
    drawButton(">", width_ - kMargin - btnH * 2, pageBarY, btnH * 2, btnH, kNextTarget, page_ < pages - 1);
    drawTextCentered(row, kMargin + btnH * 2, pageBarY, innerW - btnH * 4, btnH);
  }

  AppCanvas& d_;
  int width_ = 0;
  int height_ = 0;
  int lineH_ = 0;
  int page_ = 0;
  bool restarting_ = false;
  bool restartShown_ = false;
  bool dirty_ = false;
  bool fileDirty_ = false;
  unsigned long lastPollMs_ = 0;
  unsigned long lastRedrawMs_ = 0;
  unsigned long lastFileMs_ = 0;
  uint32_t savedRequest_ = 0;
  ProbeSnapshot snap_;
};

}  // namespace apps::audiocheck
