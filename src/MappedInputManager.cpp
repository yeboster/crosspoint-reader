#include "MappedInputManager.h"

#include <BoardConfig.h>
#include <FreeInkUICore.h>
#include <GfxRenderer.h>
#include <HalHaptics.h>

#include <algorithm>
#include <cstdlib>

#include "CrossPointSettings.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

void MappedInputManager::update(const bool deferHomeButtonAction) const {
  remoteInput.reset();
  gpio.update();
  const bool powerHeld = gpio.isPressed(HalGPIO::BTN_POWER);
  const bool powerReleased = gpio.wasReleased(HalGPIO::BTN_POWER);
  const bool sharedConfirmRelease =
      BoardConfig::ACTIVE.inputStyle == BoardConfig::InputStyle::DigitalConfirmPowerHold &&
      gpio.wasReleased(HalGPIO::BTN_CONFIRM);
  // Shared keys are physically held before the SDK emits logical Power.
  powerButtonInput.update(isPowerHeld(), powerReleased || sharedConfirmRelease,
                          (powerHeld || powerReleased) ? gpio.getPowerButtonHeldTime() : 0,
                          SETTINGS.getPowerButtonDuration());
#if !FREEINK_MCU_C3
  sideFrameAction = CrossPointSettings::IGNORE;
  updateSideChord();
#endif
  const bool pagePressed =
      SETTINGS.vibration == CrossPointSettings::VIBRATION_TOUCH_PAGE && gpio.wasCapacitivePagePressed();
  HalHaptics::feedback(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, pagePressed, SETTINGS.hapticIntensity);
  homeAction = HomeButtonAction::Ignore;
  if (gpio.hasHomeKey()) {
    homeAction = homeButtonInput.update(millis(), gpio.wasHomeKeyTapped(), gpio.wasHomeKeyLongPressed(),
                                        wasSwipe() != SwipeDir::None, gpio.wasHomeKeyPressed(),
                                        static_cast<HomeButtonAction>(SETTINGS.homeButtonTapAction),
                                        static_cast<HomeButtonAction>(SETTINGS.homeButtonDoubleTapAction),
                                        static_cast<HomeButtonAction>(SETTINGS.homeButtonLongPressAction));
    if (gpio.wasHomeKeyLongPressed() && homeAction != HomeButtonAction::Ignore) {
      HalHaptics::longPress(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, SETTINGS.hapticIntensity);
    } else if (homeAction != HomeButtonAction::Ignore) {
      HalHaptics::feedback(SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF, true, SETTINGS.hapticIntensity);
    }
  }
  powerSleepFrame = false;
  powerSingleClickFrame = false;
  const bool classifyPower =
      CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn != CrossPointSettings::IGNORE;
  if (classifyPower && !gpio.isPressed(HalGPIO::BTN_DOWN) && !powerButtonInput.suppressesHold() &&
      !wasPowerReleaseConsumed()) {
    const auto click = powerButtonClickInput.update(millis(), gpio.isPressed(HalGPIO::BTN_POWER),
                                                    wasShortPowerReleased(), gpio.getPowerButtonHeldTime());
    powerSingleClickFrame = click == PowerButtonClickInput::Click::Single;
    if (click != PowerButtonClickInput::Click::None) {
      applyButtonAction(click == PowerButtonClickInput::Click::Double ? SETTINGS.doublePwrBtn : SETTINGS.shortPwrBtn);
    }
  } else {
    powerButtonClickInput.reset();
  }
  // Without double-click classification, a short power click can still carry
  // a shortcut (see SHORT_PWRBTN).
  if (!classifyPower && homeAction == HomeButtonAction::Ignore && wasShortPowerReleased()) {
    switch (SETTINGS.shortPwrBtn) {
      case CrossPointSettings::PWR_BOOKMARK:
      case CrossPointSettings::PWR_SYNC:
      case CrossPointSettings::PWR_READER_MENU:
      case CrossPointSettings::PWR_BACK:
      case CrossPointSettings::PWR_NIGHT_MODE:
      case CrossPointSettings::PWR_DICTIONARY:
        applyButtonAction(SETTINGS.shortPwrBtn);
        break;
      case CrossPointSettings::PWR_CONFIRM:
        // Touch boards read it through wasPowerConfirmClick().
        if (!gpio.hasTouch()) applyButtonAction(SETTINGS.shortPwrBtn);
        break;
      default:
        // Other actions read the power release directly.
        break;
    }
  }
#if !FREEINK_MCU_C3
  applyButtonAction(sideFrameAction);
#endif
  if (deferHomeButtonAction) {
    deferredPowerSleepFrame = deferredPowerSleepFrame || powerSleepFrame;
  } else {
    powerSleepFrame = powerSleepFrame || deferredPowerSleepFrame;
    deferredPowerSleepFrame = false;
  }
  if (deferHomeButtonAction) {
    // Keep the first action observed during a synchronous transfer. Home must
    // still be visible now so the transfer can cancel and unwind promptly.
    // Back is not kept: the transfer consumes it, as it does the physical key.
    if (homeAction != HomeButtonAction::Ignore && homeAction != HomeButtonAction::Back &&
        deferredHomeAction == HomeButtonAction::Ignore) {
      deferredHomeAction = homeAction;
    }
  } else if (deferredHomeAction != HomeButtonAction::Ignore) {
    homeAction = deferredHomeAction;
    deferredHomeAction = HomeButtonAction::Ignore;
  }
  for (uint8_t value = 0; value <= static_cast<uint8_t>(Button::ScreenDown); ++value) {
    if (!isPressed(static_cast<Button>(value))) longPressFiredButtons &= ~(1u << value);
  }
}

