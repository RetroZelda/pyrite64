/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: project lists (E1 in the binder plan of 3 December 2026). See listPicker.h.
#include "listPicker.h"

#include <cctype>

#include "imgui.h"
#include "imgui/misc/cpp/imgui_stdlib.h"
#include "../../context.h"
#include "../../project/lists/projectLists.h"

namespace
{
  constexpr ImVec4 COLOR_WARN{1.0f, 0.8f, 0.3f, 1.0f};
  constexpr ImVec4 COLOR_ERROR{1.0f, 0.45f, 0.35f, 1.0f};

  std::string lower(const std::string &s)
  {
    std::string out{s};
    for(auto &c : out)c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
  }
}

bool Editor::listPicker(const char* id, const std::string &listName, std::string &value, const char* label)
{
  bool changed = false;
  ImGui::PushID(id);

  const Project::Lists::List *list = nullptr;
  if(ctx.project) {
    list = Project::Lists::findList(Project::Lists::cached(ctx.project->getPath()), listName);
  }

  if(!list || !list->error.empty())
  {
    // Nothing to pick from: the name can still be typed, and the build says if it is wrong
    changed = ImGui::InputTextWithHint("##name", "entry name", &value);
    if(label) {
      ImGui::SameLine();
      ImGui::TextUnformatted(label);
    }
    if(!list) {
      ImGui::TextColored(COLOR_WARN, "the project has no lists/%s.yaml", listName.c_str());
    } else {
      ImGui::TextColored(COLOR_ERROR, "lists/%s.yaml: %s", listName.c_str(), list->error.c_str());
    }
    ImGui::PopID();
    return changed;
  }

  int32_t current = value.empty() ? -1 : list->find(value);
  const std::string preview = value.empty() ? std::string{"(none)"} : value;
  if(ImGui::BeginCombo("##list", preview.c_str(), ImGuiComboFlags_HeightLarge))
  {
    static char filter[64]{};
    if(ImGui::IsWindowAppearing()) {
      filter[0] = '\0';
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint("##filter", "filter", filter, sizeof(filter));
    const std::string match = lower(filter);

    if(match.empty() && ImGui::Selectable("(none)", value.empty()) && !value.empty()) {
      value.clear();
      changed = true;
    }

    for(const auto &section : list->sections)
    {
      bool headerShown = false;
      const bool sectionMatches = !match.empty() && lower(section.name).find(match) != std::string::npos;
      for(uint32_t i = section.first; i < section.first + section.count; ++i)
      {
        const auto &entry = list->entries[i];
        if(!match.empty() && !sectionMatches && lower(entry.name).find(match) == std::string::npos)continue;
        if(!headerShown) {
          ImGui::SeparatorText(section.name.c_str());
          headerShown = true;
        }
        const bool selected = static_cast<int32_t>(i) == current;
        ImGui::PushID(static_cast<int>(i));
        if(ImGui::Selectable(entry.name.c_str(), selected) && !selected) {
          value = entry.name;
          changed = true;
        }
        if(selected && ImGui::IsWindowAppearing())ImGui::SetScrollHereY();
        ImGui::PopID();
      }
    }
    ImGui::EndCombo();
  }
  if(label) {
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
  }

  if(!value.empty() && current < 0) {
    ImGui::TextColored(COLOR_ERROR, "\"%s\" is not in lists/%s.yaml", value.c_str(), listName.c_str());
  }
  ImGui::PopID();
  return changed;
}
