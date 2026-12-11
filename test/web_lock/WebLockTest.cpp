#include <gtest/gtest.h>

#include <set>
#include <string>

#include "network/WebLock.h"

namespace {
uint32_t sequence = 1;
uint32_t counter() {  // a stand-in source: different every call, so tokens differ
  sequence = sequence * 1664525u + 1013904223u;
  return sequence;
}
uint32_t fixedValue = 0;
uint32_t fixed() { return fixedValue; }

weblock::Gate makeGate() {
  weblock::Gate g;
  g.begin(counter);
  return g;
}
}  // namespace

TEST(WebLock, CodeIsSixDigits) {
  for (int i = 0; i < 200; i++) {
    weblock::Gate g;
    g.begin(counter);
    ASSERT_EQ(strlen(g.code()), 6u);
    for (const char* p = g.code(); *p; p++) EXPECT_TRUE(*p >= '0' && *p <= '9');
  }
}

TEST(WebLock, CodeIsPaddedWithZeros) {
  fixedValue = 42;
  weblock::Gate g;
  g.begin(fixed);
  EXPECT_STREQ(g.code(), "000042");
}

TEST(WebLock, DrawsFromTheTopOfTheRangeAreRejected) {
  // 4,294,000,000 and above would make low codes likelier; the draw is repeated instead.
  static const uint32_t draws[] = {4294967295u, 4294000000u, 123456u, 7u, 7u, 7u, 7u, 7u, 7u};
  static size_t at = 0;
  at = 0;
  weblock::Gate g;
  g.begin([]() -> uint32_t { return draws[at++]; });
  EXPECT_STREQ(g.code(), "123456");
}

TEST(WebLock, EveryDigitAppears) {
  std::set<char> seen;
  for (int i = 0; i < 400; i++) {
    weblock::Gate g;
    g.begin(counter);
    for (const char* p = g.code(); *p; p++) seen.insert(*p);
  }
  EXPECT_EQ(seen.size(), 10u);
}

TEST(WebLock, RightCodeGivesASessionThatTheCookieCarries) {
  auto g = makeGate();
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  ASSERT_TRUE(g.tryCode(g.code(), 1000, token, retry) == weblock::Gate::Attempt::Accepted);
  EXPECT_EQ(strlen(token), weblock::TOKEN_LEN);
  char cookie[128];
  weblock::Gate::cookieFor(token, cookie, sizeof(cookie));
  EXPECT_TRUE(strstr(cookie, "HttpOnly") != nullptr);
  EXPECT_TRUE(strstr(cookie, "SameSite=Strict") != nullptr);
  // The browser sends back "name=value" among other cookies.
  const std::string header = std::string("cpPlugins=1; cfSession=") + token + "; theme=x";
  EXPECT_TRUE(g.sessionValid(header.c_str()));
}

TEST(WebLock, NoCookieOrAWrongTokenIsNotASession) {
  auto g = makeGate();
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  g.tryCode(g.code(), 0, token, retry);
  EXPECT_FALSE(g.sessionValid(nullptr));
  EXPECT_FALSE(g.sessionValid(""));
  EXPECT_FALSE(g.sessionValid("cpPlugins=1"));
  EXPECT_FALSE(g.sessionValid("cfSession=00000000000000000000000000000000"));
  EXPECT_FALSE(g.sessionValid("cfSession="));
  std::string shortened = std::string("cfSession=") + std::string(token).substr(0, 31);
  EXPECT_FALSE(g.sessionValid(shortened.c_str()));
  std::string longer = std::string("cfSession=") + token + "a";
  EXPECT_FALSE(g.sessionValid(longer.c_str()));
  std::string otherName = std::string("xcfSession=") + token;
  EXPECT_FALSE(g.sessionValid(otherName.c_str()));
}

TEST(WebLock, ANewServerStartForgetsOldSessionsAndMakesANewCode) {
  auto g = makeGate();
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  g.tryCode(g.code(), 0, token, retry);
  const std::string oldCode = g.code();
  const std::string header = std::string("cfSession=") + token;
  ASSERT_TRUE(g.sessionValid(header.c_str()));
  g.begin(counter);
  EXPECT_FALSE(g.sessionValid(header.c_str()));
  EXPECT_NE(oldCode, std::string(g.code()));
}

TEST(WebLock, WrongCodesAreCountedAndFiveInARowStartAWait) {
  auto g = makeGate();
  const std::string right = g.code();
  const std::string wrong = right == "123456" ? "654321" : "123456";
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  for (int i = 0; i < 4; i++) {
    EXPECT_TRUE(g.tryCode(wrong.c_str(), 1000, token, retry) == weblock::Gate::Attempt::Wrong);
  }
  EXPECT_TRUE(g.tryCode(wrong.c_str(), 1000, token, retry) == weblock::Gate::Attempt::Locked);
  EXPECT_EQ(retry, 30u);
  // During the wait even the right code is refused, and does not start another wait.
  EXPECT_TRUE(g.tryCode(right.c_str(), 5000, token, retry) == weblock::Gate::Attempt::Locked);
  EXPECT_EQ(retry, 26u);
  // After it the right code works.
  EXPECT_TRUE(g.tryCode(right.c_str(), 31001, token, retry) == weblock::Gate::Attempt::Accepted);
}

TEST(WebLock, EachRunOfWrongCodesWaitsTwiceAsLong) {
  auto g = makeGate();
  const std::string wrong = std::string(g.code()) == "000000" ? "111111" : "000000";
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  uint32_t now = 0;
  const uint32_t expected[] = {30, 60, 120, 240, 480, 900, 900};
  for (const uint32_t wait : expected) {
    for (int i = 0; i < 5; i++) g.tryCode(wrong.c_str(), now, token, retry);
    EXPECT_EQ(retry, wait);
    now += wait * 1000 + 1;
  }
}

