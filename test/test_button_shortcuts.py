"""Run with python3 test/test_button_shortcuts.py (requires a host C++ compiler)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "src/MappedInputManager.cpp").read_text()
settings_header = (ROOT / "src/CrossPointSettings.h").read_text()
power_actions = "enum SHORT_PWRBTN {" + settings_header.split(
    "enum SHORT_PWRBTN {", 1
)[1].split("};", 1)[0] + "};"
# Exercise the production side-chord, power-action and edge-query methods.
methods = []
for signature, following in (
    ("void MappedInputManager::update(", "bool MappedInputManager::isNavDirectionSwapped("),
    ("bool MappedInputManager::wasPressed(", "bool MappedInputManager::wasLongPressed("),
    ("bool MappedInputManager::isPressed(", "MappedInputManager::Labels MappedInputManager::mapLabels("),
    ("bool MappedInputManager::readButton(", "namespace {"),
):
    methods.append(signature + source.split(signature, 1)[1].split(following, 1)[0])

stub = r"""
#pragma once
#include <cstdint>
struct HalGPIO {
  static constexpr uint8_t BTN_BACK = 0, BTN_CONFIRM = 1, BTN_UP = 4, BTN_DOWN = 5, BTN_POWER = 6;
  bool next[7]{}, down[7]{}, prev[7]{};
  unsigned long powerHeld = 100;
  void update() {
    for (int i = 0; i < 7; ++i) {
      prev[i] = down[i];
      down[i] = next[i];
    }
  }
  bool wasPressed(uint8_t b) const { return down[b] && !prev[b]; }
  bool wasReleased(uint8_t b) const { return !down[b] && prev[b]; }
  bool isPressed(uint8_t b) const { return down[b]; }
  bool isPowerButtonPhysicallyPressed() const { return down[BTN_POWER]; }
  bool wasAnyPressed() const {
    for (uint8_t i = 0; i < 7; ++i) if (wasPressed(i)) return true;
    return false;
  }
  bool wasAnyReleased() const {
    for (uint8_t i = 0; i < 7; ++i) if (wasReleased(i)) return true;
    return false;
  }
  unsigned long getHeldTime() const { return 100; }
  unsigned long getPowerButtonHeldTime() const { return powerHeld; }
  bool hasTouch() const { return false; }
  bool wasCapacitivePagePressed() const { return false; }
  bool hasHomeKey() const { return false; }
  bool wasHomeKeyTapped() const { return false; }
  bool wasHomeKeyLongPressed() const { return false; }
  bool wasHomeKeyPressed() const { return false; }
};
"""
harness = r"""
#include <cassert>
#include "MappedInputManager.h"
class GfxRenderer {};
namespace BoardConfig {
  enum class InputStyle { DigitalButtons, DigitalConfirmPowerHold };
  constexpr uint8_t PIN_UNASSIGNED = 0xFF;
  struct {
    InputStyle inputStyle = InputStyle::DigitalButtons;
    struct { uint8_t up = 4, down = 5; } input;
  } ACTIVE;
  bool hasTouch() { return false; }
}
unsigned long nowMs = 1000;
unsigned long millis() { return nowMs; }
constexpr unsigned long TOUCH_HELD_OVERRIDE_WINDOW_MS = 250;
struct CrossPointSettings {
  enum { VIBRATION_OFF, VIBRATION_TOUCH_PAGE };
  POWER_ACTIONS
  int shortPwrBtn = IGNORE, doublePwrBtn = IGNORE, sideChordBtn = IGNORE, sideHoldBtn = IGNORE;
  static bool hasPowerDoubleClick() { return true; }
  int vibration = VIBRATION_OFF, hapticIntensity = 0;
  int homeButtonTapAction = 0, homeButtonDoubleTapAction = 0, homeButtonLongPressAction = 0;
  uint16_t getPowerButtonDuration() const { return 400; }
} SETTINGS;
struct HalHaptics {
  static void feedback(bool, bool, int) {}
  static void longPress(bool, int) {}
};
// Button values Back..Power match the stub's physical indexes.
bool MappedInputManager::mapButton(Button b, bool (HalGPIO::*fn)(uint8_t) const) const {
  return readButton(static_cast<uint8_t>(b), fn);
}
bool MappedInputManager::wasBackGesture() const { return false; }
MappedInputManager::SwipeDir MappedInputManager::wasSwipe(int*, int*) const { return SwipeDir::None; }
""" + "\n".join(methods) + r"""
HalGPIO gpio;
GfxRenderer renderer;
MappedInputManager input(gpio, renderer);
using Button = MappedInputManager::Button;
using S = CrossPointSettings;

