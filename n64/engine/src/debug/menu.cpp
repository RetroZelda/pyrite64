/**
* @copyright 2024 - Max Bebök
* @license MIT
*/
#include "../../include/debug/menu.h"
#include "debug/debugDraw.h"

namespace
{
  int holdFrames = 0;
  enum class HoldDir { NONE, LEFT, RIGHT };
  HoldDir holdDir = HoldDir::NONE;

  // Holding D-up or D-down repeats after a delay, as left and right do, without wrapping around the ends.
  // Only the D-pad: games read every other button, the C buttons too, while the overlay is open.
  constexpr int MOVE_REPEAT_DELAY = 20;
  constexpr int MOVE_REPEAT_STEP = 2;
  int moveHoldFrames = 0;
  int moveHoldDir = 0; // -1 up, 1 down, 0 none

  uint32_t rowsOf(const P64::Debug::Menu &menu) {
    return menu.visibleRows ? menu.visibleRows : P64::Debug::Menu::DEFAULT_ROWS;
  }
}

void P64::Debug::Menu::update()
{
  if(activSubMenu) {
    return activSubMenu->update();
  }
  if(items.empty())return;

  auto btn = joypad_get_buttons_pressed(JOYPAD_PORT_1);
  auto held = joypad_get_buttons_held(JOYPAD_PORT_1);
  uint32_t last = items.size() - 1;
  if(currIndex > last)currIndex = 0;

  // A press moves one row and wraps around; L + D-up opens and closes the overlay, so it is not a move.
  if(btn.d_up && !held.l) {
    currIndex = (currIndex == 0) ? last : currIndex - 1;
    moveHoldDir = -1;
    moveHoldFrames = 0;
  } else if(btn.d_down) {
    currIndex = (currIndex == last) ? 0 : currIndex + 1;
    moveHoldDir = 1;
    moveHoldFrames = 0;
  } else if((moveHoldDir < 0 && held.d_up && !held.l) || (moveHoldDir > 0 && held.d_down)) {
    ++moveHoldFrames;
    if(moveHoldFrames > MOVE_REPEAT_DELAY && ((moveHoldFrames - MOVE_REPEAT_DELAY) % MOVE_REPEAT_STEP) == 0) {
      if(moveHoldDir < 0 && currIndex > 0)--currIndex;
      if(moveHoldDir > 0 && currIndex < last)++currIndex;
    }
  } else {
    moveHoldDir = 0;
    moveHoldFrames = 0;
  }


  // --- Hold logic for left/right ---
  bool left = held.d_left;
  bool right = held.d_right;
  static bool prevLeft = false;
  static bool prevRight = false;

  // Detect direction change or release
  if((!left && !right) || (left && !prevLeft && right && !prevRight) || (left && !right && holdDir == HoldDir::RIGHT) || (right && !left && holdDir == HoldDir::LEFT)) {
    holdFrames = 0;
    holdDir = HoldDir::NONE;
  }

  // Set hold direction
  if(left && !right) holdDir = HoldDir::LEFT;
  else if(right && !left) holdDir = HoldDir::RIGHT;

  bool doChange = false;
  if(left || right) {
    if(holdFrames == 0) {
      doChange = true; // Initial press
    } else {
      // After threshold, accelerate
      constexpr int threshold = 20;
      constexpr int fastStep = 2;
      if(holdFrames > threshold && ((holdFrames - threshold) % fastStep == 0)) {
        doChange = true;
      }
    }
    holdFrames++;
  }

  if(doChange && (left || right)) {
    auto &item = items[currIndex];
    switch(item.type) {
      case MenuItemType::BOOL:
        item.getBool() = !item.getBool();
        break;
      case MenuItemType::U32:
        if(left)item.getU32() -= (uint32_t)item.step;
        if(right)item.getU32() += (uint32_t)item.step;
        if(item.getU32() < (uint32_t)item.min)item.getU32() = (uint32_t)item.min;
        if(item.getU32() > (uint32_t)item.max)item.getU32() = (uint32_t)item.max;
        break;
      case MenuItemType::U16:
        if(left)item.getU16() -= (uint16_t)item.step;
        if(right)item.getU16() += (uint16_t)item.step;
        if(item.getU16() < (uint16_t)item.min)item.getU16() = (uint16_t)item.min;
        if(item.getU16() > (uint16_t)item.max)item.getU16() = (uint16_t)item.max;
        break;
      case MenuItemType::U8:
        if(left)item.getU8() -= (uint8_t)item.step;
        if(right)item.getU8() += (uint8_t)item.step;
        if(item.getU8() < (uint8_t)item.min)item.getU8() = (uint8_t)item.min;
        if(item.getU8() > (uint8_t)item.max)item.getU8() = (uint8_t)item.max;
        break;
      case MenuItemType::F32:
        if(left)item.getF32() -= item.step;
        if(right)item.getF32() += item.step;
        if(item.getF32() < item.min)item.getF32() = item.min;
        if(item.getF32() > item.max)item.getF32() = item.max;
        break;
      default: break;
    }
    if(item.onChange)item.onChange(item);
  }
  prevLeft = left;
  prevRight = right;
}