TEST(WebLock, ARightCodeClearsTheCount) {
  auto g = makeGate();
  const std::string right = g.code();
  const std::string wrong = right == "123456" ? "654321" : "123456";
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  for (int i = 0; i < 4; i++) g.tryCode(wrong.c_str(), 0, token, retry);
  ASSERT_TRUE(g.tryCode(right.c_str(), 0, token, retry) == weblock::Gate::Attempt::Accepted);
  for (int i = 0; i < 4; i++) EXPECT_TRUE(g.tryCode(wrong.c_str(), 0, token, retry) == weblock::Gate::Attempt::Wrong);
}

TEST(WebLock, ShortLongAndEmptyCodesAreWrong) {
  auto g = makeGate();
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  EXPECT_TRUE(g.tryCode("", 0, token, retry) == weblock::Gate::Attempt::Wrong);
  EXPECT_TRUE(g.tryCode(nullptr, 0, token, retry) == weblock::Gate::Attempt::Wrong);
  const std::string prefix = std::string(g.code()).substr(0, 5);
  EXPECT_TRUE(g.tryCode(prefix.c_str(), 0, token, retry) == weblock::Gate::Attempt::Wrong);
  const std::string longer = std::string(g.code()) + "0";
  EXPECT_TRUE(g.tryCode(longer.c_str(), 0, token, retry) == weblock::Gate::Attempt::Wrong);
}

TEST(WebLock, ClockWrapDoesNotEndAWaitEarly) {
  auto g = makeGate();
  const std::string wrong = std::string(g.code()) == "000000" ? "111111" : "000000";
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  const uint32_t near = 0xFFFFFFFFu - 10000u;  // the wait runs across the 32-bit wrap
  for (int i = 0; i < 5; i++) g.tryCode(wrong.c_str(), near, token, retry);
  EXPECT_TRUE(g.tryCode(g.code(), near + 20000u, token, retry) == weblock::Gate::Attempt::Locked);
  EXPECT_TRUE(g.tryCode(g.code(), near + 31000u, token, retry) == weblock::Gate::Attempt::Accepted);
}

TEST(WebLock, OldestSessionIsReplacedAfterSix) {
  auto g = makeGate();
  char tokens[8][weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  for (int i = 0; i < 7; i++) ASSERT_TRUE(g.tryCode(g.code(), 0, tokens[i], retry) == weblock::Gate::Attempt::Accepted);
  const std::string first = std::string("cfSession=") + tokens[0];
  const std::string last = std::string("cfSession=") + tokens[6];
  EXPECT_FALSE(g.sessionValid(first.c_str()));
  EXPECT_TRUE(g.sessionValid(last.c_str()));
}

TEST(WebLock, WebDavClientsSendTheCodeAsTheBasicPassword) {
  auto g = makeGate();
  // base64 of "anyone:<code>", built here.
  const auto b64 = [](const std::string& in) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
      const uint32_t v = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8) | uint8_t(in[i + 2]);
      out += T[v >> 18];
      out += T[(v >> 12) & 63];
      out += T[(v >> 6) & 63];
      out += T[v & 63];
    }
    if (in.size() - i == 1) {
      const uint32_t v = uint8_t(in[i]) << 16;
      out += T[v >> 18];
      out += T[(v >> 12) & 63];
      out += "==";
    } else if (in.size() - i == 2) {
      const uint32_t v = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8);
      out += T[v >> 18];
      out += T[(v >> 12) & 63];
      out += T[(v >> 6) & 63];
      out += '=';
    }
    return out;
  };
  const std::string good = "Basic " + b64(std::string("anyone:") + g.code());
  const std::string bad = "Basic " + b64("anyone:000000x");
  EXPECT_TRUE(g.basicValid(good.c_str(), 0));
  EXPECT_FALSE(g.basicValid(bad.c_str(), 0));
  EXPECT_FALSE(g.basicValid("Bearer abc", 0));
  EXPECT_FALSE(g.basicValid("Basic !!!", 0));
  EXPECT_FALSE(g.basicValid(nullptr, 0));
  // Wrong passwords count toward the same wait as typed codes.
  for (int i = 0; i < 5; i++) g.basicValid(bad.c_str(), 100);
  EXPECT_FALSE(g.basicValid(good.c_str(), 200));
}

TEST(WebLock, DisabledGateAcceptsNothing) {
  weblock::Gate g;
  EXPECT_FALSE(g.enabled());
  char token[weblock::TOKEN_LEN + 1];
  uint32_t retry = 0;
  EXPECT_TRUE(g.tryCode("123456", 0, token, retry) == weblock::Gate::Attempt::Locked);
  EXPECT_FALSE(g.sessionValid("cfSession=00000000000000000000000000000000"));
}

TEST(WebLock, PassphraseIsTwelveUnambiguousCharacters) {
  char pass[13];
  for (int i = 0; i < 100; i++) {
    weblock::randomPassphrase(counter, pass, 12);
    ASSERT_EQ(strlen(pass), 12u);
    for (const char* p = pass; *p; p++) {
      EXPECT_TRUE((*p >= 'a' && *p <= 'z') || (*p >= '2' && *p <= '9'));
      EXPECT_TRUE(*p != 'i' && *p != 'l' && *p != 'o');
    }
  }
  char other[13];
  weblock::randomPassphrase(counter, other, 12);
  EXPECT_STRNE(pass, other);
}
