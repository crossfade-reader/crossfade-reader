// A minimal stand-in for googletest, enough for test/audio_core and test/audio_engine (run_host_tests.sh):
// TEST, EXPECT_* / ASSERT_* (EQ, NE, LT, LE, GT, GE, TRUE, FALSE, NEAR, STREQ, STRNE), an optional "<< message"
// after any of them, and a main() when SHIM_MAIN is defined. ASSERT_* end the test by throwing (the tests are
// built with exceptions). With the real googletest use the CMake targets instead; the tests compile against both.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace testing {
namespace shim {

struct TestCase {
  const char* suite;
  const char* name;
  void (*fn)();
};

inline std::vector<TestCase>& registry() {
  static std::vector<TestCase> r;
  return r;
}

inline int& failures() {
  static int n = 0;
  return n;
}

struct Registrar {
  Registrar(const char* suite, const char* name, void (*fn)()) { registry().push_back({suite, name, fn}); }
};

struct AssertAbort {};

template <typename T, typename = void>
struct Printable : std::false_type {};
template <typename T>
struct Printable<T, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<const T&>())>> : std::true_type {
};

template <typename T>
std::string show(const T& v) {
  if constexpr (std::is_same_v<T, std::nullptr_t>) {
    return "nullptr";
  } else if constexpr (std::is_enum_v<T>) {
    return std::to_string(static_cast<long long>(v));
  } else if constexpr (std::is_same_v<T, unsigned char> || std::is_same_v<T, signed char>) {
    return std::to_string(static_cast<int>(v));
  } else if constexpr (std::is_same_v<T, bool>) {
    return v ? "true" : "false";
  } else if constexpr (Printable<T>::value) {
    std::ostringstream s;
    s << v;
    return s.str();
  } else {
    return "(value)";
  }
}

// Collects an optional "<< message" and reports the failure when it goes out of scope.
class Failure {
 public:
  Failure(const char* file, int line, std::string what, bool fatal)
      : file_(file), line_(line), what_(std::move(what)), fatal_(fatal) {}
  Failure(const Failure&) = delete;
  Failure& operator=(const Failure&) = delete;
  ~Failure() noexcept(false) {
    failures()++;
    std::fprintf(stderr, "%s:%d: Failure\n%s\n", file_, line_, what_.c_str());
    if (!extra_.str().empty()) std::fprintf(stderr, "%s\n", extra_.str().c_str());
    if (fatal_) throw AssertAbort{};
  }
  template <typename T>
  Failure& operator<<(const T& v) {
    extra_ << v;
    return *this;
  }

 private:
  const char* file_;
  int line_;
  std::string what_;
  bool fatal_;
  std::ostringstream extra_;
};

template <typename A, typename B>
std::string cmpText(const char* op, const char* ea, const char* eb, const A& a, const B& b) {
  return std::string("Expected: (") + ea + ") " + op + " (" + eb + "), actual: " + show(a) + " vs " + show(b);
}

inline bool strEq(const char* a, const char* b) {
  if (!a || !b) return a == b;
  return std::strcmp(a, b) == 0;
}
inline bool strEq(const std::string& a, const std::string& b) { return a == b; }
inline bool strEq(const char* a, const std::string& b) { return a && b == a; }
inline bool strEq(const std::string& a, const char* b) { return b && a == b; }
inline std::string strShow(const char* s) { return s ? std::string("\"") + s + "\"" : "nullptr"; }
inline std::string strShow(const std::string& s) { return "\"" + s + "\""; }

}  // namespace shim
}  // namespace testing

#define SHIM_CAT2(a, b) a##b
#define SHIM_CAT(a, b) SHIM_CAT2(a, b)