void P64::Debug::Menu::draw()
{
  if(activSubMenu) {
    return activSubMenu->draw();
  }

  uint16_t posX = 24;
  uint16_t posY = 30;

  // The window of rows shown follows the cursor.
  uint32_t rows = rowsOf(*this);
  uint32_t count = items.size();
  uint32_t maxTop = count > rows ? count - rows : 0;
  if(currIndex < scrollTop)scrollTop = currIndex;
  if(currIndex >= scrollTop + rows)scrollTop = currIndex - rows + 1;
  if(scrollTop > maxTop)scrollTop = maxTop;
  uint32_t end = scrollTop + rows < count ? scrollTop + rows : count;

  // How many rows are out of view, at the right end of the first and the last row shown
  if(scrollTop > 0 || end < count) {
    Debug::setColor({0xBB, 0xBB, 0xBB, 0xFF});
    if(scrollTop > 0)Debug::printf(posX + 240, posY, "^%lu", scrollTop);
    if(end < count)Debug::printf(posX + 240, posY + 9 * (end - scrollTop - 1), "v%lu", count - end);
    Debug::setColor();
  }

  // Menu
  for(uint32_t i = scrollTop; i < end; ++i)
  {
    auto &item = items[i];
    bool isSel = currIndex == i;
    if(isSel) {
      Debug::setBgColor({0, 0, 0x55, 0xFF});
      Debug::print(posX, posY, DEBUG_CHAR_ARROW);
      Debug::setBgColor();
    }

    int px = posX + 10;

    switch(item.type) {
      case MenuItemType::U32:
      case MenuItemType::U16:
      case MenuItemType::U8:
      case MenuItemType::F32:
        px = Debug::print(px, posY, DEBUG_CHAR_VALUE " ");
        px = Debug::print(px, posY, item.text);

        Debug::setColor(
          item.step == 0.0f
            ? color_t{0xBB, 0xBB, 0xBB, 0xFF}
            : color_t{0xBB, 0xBB, 0xFF, 0xFF}
        );

        if(item.type == MenuItemType::U32)Debug::printf(px, posY, ": %lu", item.getU32());
        if(item.type == MenuItemType::U16)Debug::printf(px, posY, ": %u", item.getU16());
        if(item.type == MenuItemType::U8)Debug::printf(px, posY, ": %u", item.getU8());
        if(item.type == MenuItemType::F32)Debug::printf(px, posY, ": %.4f", (double)item.getF32());

        Debug::setColor();
        break;
      case MenuItemType::BOOL:
      {
        if(item.getBool())Debug::setColor({0x22, 0xAA, 0x22, 0xFF});
        px = Debug::print(px, posY, item.getBool() ? (DEBUG_CHAR_CHECK_ON " ") : (DEBUG_CHAR_CHECK_0FF " "));
        if(item.getBool())Debug::setColor();
        Debug::print(px, posY, item.text);
      }
      break;
      case MenuItemType::ACTION:
        px = Debug::print(px, posY, DEBUG_CHAR_FUNC " ");
        Debug::print(px, posY, item.text);
        break;
      case MenuItemType::SUBMENU:
        px = Debug::print(px, posY, DEBUG_CHAR_DIR " ");
        Debug::print(px, posY, item.text);
        break;
      case MenuItemType::RETURN:
        Debug::setColor({0xBB, 0xBB, 0xBB, 0xFF});
        Debug::print(px, posY, DEBUG_CHAR_RETURN " Back");
        Debug::setColor();
        break;
    }
    posY += 9;
  }

  if(onDraw)onDraw();
}

P64::Debug::Menu & P64::Debug::Menu::add(const char* name, Menu &subMenu)
{
  auto menuPtr = &subMenu;
  items.push_back({name, MenuItemType::SUBMENU, [this, menuPtr](auto &item) {
    activSubMenu = menuPtr;
    //activSubMenu->currIndex = 1; // skip return item
  }});
  subMenu.items.insert(subMenu.items.begin(), {"", MenuItemType::RETURN, [this](auto &item) {
    activSubMenu = nullptr;
  }});
  return *this;
}