void frame(unsigned long advanceMs) {
  nowMs += advanceMs;
  input.update();
}
bool clicked(Button b) { return input.wasPressed(b) && input.wasReleased(b); }
bool quiet(Button b) { return !input.wasPressed(b) && !input.wasReleased(b); }
bool action(HomeButtonAction a) { return input.homeButtonAction() == a; }

void sideChord() {
  // Disabled: a side press passes straight through.
  gpio.next[HalGPIO::BTN_UP] = true;
  frame(10);
  assert(input.wasPressed(Button::Up));
  gpio.next[HalGPIO::BTN_UP] = false;
  frame(10);
  assert(input.wasReleased(Button::Up));

  SETTINGS.sideChordBtn = S::PWR_CONFIRM;
  // A lone press is held back until the window ends, then replayed once.
  gpio.next[HalGPIO::BTN_UP] = true;
  frame(10);
  assert(!input.wasPressed(Button::Up) && input.isPressed(Button::Up));
  frame(50);
  assert(!input.wasPressed(Button::Up));
  frame(50);
  assert(input.wasPressed(Button::Up) && quiet(Button::Confirm));
  frame(10);
  assert(!input.wasPressed(Button::Up));
  gpio.next[HalGPIO::BTN_UP] = false;
  frame(10);
  assert(input.wasReleased(Button::Up));

  // A quick tap gets both edges in its release frame.
  gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(10);
  assert(!input.wasPressed(Button::Down));
  gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(30);
  assert(clicked(Button::Down));

  // Second key inside the window: one Confirm, side keys hidden until both are up.
  gpio.next[HalGPIO::BTN_UP] = true;
  frame(10);
  gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(40);
  assert(clicked(Button::Confirm) && input.getHeldTime() == 0);
  assert(quiet(Button::Up) && quiet(Button::Down));
  assert(!input.isPressed(Button::Up) && !input.isPressed(Button::Down));
  frame(500);
  assert(quiet(Button::Confirm) && !input.isPressed(Button::Down));
  gpio.next[HalGPIO::BTN_UP] = false;
  frame(10);
  assert(quiet(Button::Up) && quiet(Button::Confirm));
  gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(quiet(Button::Down) && quiet(Button::Confirm));
  frame(10);

  // Both keys in the same frame.
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(10);
  assert(clicked(Button::Confirm));
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(quiet(Button::Up) && quiet(Button::Down));
  frame(10);

  // A late loop sees the second press after the window: still a chord.
  gpio.next[HalGPIO::BTN_UP] = true;
  frame(10);
  gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(250);
  assert(clicked(Button::Confirm) && quiet(Button::Up) && quiet(Button::Down));
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(quiet(Button::Up) && quiet(Button::Down));
  frame(10);

  // A second key after the window is a normal press, not a chord.
  gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(10);
  frame(100);
  assert(input.wasPressed(Button::Down));
  gpio.next[HalGPIO::BTN_UP] = true;
  frame(10);
  assert(input.wasPressed(Button::Up) && quiet(Button::Confirm));
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(input.wasReleased(Button::Up) && input.wasReleased(Button::Down));

  // Turning the setting off with the chord keeps the keys hidden until release.
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(10);
  assert(clicked(Button::Confirm));
  SETTINGS.sideChordBtn = S::IGNORE;
  frame(600);
  assert(!input.isPressed(Button::Up) && !input.isPressed(Button::Down));
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(quiet(Button::Up) && quiet(Button::Down));
  frame(10);

  // Boards that cannot read both side keys never hold a press back.
  SETTINGS.sideChordBtn = S::PWR_CONFIRM;
  BoardConfig::ACTIVE.input.up = BoardConfig::PIN_UNASSIGNED;
  gpio.next[HalGPIO::BTN_UP] = true;
  frame(10);
  assert(input.wasPressed(Button::Up));
  gpio.next[HalGPIO::BTN_UP] = false;
  frame(10);
  BoardConfig::ACTIVE.input.up = 4;

  // The chord can act as Back instead.
  SETTINGS.sideChordBtn = S::PWR_BACK;
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(10);
  assert(clicked(Button::Back) && quiet(Button::Confirm) && input.getHeldTime() == 0);
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(quiet(Button::Back) && quiet(Button::Up) && quiet(Button::Down));
  frame(10);

  // Or start a clipping, with no button reported.
  SETTINGS.sideChordBtn = S::CREATE_CLIPPING;
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(10);
  assert(action(HomeButtonAction::CreateClipping) && quiet(Button::Confirm) && quiet(Button::Back) &&
         quiet(Button::Up));
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(action(HomeButtonAction::Ignore) && quiet(Button::Down));
  frame(10);

  // Sleep uses the same one-frame flag as the power button.
  SETTINGS.sideChordBtn = S::SLEEP;
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = true;
  frame(10);
  assert(input.powerSleepClick() && action(HomeButtonAction::Ignore));
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(!input.powerSleepClick());
  frame(10);
  SETTINGS.sideChordBtn = S::IGNORE;
}

