/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: project lists (E1 in the binder plan of 3 December 2026). The picker for a script field
// marked [[P64::List("name")]]: the entries of the project's lists/<name>.yaml under their
// sections, with a filter and "(none)". The component inspector and the dialog tree's condition
// nodes both draw it.
#pragma once
#include <string>

namespace Editor
{
  /**
   * Draws the picker for 'value', an entry's name (empty for none), on one line.
   * Without the list file, the name is typed in a text box instead.
   *
   * @param id unique within the current ImGui id scope
   * @param label drawn on the same line after the picker, before any warning (nullptr: none)
   * @return true when 'value' changed
   */
  bool listPicker(const char* id, const std::string &listName, std::string &value, const char* label = nullptr);
}