void MappedInputManager::applyButtonAction(const uint8_t action) const {
  switch (action) {
    case CrossPointSettings::SLEEP:
      powerSleepFrame = true;
      break;
    case CrossPointSettings::PAGE_TURN:
      homeAction = HomeButtonAction::NextPage;
      break;
    case CrossPointSettings::FORCE_REFRESH:
      homeAction = HomeButtonAction::Refresh;
      break;
    case CrossPointSettings::FOOTNOTES:
      homeAction = HomeButtonAction::Footnotes;
      break;
    case CrossPointSettings::PWR_CONFIRM:
      homeAction = HomeButtonAction::Confirm;
      break;
    case CrossPointSettings::CREATE_CLIPPING:
      homeAction = HomeButtonAction::CreateClipping;
      break;
    case CrossPointSettings::PWR_BOOKMARK:
      homeAction = HomeButtonAction::Bookmark;
      break;
    case CrossPointSettings::PWR_SYNC:
      homeAction = HomeButtonAction::Sync;
      break;
    case CrossPointSettings::PWR_READER_MENU:
      homeAction = HomeButtonAction::ReaderMenu;
      break;
    case CrossPointSettings::PWR_FRONTLIGHT:
      homeAction = HomeButtonAction::ToggleFrontlight;
      break;
    case CrossPointSettings::PWR_BACK:
      homeAction = HomeButtonAction::Back;
      break;
    case CrossPointSettings::PWR_NIGHT_MODE:
      homeAction = HomeButtonAction::NightMode;
      break;
    case CrossPointSettings::PWR_DICTIONARY:
      homeAction = HomeButtonAction::Dictionary;
      break;
    default:
      break;
  }
}

#if !FREEINK_MCU_C3
bool MappedInputManager::supportsSideChord() {
  // Ladder and synthesized-key boards report one side key at a time.
  const auto& board = BoardConfig::ACTIVE;
  return !BoardConfig::hasTouch() && board.inputStyle == BoardConfig::InputStyle::DigitalButtons &&
         board.input.up != BoardConfig::PIN_UNASSIGNED && board.input.down != BoardConfig::PIN_UNASSIGNED;
}

namespace {
// Time a side press waits for the other side key before it counts alone.
constexpr unsigned long SIDE_CHORD_WINDOW_MS = 100;
constexpr unsigned long SIDE_HOLD_MS = 700;
}  // namespace