void powerClick(unsigned long heldMs) {
  gpio.powerHeld = 0;
  gpio.next[HalGPIO::BTN_POWER] = true;
  frame(10);
  gpio.powerHeld = heldMs;
  gpio.next[HalGPIO::BTN_POWER] = false;
  frame(heldMs);
}

void powerShortcuts() {
  input.beginPowerInput(false, false);
  // Without a double-click action, a short click acts at once.
  SETTINGS.shortPwrBtn = S::PWR_BACK;
  powerClick(100);
  assert(clicked(Button::Back) && input.getHeldTime() == 0);
  frame(10);
  assert(quiet(Button::Back));
  // A long press is not a short click.
  powerClick(900);
  assert(quiet(Button::Back));
  frame(10);
  // Confirm works on button boards too.
  SETTINGS.shortPwrBtn = S::PWR_CONFIRM;
  powerClick(100);
  assert(clicked(Button::Confirm) && quiet(Button::Back));
  frame(10);
  SETTINGS.shortPwrBtn = S::PWR_NIGHT_MODE;
  powerClick(100);
  assert(action(HomeButtonAction::NightMode) && quiet(Button::Confirm));
  frame(10);
  assert(action(HomeButtonAction::Ignore));
  SETTINGS.shortPwrBtn = S::PWR_DICTIONARY;
  powerClick(100);
  assert(action(HomeButtonAction::Dictionary));
  frame(10);

  // With a double-click action, a single click waits out the window.
  SETTINGS.shortPwrBtn = S::PWR_CONFIRM;
  SETTINGS.doublePwrBtn = S::PWR_BACK;
  powerClick(100);
  assert(quiet(Button::Confirm) && quiet(Button::Back));
  frame(450);
  assert(quiet(Button::Confirm));
  frame(60);
  assert(clicked(Button::Confirm) && quiet(Button::Back));
  frame(10);
  assert(quiet(Button::Confirm));
  powerClick(100);
  powerClick(100);
  assert(clicked(Button::Back) && quiet(Button::Confirm) && input.getHeldTime() == 0);
  frame(600);
  assert(quiet(Button::Back) && quiet(Button::Confirm));
  SETTINGS.doublePwrBtn = S::PWR_NIGHT_MODE;
  powerClick(100);
  powerClick(100);
  assert(action(HomeButtonAction::NightMode) && quiet(Button::Back) && quiet(Button::Confirm));
  frame(600);
  assert(action(HomeButtonAction::Ignore) && quiet(Button::Confirm));
  SETTINGS.doublePwrBtn = S::IGNORE;
  SETTINGS.shortPwrBtn = S::IGNORE;
  frame(10);
}

