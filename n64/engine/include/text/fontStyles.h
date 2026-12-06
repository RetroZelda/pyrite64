/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: every font the engine loads can take any style id.
#pragma once
#include <libdragon.h>

namespace P64::FontStyles
{
  /**
   * Gives a freshly loaded font style 1 (white, outlined in black), so that any style set on it later grows its
   * style table properly. libdragon's rdpq_font_style() grows a font that has only its builtin style to 16 styles
   * whatever id it is given, then writes that id: a first style of 16 or more lands past the table. A font that
   * already has styles must not be passed here: its style 1 would be replaced.
   */
  inline void prepare(rdpq_font_t* font)
  {
    if(!font)return;
    rdpq_fontstyle_t style{};
    style.color = RGBA32(0xFF, 0xFF, 0xFF, 0xFF);
    style.outline_color = RGBA32(0x00, 0x00, 0x00, 0xFF);
    rdpq_font_style(font, 1, &style);
  }

  /** rdpq_font_load(), then prepare(): how the engine loads every font of a project */
  inline rdpq_font_t* load(const char* path)
  {
    rdpq_font_t* font = rdpq_font_load(path);
    prepare(font);
    return font;
  }
}