void MappedInputManager::updateSideChord() const {
  sideReplayPress = false;
  const bool upHeld = gpio.isPressed(HalGPIO::BTN_UP);
  const bool downHeld = gpio.isPressed(HalGPIO::BTN_DOWN);
  if (sideChord == SideChord::Held) {
    if (!sideChordDone) {
      // Hold action set: holding both keys runs it, an earlier release runs
      // the chord action.
      if (!upHeld || !downHeld) {
        sideFrameAction = SETTINGS.sideChordBtn;
        sideChordDone = true;
      } else if (millis() - sideChordAt >= SIDE_HOLD_MS) {
        sideFrameAction = SETTINGS.sideHoldBtn;
        sideChordDone = true;
      }
    }
    // Hide the chord, including its release edges, until both keys are up.
    if (upHeld || downHeld || gpio.wasReleased(HalGPIO::BTN_UP) || gpio.wasReleased(HalGPIO::BTN_DOWN)) return;
    sideChord = SideChord::Idle;
  }

  if (sideChord == SideChord::Pending) {
    const bool inWindow = millis() - sidePendingAt < SIDE_CHORD_WINDOW_MS;
    // A late loop can see the second press after the window; it still counts.
    const bool otherPressed =
        gpio.wasPressed(sidePendingButton == HalGPIO::BTN_UP ? HalGPIO::BTN_DOWN : HalGPIO::BTN_UP);
    if (upHeld && downHeld && (inWindow || otherPressed)) {
      startSideChord();
      return;
    }
    // No second key in time: replay the held-back press.
    const bool pendingHeld = sidePendingButton == HalGPIO::BTN_UP ? upHeld : downHeld;
    if (!pendingHeld || !inWindow) {
      sideReplayPress = true;
      sideChord = SideChord::Idle;
    }
    return;
  }

  // Idle. The settings only gate new chords, so turning them off mid-chord
  // still hides the keys until they are released.
  if ((SETTINGS.sideChordBtn == CrossPointSettings::IGNORE && SETTINGS.sideHoldBtn == CrossPointSettings::IGNORE) ||
      !supportsSideChord()) {
    return;
  }
  const bool upPressed = gpio.wasPressed(HalGPIO::BTN_UP);
  const bool downPressed = gpio.wasPressed(HalGPIO::BTN_DOWN);
  if (upPressed && downPressed && upHeld && downHeld) {
    startSideChord();
    return;
  }
  // Hold back a lone press. A press while the other key is already down, or a
  // press and release within one frame, passes through unchanged.
  const bool onlyPressedKeyHeld = upPressed ? upHeld && !downHeld : downHeld && !upHeld;
  if (upPressed == downPressed || !onlyPressedKeyHeld) return;
  sidePendingButton = upPressed ? HalGPIO::BTN_UP : HalGPIO::BTN_DOWN;
  sidePendingAt = millis();
  sideChord = SideChord::Pending;
}

void MappedInputManager::startSideChord() const {
  sideChord = SideChord::Held;
  sideChordAt = millis();
  sideChordDone = SETTINGS.sideHoldBtn == CrossPointSettings::IGNORE;
  if (sideChordDone) sideFrameAction = SETTINGS.sideChordBtn;
}
#endif

bool MappedInputManager::isNavDirectionSwapped() const {
  const auto orientation = renderer.getOrientation();
  return (gpio.hasTouch() || SETTINGS.frontButtonFollowOrientation) &&
         (orientation == GfxRenderer::PortraitInverted || orientation == GfxRenderer::LandscapeCounterClockwise);
}

bool MappedInputManager::areSidePageButtonsSwapped() const {
  switch (renderer.getOrientation()) {
    case GfxRenderer::Portrait:
      return false;
    case GfxRenderer::PortraitInverted:
      return true;
    case GfxRenderer::LandscapeClockwise:
    case GfxRenderer::LandscapeCounterClockwise:
      return SETTINGS.sideButtonFollowOrientation;
  }
  return false;
}