#define TEST(suite, name)                                                                    \
  static void SHIM_CAT(shim_test_, SHIM_CAT(suite, SHIM_CAT(_, name)))();                    \
  static ::testing::shim::Registrar SHIM_CAT(shim_reg_, SHIM_CAT(suite, SHIM_CAT(_, name)))( \
      #suite, #name, &SHIM_CAT(shim_test_, SHIM_CAT(suite, SHIM_CAT(_, name))));             \
  static void SHIM_CAT(shim_test_, SHIM_CAT(suite, SHIM_CAT(_, name)))()

// As googletest: the switch keeps a caller's "if (x) EXPECT_...; else ..." unambiguous, and a trailing
// "<< message" binds to the Failure, which is only built when the check fails.
#define SHIM_CHECK(cond, text, fatal) \
  switch (0)                          \
  case 0:                             \
  default:                            \
    if (cond) {                       \
    } else                            \
      ::testing::shim::Failure(__FILE__, __LINE__, (text), (fatal))

#define SHIM_CMP(op, a, b, fatal) SHIM_CHECK(((a)op(b)), ::testing::shim::cmpText(#op, #a, #b, (a), (b)), fatal)

#define EXPECT_EQ(a, b) SHIM_CMP(==, a, b, false)
#define EXPECT_NE(a, b) SHIM_CMP(!=, a, b, false)
#define EXPECT_LT(a, b) SHIM_CMP(<, a, b, false)
#define EXPECT_LE(a, b) SHIM_CMP(<=, a, b, false)
#define EXPECT_GT(a, b) SHIM_CMP(>, a, b, false)
#define EXPECT_GE(a, b) SHIM_CMP(>=, a, b, false)
#define ASSERT_EQ(a, b) SHIM_CMP(==, a, b, true)
#define ASSERT_NE(a, b) SHIM_CMP(!=, a, b, true)
#define ASSERT_LT(a, b) SHIM_CMP(<, a, b, true)
#define ASSERT_LE(a, b) SHIM_CMP(<=, a, b, true)
#define ASSERT_GT(a, b) SHIM_CMP(>, a, b, true)
#define ASSERT_GE(a, b) SHIM_CMP(>=, a, b, true)

#define EXPECT_TRUE(c) SHIM_CHECK(static_cast<bool>(c), std::string("Expected true: ") + #c, false)
#define EXPECT_FALSE(c) SHIM_CHECK(!static_cast<bool>(c), std::string("Expected false: ") + #c, false)
#define ASSERT_TRUE(c) SHIM_CHECK(static_cast<bool>(c), std::string("Expected true: ") + #c, true)
#define ASSERT_FALSE(c) SHIM_CHECK(!static_cast<bool>(c), std::string("Expected false: ") + #c, true)

#define SHIM_NEAR(a, b, tol, fatal)                                                                  \
  SHIM_CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= static_cast<double>(tol), \
             std::string("Expected |") + #a + " - " + #b + "| <= " + #tol +                          \
                 ", actual: " + ::testing::shim::show(static_cast<double>(a)) + " vs " +             \
                 ::testing::shim::show(static_cast<double>(b)),                                      \
             fatal)
#define EXPECT_NEAR(a, b, tol) SHIM_NEAR(a, b, tol, false)
#define ASSERT_NEAR(a, b, tol) SHIM_NEAR(a, b, tol, true)

#define SHIM_STR(eq, a, b, fatal)                                                                         \
  SHIM_CHECK(::testing::shim::strEq((a), (b)) == (eq),                                                    \
             std::string(eq ? "Expected equal strings: " : "Expected different strings: ") + #a + " = " + \
                 ::testing::shim::strShow(a) + ", " + #b + " = " + ::testing::shim::strShow(b),           \
             fatal)
#define EXPECT_STREQ(a, b) SHIM_STR(true, a, b, false)
#define EXPECT_STRNE(a, b) SHIM_STR(false, a, b, false)
#define ASSERT_STREQ(a, b) SHIM_STR(true, a, b, true)
#define ASSERT_STRNE(a, b) SHIM_STR(false, a, b, true)

#ifdef SHIM_MAIN
// Runs every test (or those whose "Suite.Name" contains the first argument); exit status 1 on any failure.
int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int run = 0, failed = 0;
  std::vector<std::string> failedNames;
  for (const auto& t : ::testing::shim::registry()) {
    const std::string full = std::string(t.suite) + "." + t.name;
    if (filter && full.find(filter) == std::string::npos) continue;
    run++;
    const int before = ::testing::shim::failures();
    std::fprintf(stderr, "[ RUN      ] %s\n", full.c_str());
    try {
      t.fn();
    } catch (const ::testing::shim::AssertAbort&) {
    }
    const bool ok = ::testing::shim::failures() == before;
    std::fprintf(stderr, "%s %s\n", ok ? "[       OK ]" : "[  FAILED  ]", full.c_str());
    if (!ok) {
      failed++;
      failedNames.push_back(full);
    }
  }
  std::fprintf(stderr, "[==========] %d tests ran.\n[  PASSED  ] %d tests.\n", run, run - failed);
  for (const auto& n : failedNames) std::fprintf(stderr, "[  FAILED  ] %s\n", n.c_str());
  return failed ? 1 : 0;
}
#endif
