#include <SDL.h>
#include <unistd.h>

#include "Arduino.h"
#include "HalDisplay.h"
#include "HalGPIO.h"
#include "SimShot.h"

extern void setup();
extern void loop();
extern HalDisplay display;  // defined in HalDisplay.cpp

int main(int argc, char** argv) {
  setup();
  SimShot::init();
  while (!display.shouldQuit()) {
    gpio.beginFrame();
    loop();
    display.presentIfNeeded();
    SimShot::tick();
    delay(1);
  }
  if (!SimShot::headless()) SDL_Quit();
  // Skip global destructors: the render task is an infinite loop running against them.
  _exit(0);
}