void pressSides(bool held) {
  gpio.next[HalGPIO::BTN_UP] = gpio.next[HalGPIO::BTN_DOWN] = held;
  frame(10);
}

void sideHold() {
  // Hold set: a short chord acts on release, a long one runs the hold action.
  SETTINGS.sideChordBtn = S::PWR_CONFIRM;
  SETTINGS.sideHoldBtn = S::PWR_NIGHT_MODE;
  pressSides(true);
  assert(quiet(Button::Confirm) && quiet(Button::Up) && quiet(Button::Down));
  frame(200);
  assert(quiet(Button::Confirm) && action(HomeButtonAction::Ignore));
  pressSides(false);
  assert(clicked(Button::Confirm) && quiet(Button::Up) && quiet(Button::Down) && input.getHeldTime() == 0);
  frame(10);
  assert(quiet(Button::Confirm));

  pressSides(true);
  frame(699);
  assert(action(HomeButtonAction::Ignore));
  frame(1);
  assert(action(HomeButtonAction::NightMode) && quiet(Button::Confirm));
  frame(500);
  assert(action(HomeButtonAction::Ignore) && quiet(Button::Up));
  pressSides(false);
  assert(quiet(Button::Confirm) && quiet(Button::Up) && quiet(Button::Down) && action(HomeButtonAction::Ignore));
  frame(10);

  // Releasing one key first still counts as a short chord.
  pressSides(true);
  gpio.next[HalGPIO::BTN_UP] = false;
  frame(100);
  assert(clicked(Button::Confirm) && quiet(Button::Up));
  frame(800);
  assert(quiet(Button::Confirm) && action(HomeButtonAction::Ignore) && quiet(Button::Down));
  gpio.next[HalGPIO::BTN_DOWN] = false;
  frame(10);
  assert(quiet(Button::Down));
  frame(10);

  // Hold only: the short chord does nothing, the hold maps to a reader action.
  SETTINGS.sideChordBtn = S::IGNORE;
  SETTINGS.sideHoldBtn = S::PWR_READER_MENU;
  pressSides(true);
  pressSides(false);
  assert(quiet(Button::Confirm) && action(HomeButtonAction::Ignore) && quiet(Button::Up));
  frame(10);
  pressSides(true);
  frame(700);
  assert(action(HomeButtonAction::ReaderMenu));
  pressSides(false);
  frame(10);
  // A lone side press is still held back for the chord window.
  gpio.next[HalGPIO::BTN_UP] = true;
  frame(10);
  assert(!input.wasPressed(Button::Up));
  frame(100);
  assert(input.wasPressed(Button::Up));
  gpio.next[HalGPIO::BTN_UP] = false;
  frame(10);
  SETTINGS.sideHoldBtn = S::IGNORE;
}

int main() {
  input.update();
  sideChord();
  powerShortcuts();
  sideHold();
}
"""
harness = harness.replace("POWER_ACTIONS", power_actions)
with tempfile.TemporaryDirectory() as directory:
    directory = Path(directory)
    (directory / "HalGPIO.h").write_text(stub)
    cpp = directory / "button_shortcuts.cpp"
    executable = directory / "button_shortcuts"
    cpp.write_text("#include <initializer_list>\n" + harness)
    subprocess.run([
        "c++", "-std=c++20", "-DFREEINK_CAP_TOUCH=0", "-I", str(directory),
        "-I", str(ROOT / "src"), str(cpp), "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)
print("Button shortcut regression checks passed")
