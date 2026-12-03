/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: project lists (E1 in the binder plan of 3 December 2026, kentucky-castle-designs:
// Designs/Plans/2026-12-03-binder-inventory-flags-saves). A project keeps named lists as YAML files
// in its lists/ folder: a map of sections, each holding names, or one-line maps with an id. The
// order is the entry's number. The editor generates src/p64/lists.h from them, and an integer
// script field marked [[P64::List("name")]] picks an entry by its name: the scene stores the name,
// and the build writes the number, so reordering a list does not break a level.
// No ImGui and no project classes, so the host unit tests can use it directly.
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace Project::Lists
{
  /**
   * A value of the small part of YAML the lists use.
   * A scalar is kept as text; a map keeps its keys in file order.
   */
  struct Value
  {
    enum class Kind : uint8_t { SCALAR, SEQ, MAP };
    struct Field;

    Kind kind{Kind::SCALAR};
    std::string scalar{};
    std::vector<Value> items{};
    std::vector<Field> fields{};
    int line{0};

    /** A map's value for 'key', or nullptr */
    [[nodiscard]] const Value* get(const std::string &key) const;
  };

  struct Value::Field
  {
    std::string key{};
    Value value{};
  };

  struct ParseResult
  {
    Value root{};          // a MAP, empty for an empty file
    std::string error{};   // empty when the text was read
    int errorLine{0};
  };

  /**
   * Reads the YAML the lists use, and refuses the rest with the line it is on.
   *
   * Read: a top-level map whose values are block sequences ("- item" lines), flow sequences
   * ([a, b]) or nothing; items that are scalars, flow sequences or flow maps ({ id: x, n: [1, 2] }),
   * which may run over several lines until their brackets close; plain, 'single' and "double"
   * quoted scalars; comments; a leading "---".
   * Refused: tabs for indenting, anchors, aliases, tags, block scalars (| and >), maps nested
   * as blocks, and more than one document.
   */
  ParseResult parseYaml(const std::string &text);

  struct Entry
  {
    std::string name{};      // as written: binder.owned
    std::string constant{};  // its C++ constant: BINDER_OWNED
    uint32_t section{0};     // index into List::sections
    int line{0};
    Value fields{};          // the map it was written as (its id among the fields), or an empty map
  };

  struct Section
  {
    std::string name{};
    uint32_t first{0};
    uint32_t count{0};
  };

  struct List
  {
    std::string name{};       // the file's name without .yaml: story_flags
    std::string ns{};         // its C++ namespace under P64::User: StoryFlag
    fs::path path{};
    std::vector<Section> sections{};
    std::vector<Entry> entries{};
    uint16_t fingerprint{0};  // of the names in order: a save made with another list can tell
    std::string error{};      // "line 12: ..." when the file could not be used; the list is then empty

    /** The entry's number, or -1 if the list has no entry of that name */
    [[nodiscard]] int32_t find(const std::string &entryName) const;

  private:
    friend List readList(const std::string&, const std::string&);
    std::map<std::string, uint32_t> byName{};
  };

  /** The most entries a list can hold: the numbers are 16 bits, and 0xFFFF means none */
  constexpr uint32_t MAX_ENTRIES = 0xFFFF;

  /** Builds the list named 'name' from a file's text. Errors go to List::error. */
  List readList(const std::string &name, const std::string &text);

  /** Reads every lists/<name>.yaml of a project, in order of name. A missing folder gives no lists. */
  std::vector<List> loadAll(const fs::path &projectRoot);

  /** story_flags -> StoryFlag: each word capitalized, one trailing "s" dropped (not from "ss") */
  std::string namespaceName(const std::string &listName);

  /** binder.owned -> BINDER_OWNED */
  std::string constantName(const std::string &entryName);

  /** The checks that span lists, such as two files that make the same namespace. Empty if none. */
  std::vector<std::string> checkAll(const std::vector<List> &lists);

  /** The text of src/p64/lists.h for these lists */
  std::string generateHeader(const std::vector<List> &lists);

  /** The list named 'name' among 'lists', or nullptr */
  const List* findList(const std::vector<List> &lists, const std::string &name);

  /** What a list field builds to */
  struct FieldValue
  {
    std::string text{};   // the number to write, as text (for BinaryFile::writeAs)
    std::string error{};  // why it cannot be built; 'text' is then empty
  };

  /**
   * The number a script field marked [[P64::List("listName")]] holds for its stored 'value': the
   * entry's number for an entry's name; for an empty value (no entry picked) the largest number the
   * field's type holds, or -1 for a signed type. 'bytes' is the field's size: 1, 2 or 4.
   */
  FieldValue resolveField(const std::vector<List> &lists, const std::string &listName,
                          const std::string &value, uint32_t bytes, bool isSigned);

  /**
   * The lists of the project at 'projectRoot', for the editor's pickers. Read again when a file in
   * lists/ is added, removed or changed, which is checked at most once a second.
   */
  const std::vector<List>& cached(const fs::path &projectRoot);

  /** The lists/ folder of a project */
  inline fs::path folderOf(const fs::path &projectRoot) { return projectRoot / "lists"; }
}