MappedInputManager::Button MappedInputManager::mapScreenDirection(const Button button) const {
  // Rows follow GfxRenderer::Orientation's declared order.
  static constexpr Button directions[][4] = {
      {Button::Left, Button::Right, Button::Up, Button::Down},
      {Button::Down, Button::Up, Button::Left, Button::Right},
      {Button::Right, Button::Left, Button::Down, Button::Up},
      {Button::Up, Button::Down, Button::Right, Button::Left},
  };

  uint8_t direction = 0;
  switch (button) {
    case Button::ScreenLeft:
      direction = 0;
      break;
    case Button::ScreenRight:
      direction = 1;
      break;
    case Button::ScreenUp:
      direction = 2;
      break;
    case Button::ScreenDown:
      direction = 3;
      break;
    default:
      return button;
  }

  const uint8_t orientation =
      SETTINGS.frontButtonFollowOrientation ? static_cast<uint8_t>(renderer.getOrientation()) : 0;
  return directions[orientation][direction];
}

bool MappedInputManager::mapButton(const Button button, bool (HalGPIO::*fn)(uint8_t) const) const {
  const auto sideLayout = SETTINGS.sideButtonLayout;

  switch (button) {
    case Button::Back:
      // Logical Back maps to user-configured front button.
      return readButton(SETTINGS.frontButtonBack, fn);
    case Button::Confirm:
      // Logical Confirm maps to user-configured front button.
      return readButton(SETTINGS.frontButtonConfirm, fn);
    case Button::Left:
      // Logical Left maps to user-configured front button.
      return readButton(SETTINGS.frontButtonLeft, fn);
    case Button::Right:
      // Logical Right maps to user-configured front button.
      return readButton(SETTINGS.frontButtonRight, fn);
    case Button::Up:
      // Side buttons remain fixed for Up/Down.
      return readButton(HalGPIO::BTN_UP, fn);
    case Button::Down:
      // Side buttons remain fixed for Up/Down.
      return readButton(HalGPIO::BTN_DOWN, fn);
    case Button::Power:
      // Power button bypasses remapping.
      return readButton(HalGPIO::BTN_POWER, fn);
    case Button::PageBack:
      // Reader page navigation uses side buttons and can be swapped via settings.
      switch (sideLayout) {
        case CrossPointSettings::PREV_NEXT:
          return readButton(areSidePageButtonsSwapped() ? HalGPIO::BTN_DOWN : HalGPIO::BTN_UP, fn);
        case CrossPointSettings::NEXT_PREV:
          return readButton(areSidePageButtonsSwapped() ? HalGPIO::BTN_UP : HalGPIO::BTN_DOWN, fn);
        case CrossPointSettings::PREV_PREV:
          return readButton(HalGPIO::BTN_UP, fn) || readButton(HalGPIO::BTN_DOWN, fn);
        case CrossPointSettings::NEXT_NEXT:
        case CrossPointSettings::SIDE_BUTTONS_DISABLED:
        default:
          return false;
      }
    case Button::PageForward:
      // Reader page navigation uses side buttons and can be swapped via settings.
      switch (sideLayout) {
        case CrossPointSettings::PREV_NEXT:
          return readButton(areSidePageButtonsSwapped() ? HalGPIO::BTN_UP : HalGPIO::BTN_DOWN, fn);
        case CrossPointSettings::NEXT_PREV:
          return readButton(areSidePageButtonsSwapped() ? HalGPIO::BTN_DOWN : HalGPIO::BTN_UP, fn);
        case CrossPointSettings::NEXT_NEXT:
          return readButton(HalGPIO::BTN_UP, fn) || readButton(HalGPIO::BTN_DOWN, fn);
        case CrossPointSettings::PREV_PREV:
        case CrossPointSettings::SIDE_BUTTONS_DISABLED:
        default:
          return false;
      }
    case Button::NavNext:
      return isNavDirectionSwapped() ? (mapButton(Button::Up, fn) || mapButton(Button::Left, fn))
                                     : (mapButton(Button::Down, fn) || mapButton(Button::Right, fn));
    case Button::NavPrevious:
      return isNavDirectionSwapped() ? (mapButton(Button::Down, fn) || mapButton(Button::Right, fn))
                                     : (mapButton(Button::Up, fn) || mapButton(Button::Left, fn));
    case Button::ScreenLeft:
    case Button::ScreenRight:
    case Button::ScreenUp:
    case Button::ScreenDown:
      return mapButton(mapScreenDirection(button), fn);
  }

  return false;
}

