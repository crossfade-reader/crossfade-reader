#pragma once

struct TestDisplay {
  int getDisplayWidth() const { return 480; }
  int getDisplayHeight() const { return 800; }
};
inline TestDisplay display;
