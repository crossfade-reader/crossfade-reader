#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The calculator's arithmetic from SUMI's ToolSuite.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI),
// Copyright (c) 2025-2026 SUMI Contributors, MIT License; see NOTICE. Without UI, so it can
// be host-tested. Keys: '0'-'9', '.', 'C' (clear), 'D' (delete a digit), 'N'
// (negate), '%' (divide by 100), '+', '-', '*', '/', '='. Left-to-right
// evaluation, like a pocket calculator.
// CrossFade adds the maths row of a tall screen: 'R' (square root), 'S' (square), 'I' (1 / x) and 'P' (pi). The
// first three act on the number shown, as '%' does (after '=' that is the result); 'P' puts pi in its place. The
// number they leave is the entry for a pending operator: "9 + 16 R =" is 13, "2 * P =" is 6.28318531, and
// "9 + 16 R +" adds before taking the next operand. The root of a negative number, 1 / 0, and a result beyond a
// double (squaring again and again) show the error, as 5 / 0 does.
namespace apps::tools {

class Calculator {
 public:
  static constexpr int kMaxDigits = 12;

  Calculator() { clear(); }

  void clear() {
    value_ = 0;
    operand_ = 0;
    op_ = '\0';
    error_ = false;
    newNumber_ = true;
    haveEntry_ = false;
    snprintf(display_, sizeof(display_), "0");
  }

  const char* display() const { return display_; }
  char pendingOp() const { return op_; }
  bool error() const { return error_; }

  void press(const char key) {
    if (error_ && key != 'C') clear();
    if (key >= '0' && key <= '9') {
      digit(key);
    } else if (key == '.') {
      point();
    } else if (key == 'C') {
      clear();
    } else if (key == 'D') {
      backspace();
    } else if (key == 'N') {
      negate();
    } else if (key == '%') {
      show(value_ / 100.0);
      newNumber_ = true;
      haveEntry_ = false;
    } else if (key == 'R') {
      if (value_ < 0) {
        fail();
        return;
      }
      result(std::sqrt(value_));
    } else if (key == 'S') {
      result(value_ * value_);
    } else if (key == 'I') {
      if (value_ == 0) {
        fail();
        return;
      }
      result(1.0 / value_);
    } else if (key == 'P') {
      result(kPi);
    } else if (key == '+' || key == '-' || key == '*' || key == '/') {
      if (op_ != '\0' && haveEntry_) calculate();
      if (error_) return;
      operand_ = value_;
      op_ = key;
      newNumber_ = true;
      haveEntry_ = false;
    } else if (key == '=') {
      if (op_ != '\0') calculate();
      op_ = '\0';
      newNumber_ = true;
      haveEntry_ = false;
    }
  }

 private:
  static constexpr double kPi = 3.14159265358979323846;

  double value_ = 0;
  double operand_ = 0;
  char op_ = '\0';
  bool error_ = false;
  bool newNumber_ = true;   // the next digit starts a new number
  bool haveEntry_ = false;  // the number shown is the operand for a pending operator (typed, or from R S I P)
  char display_[24] = {};

  void fail() {
    error_ = true;
    op_ = '\0';
  }

  // The maths row's result: shown, the entry for a pending operator, and a digit after it starts a new number.
  void result(const double v) {
    if (!std::isfinite(v)) {
      fail();
      return;
    }
    show(v);
    newNumber_ = true;
    haveEntry_ = true;
  }

  int digitCount() const {
    int n = 0;
    for (const char* p = display_; *p; ++p) {
      if (*p >= '0' && *p <= '9') ++n;
    }
    return n;
  }

  void digit(const char key) {
    haveEntry_ = true;
    if (newNumber_) {
      display_[0] = key;
      display_[1] = '\0';
      newNumber_ = false;
    } else if (strcmp(display_, "0") == 0) {
      display_[0] = key;
    } else if (strcmp(display_, "-0") == 0) {
      display_[1] = key;
    } else if (digitCount() < kMaxDigits) {
      const size_t len = strlen(display_);
      display_[len] = key;
      display_[len + 1] = '\0';
    }
    value_ = atof(display_);
  }

  void point() {
    haveEntry_ = true;
    if (newNumber_) {
      snprintf(display_, sizeof(display_), "0.");
      newNumber_ = false;
    } else if (!strchr(display_, '.') && digitCount() < kMaxDigits) {
      strcat(display_, ".");
    }
  }

  void backspace() {
    if (newNumber_) return;  // A result, not an entry.
    size_t len = strlen(display_);
    if (len > 0) display_[--len] = '\0';
    if (len == 0 || strcmp(display_, "-") == 0) {
      snprintf(display_, sizeof(display_), "0");
    }
    value_ = atof(display_);
  }

  void negate() {
    if (newNumber_) {
      show(-value_);
      return;
    }
    if (display_[0] == '-') {
      memmove(display_, display_ + 1, strlen(display_));
    } else if (strlen(display_) + 1 < sizeof(display_)) {
      memmove(display_ + 1, display_, strlen(display_) + 1);
      display_[0] = '-';
    }
    value_ = atof(display_);
  }

  void calculate() {
    double result = 0;
    switch (op_) {
      case '+':
        result = operand_ + value_;
        break;
      case '-':
        result = operand_ - value_;
        break;
      case '*':
        result = operand_ * value_;
        break;
      case '/':
        if (value_ == 0) {
          fail();
          return;
        }
        result = operand_ / value_;
        break;
      default:
        return;
    }
    show(result);
  }

  void show(const double v) {
    value_ = v;
    // The range first: a double beyond long long's range does not convert (undefined behaviour).
    if (v > -1e12 && v < 1e12 && v == static_cast<long long>(v)) {
      snprintf(display_, sizeof(display_), "%lld", static_cast<long long>(v));
    } else {
      snprintf(display_, sizeof(display_), "%.9g", v);
    }
  }
};

}  // namespace apps::tools