bool MappedInputManager::readButton(const uint8_t index, bool (HalGPIO::*fn)(uint8_t) const) const {
#if !FREEINK_MCU_C3
  const bool sideKey = index == HalGPIO::BTN_UP || index == HalGPIO::BTN_DOWN;
  if (sideKey && sideChord == SideChord::Held &&
      (fn == &HalGPIO::wasPressed || fn == &HalGPIO::wasReleased || fn == &HalGPIO::isPressed)) {
    return false;
  }
  if (sideKey && fn == &HalGPIO::wasPressed && index == sidePendingButton) {
    if (sideReplayPress) return true;
    if (sideChord == SideChord::Pending) return false;
  }
#endif
  return (gpio.*fn)(index);
}

namespace {
constexpr unsigned long TOUCH_DOWN_SELECT_DELAY_MS = 90;
constexpr unsigned long TOUCH_HELD_OVERRIDE_WINDOW_MS = 250;
}  // namespace

bool MappedInputManager::hasTouch() const { return gpio.hasTouch(); }

void MappedInputManager::rememberTouchHeldTime() const {
  touchHeldOverrideValid = true;
  touchHeldOverrideMs = gpio.lastTouchHeldMs();
  touchHeldOverrideAt = millis();
}

bool MappedInputManager::wasScreenTapped(int& x, int& y) const {
  float nx = 0.0f;
  float ny = 0.0f;
  if (!gpio.wasTouchTap(nx, ny)) return false;
  int tapX = 0;
  int tapY = 0;
  renderer.tapToLogical(nx, ny, tapX, tapY);
  // A tap on the header back button is Button::Back (wasBackGesture), not a
  // screen tap: screens that route every tap (the keyboard's key router)
  // would otherwise swallow it before their Back check.
  if (HeaderBackTapTarget::contains(tapX, tapY)) return false;
  x = tapX;
  y = tapY;
  rememberTouchHeldTime();
  return true;
}

bool MappedInputManager::wasScreenTouchPressed(int& x, int& y) const {
  float nx = 0.0f;
  float ny = 0.0f;
  if (!gpio.wasTouchDown(nx, ny)) return false;
  renderer.tapToLogical(nx, ny, x, y);
  return true;
}

bool MappedInputManager::wasScreenTouchDown(int& x, int& y) const {
  float nx = 0.0f;
  float ny = 0.0f;
  unsigned long heldMs = 0;
  if (!gpio.isTouchTapCandidate(nx, ny, heldMs)) return false;
  if (heldMs < TOUCH_DOWN_SELECT_DELAY_MS) return false;
  renderer.tapToLogical(nx, ny, x, y);
  return true;
}

bool MappedInputManager::wasScreenLongPress(int& x, int& y) const {
  float nx = 0.0f;
  float ny = 0.0f;
  if (!gpio.wasTouchLongPress(nx, ny)) return false;
  // Consuming the long-press implies acting on it: suppress the rest of the
  // contact so the finger lift can't also tap whatever the action opened.
  gpio.suppressTouchContact();
  renderer.tapToLogical(nx, ny, x, y);
  return true;
}

bool MappedInputManager::isScreenTouchHeld(int& x, int& y) const {
  // Live contact position while the finger is down (no tap-slop gate) — drag tracking.
  float nx = 0.0f;
  float ny = 0.0f;
  if (!gpio.isTouchHeldAt(nx, ny)) return false;
  renderer.tapToLogical(nx, ny, x, y);
  return true;
}

bool MappedInputManager::wasScreenTouchReleased() const { return gpio.wasTouchReleased(); }

MappedInputManager::RowTouch MappedInputManager::rowTouch(int& row, const int top, const int rowStep,
                                                          const int rowCount, const int xStart, const int xEnd,
                                                          const int rowHeight) const {
  if (rowStep <= 0 || rowCount <= 0) return RowTouch::None;
  const auto hit = [&](const int x, const int y) {
    if (x < xStart || x >= xEnd || y < top) return false;
    const int r = (y - top) / rowStep;
    if (r >= rowCount) return false;
    if (rowHeight > 0 && (y - top) % rowStep >= rowHeight) return false;
    row = r;
    return true;
  };
  int x = 0;
  int y = 0;
  if (wasScreenTouchDown(x, y) && hit(x, y)) return RowTouch::Down;
  if (wasScreenTapped(x, y) && hit(x, y)) return RowTouch::Tap;
  return RowTouch::None;
}

MappedInputManager::RowTouch MappedInputManager::colTouch(int& col, const int left, const int colStep,
                                                          const int colCount, const int yStart, const int yEnd,
                                                          const int colWidth) const {
  if (colStep <= 0 || colCount <= 0) return RowTouch::None;
  const auto hit = [&](const int x, const int y) {
    if (y < yStart || y >= yEnd || x < left) return false;
    const int c = (x - left) / colStep;
    if (c >= colCount) return false;
    if (colWidth > 0 && (x - left) % colStep >= colWidth) return false;
    col = c;
    return true;
  };
  int x = 0;
  int y = 0;
  if (wasScreenTouchDown(x, y) && hit(x, y)) return RowTouch::Down;
  if (wasScreenTapped(x, y) && hit(x, y)) return RowTouch::Tap;
  return RowTouch::None;
}

bool MappedInputManager::decodeSwipe(int& sx, int& sy, int& ex, int& ey) const {
  float nxs = 0.0f;
  float nys = 0.0f;
  float nxe = 0.0f;
  float nye = 0.0f;
  if (!gpio.wasSwipe(nxs, nys, nxe, nye)) return false;
  renderer.tapToLogical(nxs, nys, sx, sy);
  renderer.tapToLogical(nxe, nye, ex, ey);
  return true;
}

MappedInputManager::SwipeDir MappedInputManager::wasSwipe(int* startX, int* startY) const {
  int sx = 0;
  int sy = 0;
  int ex = 0;
  int ey = 0;
  if (!decodeSwipe(sx, sy, ex, ey)) return SwipeDir::None;
  if (startX) *startX = sx;
  if (startY) *startY = sy;
  switch (fui::swipeDirection(sx, sy, ex, ey)) {
    case fui::SwipeDir::Left:
      return SwipeDir::Left;
    case fui::SwipeDir::Right:
      return SwipeDir::Right;
    case fui::SwipeDir::Up:
      return SwipeDir::Up;
    case fui::SwipeDir::Down:
      return SwipeDir::Down;
    default:
      return SwipeDir::None;
  }
}

// Edge classification (which swipe counts as an edge gesture) lives in the
// SDK; only the MEANING of each edge — back, menu, home, light panel, and the
// home-key remap — is decided here.
bool MappedInputManager::wasEdgeSwipe(const freeink::ui::ScreenEdge edge) const {
  int sx = 0;
  int sy = 0;
  int ex = 0;
  int ey = 0;
  if (!decodeSwipe(sx, sy, ex, ey)) return false;
  const bool hit = fui::edgeSwipe(edge, sx, sy, ex, ey, renderer.getScreenWidth(), renderer.getScreenHeight());
  if (hit) rememberTouchHeldTime();
  return hit;
}

bool MappedInputManager::wasBackGesture() const {
  // Tap on the header back button (rect recorded by BaseTheme::drawHeader;
  // empty on screens without one). Folded into Button::Back alongside the
  // swipe so every activity's existing Back handling picks it up.
  float nx = 0.0f;
  float ny = 0.0f;
  if (gpio.wasTouchTap(nx, ny)) {
    int tapX = 0;
    int tapY = 0;
    renderer.tapToLogical(nx, ny, tapX, tapY);
    if (HeaderBackTapTarget::contains(tapX, tapY)) {
      rememberTouchHeldTime();
      return true;
    }
  }
  // Back = left-to-right swipe starting near the left edge. Edge-anchored so that
  // mid-screen horizontal swipes stay available to activities that consume
  // SwipeDir::Left/Right (e.g. percent selection, image viewer).
  return wasEdgeSwipe(fui::ScreenEdge::Left);
}

bool MappedInputManager::wasTopEdgeDownSwipe() const { return wasEdgeSwipe(fui::ScreenEdge::Top); }

bool MappedInputManager::wasBottomEdgeUpSwipe() const { return wasEdgeSwipe(fui::ScreenEdge::Bottom); }

bool MappedInputManager::wasMenuGesture() const { return wasTopEdgeDownSwipe(); }

bool MappedInputManager::wasReaderMenuSwipeUp() const { return gpio.hasHomeKey() && wasBottomEdgeUpSwipe(); }

bool MappedInputManager::wasHomeGesture() const {
  return gpio.hasHomeKey() ? homeAction == HomeButtonAction::Home : wasBottomEdgeUpSwipe();
}

bool MappedInputManager::wasLightPanelGesture() const { return wasTopEdgeDownSwipe(); }

#if FREEINK_CAP_TOUCH
bool MappedInputManager::wasPowerConfirmClick() const {
  if (!gpio.hasTouch() || SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::PWR_CONFIRM) return false;
  if (CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn != CrossPointSettings::IGNORE) return false;
  return wasShortPowerReleased();
}
#endif

bool MappedInputManager::injectRemoteClick(const RemoteButton button) {
  if (gpio.wasAnyPressed() || gpio.wasAnyReleased() || isPressed(Button::Confirm) || isPressed(Button::Back))
    return false;
  return remoteInput.click(button);
}

bool MappedInputManager::wasPressed(const Button button) const {
  if (button == Button::Confirm && remoteInput.button == RemoteButton::Confirm) return true;
  if (button == Button::Back && remoteInput.button == RemoteButton::Back) return true;
  if ((button == Button::NavNext || button == Button::Right) && remoteInput.button == RemoteButton::Next) return true;
  if ((button == Button::NavPrevious || button == Button::Left) && remoteInput.button == RemoteButton::Previous)
    return true;
  if (button == Button::Confirm && homeAction == HomeButtonAction::Confirm) return true;
  if (button == Button::Back && (homeAction == HomeButtonAction::Back || wasBackGesture())) return true;
#if FREEINK_CAP_TOUCH
  if (button == Button::Confirm && wasPowerConfirmClick()) return true;
#endif
  return mapButton(button, &HalGPIO::wasPressed);
}

bool MappedInputManager::wasReleased(const Button button) const {
  if (button == Button::Power && CrossPointSettings::hasPowerDoubleClick() &&
      SETTINGS.doublePwrBtn != CrossPointSettings::IGNORE) {
    return false;  // Classified clicks are dispatched once through homeAction.
  }
  if (button == Button::Confirm && remoteInput.button == RemoteButton::Confirm) return true;
  if (button == Button::Back && remoteInput.button == RemoteButton::Back) return true;
  if ((button == Button::NavNext || button == Button::Right) && remoteInput.button == RemoteButton::Next) return true;
  if ((button == Button::NavPrevious || button == Button::Left) && remoteInput.button == RemoteButton::Previous)
    return true;
  if (button == Button::Confirm && homeAction == HomeButtonAction::Confirm) return true;
  if (button == Button::Back && (homeAction == HomeButtonAction::Back || wasBackGesture())) return true;
#if FREEINK_CAP_TOUCH
  if (button == Button::Confirm && wasPowerConfirmClick()) return true;
#endif
  return mapButton(button, &HalGPIO::wasReleased);
}

bool MappedInputManager::wasLongPressed(const Button button, const unsigned long thresholdMs) const {
  if (!isPressed(button)) return false;
  const uint16_t bit = 1u << static_cast<uint8_t>(button);
  if ((longPressFiredButtons & bit) != 0 || getHeldTime() < thresholdMs) return false;
  longPressFiredButtons |= bit;
  suppressNextRelease(button);
  if (mapButton(button, &HalGPIO::isCapacitivePagePressed)) {
    HalHaptics::longPress(SETTINGS.vibration == CrossPointSettings::VIBRATION_TOUCH_PAGE, SETTINGS.hapticIntensity);
  }
  return true;
}

void MappedInputManager::suppressNextRelease(const Button button) const {
  suppressedReleaseButtons |= 1u << static_cast<uint8_t>(button);
}

bool MappedInputManager::consumeSuppressedRelease() const {
  uint16_t released = 0;
  for (uint8_t value = 0; value <= static_cast<uint8_t>(Button::ScreenDown); ++value) {
    const uint16_t bit = 1u << value;
    if ((suppressedReleaseButtons & bit) != 0 && mapButton(static_cast<Button>(value), &HalGPIO::wasReleased)) {
      released |= bit;
    }
  }
  suppressedReleaseButtons &= ~released;
  return released != 0;
}

bool MappedInputManager::isPressed(const Button button) const { return mapButton(button, &HalGPIO::isPressed); }

unsigned long MappedInputManager::getHeldTime() const {
  // A mapped action has its own meaning, independent of the contact duration.
  if (hasRemoteClick() || homeAction != HomeButtonAction::Ignore) return 0;
  if (!gpio.wasAnyPressed() && !gpio.wasAnyReleased() && touchHeldOverrideValid &&
      millis() - touchHeldOverrideAt <= TOUCH_HELD_OVERRIDE_WINDOW_MS) {
    return touchHeldOverrideMs;
  }
  touchHeldOverrideValid = false;
  return gpio.getHeldTime();
}

MappedInputManager::Labels MappedInputManager::mapLabels(const char* back, const char* confirm, const char* previous,
                                                         const char* next) const {
  const bool swapLabels = isNavDirectionSwapped();
  const char* leftLabel = swapLabels ? next : previous;
  const char* rightLabel = swapLabels ? previous : next;

  return mapFrontLabels(back, confirm, leftLabel, rightLabel);
}

MappedInputManager::Labels MappedInputManager::mapDirectionalLabels(const char* back, const char* confirm,
                                                                    const char* left, const char* right, const char* up,
                                                                    const char* down) const {
  const auto labelForButton = [&](const Button rawButton) {
    if (mapScreenDirection(Button::ScreenLeft) == rawButton) return left;
    if (mapScreenDirection(Button::ScreenRight) == rawButton) return right;
    if (mapScreenDirection(Button::ScreenUp) == rawButton) return up;
    if (mapScreenDirection(Button::ScreenDown) == rawButton) return down;
    return "";
  };
  return mapFrontLabels(back, confirm, labelForButton(Button::Left), labelForButton(Button::Right));
}

MappedInputManager::Labels MappedInputManager::mapFrontLabels(const char* back, const char* confirm, const char* left,
                                                              const char* right) const {
  // Build the label order based on the configured hardware mapping.
  auto labelForHardware = [&](uint8_t hw) -> const char* {
    // Compare against configured logical roles and return the matching label.
    if (hw == SETTINGS.frontButtonBack) {
      return back;
    }
    if (hw == SETTINGS.frontButtonConfirm) {
      return confirm;
    }
    if (hw == SETTINGS.frontButtonLeft) {
      return left;
    }
    if (hw == SETTINGS.frontButtonRight) {
      return right;
    }
    return "";
  };

  const auto buttons = frontButtonsInPhysicalOrder();
  return {labelForHardware(buttons[0]), labelForHardware(buttons[1]), labelForHardware(buttons[2]),
          labelForHardware(buttons[3])};
}

std::array<uint8_t, 4> MappedInputManager::frontButtonsInPhysicalOrder() {
  if (BoardConfig::isOnePage()) {
    return {HalGPIO::BTN_BACK, HalGPIO::BTN_LEFT, HalGPIO::BTN_RIGHT, HalGPIO::BTN_CONFIRM};
  }
  return {HalGPIO::BTN_BACK, HalGPIO::BTN_CONFIRM, HalGPIO::BTN_LEFT, HalGPIO::BTN_RIGHT};
}

int MappedInputManager::getPressedFrontButton() const {
  // Scan the raw front buttons in hardware order.
  // This bypasses remapping so the remap activity can capture physical presses.
  if (gpio.wasPressed(HalGPIO::BTN_BACK)) {
    return HalGPIO::BTN_BACK;
  }
  if (gpio.wasPressed(HalGPIO::BTN_CONFIRM)) {
    return HalGPIO::BTN_CONFIRM;
  }
  if (gpio.wasPressed(HalGPIO::BTN_LEFT)) {
    return HalGPIO::BTN_LEFT;
  }
  if (gpio.wasPressed(HalGPIO::BTN_RIGHT)) {
    return HalGPIO::BTN_RIGHT;
  }
  return -1;
}
