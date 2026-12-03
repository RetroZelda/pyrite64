/**
* @license MIT
*/
// Fork: project lists (E1 in the binder plan of 3 December 2026). The YAML the lists use, the names
// and numbers they give, and the header the build writes.
#include "doctest/doctest.h"
#include <string>

#include "project/lists/projectLists.h"

using namespace Project::Lists;

namespace
{
  const char* STORY_FLAGS = R"(# The order is the bit number
game:
  - binder.owned
number_one.village:
  - n1.wife_yelled   # a comment after an item
  - n1.met_wife
  - "n1.wife_flowers"

number_one.park:
  - 'n1.control_power'
  - n1.met_manager
)";

  const char* CARDS = R"(elements: [earth, electricity, fire, nature, poison, psychic, water, wind]
items:
  - { id: heal, stack: 9 }
key_items: [cheesecake, cream_cheese]
enemies:
  - { id: minion, cards: [basic, info, holo],
      at_kills: [1, 10, 50] }
characters: []
later:
)";

  std::string errorOf(const char* text)
  {
    return readList("t", text).error;
  }
}

TEST_CASE("lists: sections of names, numbered in file order")
{
  auto list = readList("story_flags", STORY_FLAGS);
  REQUIRE(list.error.empty());
  CHECK(list.ns == "StoryFlag");
  REQUIRE(list.entries.size() == 6);
  REQUIRE(list.sections.size() == 3);

  CHECK(list.find("binder.owned") == 0);
  CHECK(list.find("n1.wife_flowers") == 3);
  CHECK(list.find("n1.met_manager") == 5);
  CHECK(list.find("n1.nothing") == -1);

  CHECK(list.entries[3].constant == "N1_WIFE_FLOWERS");
  CHECK(list.entries[4].name == "n1.control_power");
  CHECK(list.entries[4].line == 10);

  CHECK(list.sections[1].name == "number_one.village");
  CHECK(list.sections[1].first == 1);
  CHECK(list.sections[1].count == 3);
  CHECK(list.entries[4].section == 2);
}

TEST_CASE("lists: flow lists and one-line maps, over two lines too")
{
  auto list = readList("cards", CARDS);
  REQUIRE(list.error.empty());
  CHECK(list.ns == "Card");
  CHECK(list.entries.size() == 12);
  CHECK(list.sections.size() == 6);
  CHECK(list.sections[4].count == 0); // characters: []
  CHECK(list.sections[5].count == 0); // later: (nothing)

  auto heal = list.find("heal");
  REQUIRE(heal == 8);
  auto stack = list.entries[heal].fields.get("stack");
  REQUIRE(stack);
  CHECK(stack->scalar == "9");

  auto minion = list.find("minion");
  REQUIRE(minion == 11);
  auto atKills = list.entries[minion].fields.get("at_kills");
  REQUIRE(atKills);
  REQUIRE(atKills->items.size() == 3);
  CHECK(atKills->items[2].scalar == "50");
  CHECK(list.entries[minion].fields.get("cards")->items[1].scalar == "info");
}

TEST_CASE("lists: the YAML that is refused names its line")
{
  CHECK(errorOf("a:\n\t- x\n") == "line 2: tabs cannot indent: use spaces");
  CHECK(errorOf("a:\n  - x\n  b: 1\n").rfind("line 3: expected a list item", 0) == 0);
  CHECK(errorOf("a:\n  - id: x\n").rfind("line 2: a ':' followed by a space starts a map", 0) == 0);
  CHECK(errorOf("a: [x, y\nb: [z]\n") == "line 1: a '[' or '{' is not closed");
  CHECK(errorOf("a: [&x y]\n").rfind("line 1: anchors", 0) == 0);
  CHECK(errorOf("a: |\n  text\n").rfind("line 1: block scalars", 0) == 0);
  CHECK(errorOf("a: [x]\n---\nb: [y]\n").rfind("line 2: a second document", 0) == 0);
  CHECK(errorOf("a: [x]\na: [y]\n").rfind("line 2: the section \"a\" is in the file twice", 0) == 0);
  CHECK(errorOf("  a: [x]\n").rfind("line 1: a section name starts", 0) == 0);
  CHECK(errorOf("a:\n  - x\n    - y\n").rfind("line 3: the list items do not line up", 0) == 0);
  CHECK(errorOf("a:\n  - - x\n").rfind("line 2: a list inside a list item", 0) == 0);
  CHECK(errorOf("a: [x, \"y]\n").find("is not closed") != std::string::npos);
}

TEST_CASE("lists: what a list cannot hold")
{
  CHECK(errorOf("a: [x]\nb: [x]\n") == "line 2: \"x\" is in the list twice");
  CHECK(errorOf("a: [1up]\n").rfind("line 1: \"1up\" cannot be a name", 0) == 0);
  CHECK(errorOf("a: [a.b, a_b]\n").rfind("line 1: \"a_b\" makes the constant A_B, as a name before it does", 0) == 0);
  CHECK(errorOf("a: [count]\n").rfind("line 1: \"count\" makes the constant COUNT, which is taken", 0) == 0);
  CHECK(errorOf("a: [null]\n").find("NULL") != std::string::npos);
  CHECK(errorOf("a:\n  - { name: x }\n").rfind("line 2: an entry written as a map needs an id", 0) == 0);
  CHECK(errorOf("a: x\n").rfind("line 1: the section \"a\" holds one value", 0) == 0);
  CHECK(errorOf("a: [[x, y]]\n").rfind("line 1: an entry is a name, or a map with an id", 0) == 0);
  CHECK(errorOf("a: { b: [x] }\n").rfind("line 1: the section \"a\" holds a map", 0) == 0);

  auto failed = readList("t", "a: [x]\nb: [x]\n");
  CHECK(failed.entries.empty());
  CHECK(failed.find("x") == -1);
}

TEST_CASE("lists: comments, quotes and an empty file")
{
  auto list = readList("t", "---\n# only a comment\na: [ 'it''s' , \"say \\\"hi\\\"\" ]  # end\nb: [x#y]\n");
  // a quoted text can be read, but a name still has to be a name
  CHECK(list.error.rfind("line 3: \"it's\" cannot be a name", 0) == 0);

  auto hash = readList("t", "a: [x#y]\n");   // a '#' inside a word is not a comment
  CHECK(hash.error.rfind("line 1: \"x#y\" cannot be a name", 0) == 0);

  auto empty = readList("t", "");
  CHECK(empty.error.empty());
  CHECK(empty.entries.empty());
  CHECK(empty.sections.empty());
}

TEST_CASE("lists: namespace and constant names")
{
  CHECK(namespaceName("story_flags") == "StoryFlag");
  CHECK(namespaceName("level_flags") == "LevelFlag");
  CHECK(namespaceName("enemy_kinds") == "EnemyKind");
  CHECK(namespaceName("counters") == "Counter");
  CHECK(namespaceName("cards") == "Card");
  CHECK(namespaceName("glass") == "Glass");
  CHECK(namespaceName("a-b.c") == "ABC");
  CHECK(constantName("binder.owned") == "BINDER_OWNED");
  CHECK(constantName("n1.wife-yelled") == "N1_WIFE_YELLED");

  CHECK(readList("1st", "a: [x]\n").error.find("file's name") != std::string::npos);
}

TEST_CASE("lists: the fingerprint follows the names and their order")
{
  auto a = readList("t", "a: [x, y]\n");
  auto b = readList("t", "other: [x]\nsection: [y]\n");
  auto c = readList("t", "a: [y, x]\n");
  auto d = readList("t", "a: [x, z]\n");
  CHECK(a.fingerprint == b.fingerprint); // sections do not count
  CHECK(a.fingerprint != c.fingerprint);
  CHECK(a.fingerprint != d.fingerprint);
}

TEST_CASE("lists: checks across lists")
{
  std::vector<List> lists{readList("story_flags", "a: [x]\n"), readList("story-flags", "a: [y]\n")};
  auto errors = checkAll(lists);
  REQUIRE(errors.size() == 1);
  CHECK(errors[0].find("P64::User::StoryFlag") != std::string::npos);

  std::vector<List> broken{readList("t", "a: [x, x]\n")};
  auto errs = checkAll(broken);
  REQUIRE(errs.size() == 1);
  CHECK(errs[0] == "lists/t, line 1: \"x\" is in the list twice");
}

TEST_CASE("lists: the generated header")
{
  std::vector<List> lists{readList("story_flags", STORY_FLAGS), readList("counters", "")};
  auto header = generateHeader(lists);

  CHECK(header.find("#pragma once") != std::string::npos);
  CHECK(header.find("struct ListSection") != std::string::npos);
  CHECK(header.find("namespace P64::User::StoryFlag\n{") != std::string::npos);
  CHECK(header.find("  inline constexpr uint16_t BINDER_OWNED     = 0;\n") != std::string::npos);
  CHECK(header.find("  inline constexpr uint16_t N1_MET_MANAGER   = 5;\n") != std::string::npos);
  CHECK(header.find("  inline constexpr uint16_t COUNT         = 6;\n") != std::string::npos);
  CHECK(header.find("    {\"number_one.village\", 1, 3},\n") != std::string::npos);
  CHECK(header.find("    \"n1.wife_yelled\",\n") != std::string::npos);

  // an empty list still gives arrays, so code that walks them compiles
  CHECK(header.find("namespace P64::User::Counter\n{") != std::string::npos);
  CHECK(header.find("  inline constexpr uint16_t COUNT         = 0;\n") != std::string::npos);
  CHECK(header.find("  inline constexpr const char* NAMES[1] = {nullptr};\n") != std::string::npos);
}

TEST_CASE("lists: a field's stored name builds as the entry's number")
{
  std::vector<List> lists{readList("story_flags", STORY_FLAGS), readList("broken", "a: [x, x]\n")};
  auto picked = resolveField(lists, "story_flags", "n1.met_wife", 2, false);
  CHECK(picked.error.empty());
  CHECK(picked.text == "2");
  CHECK(resolveField(lists, "story_flags", " n1.met_wife ", 2, false).text == "2");

  // no entry picked: the largest number the type holds
  CHECK(resolveField(lists, "story_flags", "", 1, false).text == "255");
  CHECK(resolveField(lists, "story_flags", "", 2, false).text == "65535");
  CHECK(resolveField(lists, "story_flags", "", 4, false).text == "4294967295");
  CHECK(resolveField(lists, "story_flags", "", 2, true).text == "-1");

  CHECK(resolveField(lists, "story_flags", "n1.nope", 2, false).error == "\"n1.nope\" is not in lists/story_flags.yaml");
  CHECK(resolveField(lists, "missing", "x", 2, false).error == "the project has no lists/missing.yaml");
  CHECK(resolveField(lists, "broken", "x", 2, false).error.rfind("lists/broken.yaml cannot be read: line 1", 0) == 0);
  CHECK(resolveField(lists, "story_flags", "binder.owned", 3, false).error.find("1, 2 or 4 bytes") != std::string::npos);
  CHECK(resolveField(lists, "story_flags", "binder.owned", 3, false).text.empty());
}

TEST_CASE("lists: the field's type limits the entries it can pick")
{
  std::string text = "a: [";
  for(int i = 0; i < 300; ++i)text += (i ? ", e" : "e") + std::to_string(i);
  text += "]\n";
  std::vector<List> lists{readList("big", text)};
  REQUIRE(lists[0].entries.size() == 300);

  CHECK(resolveField(lists, "big", "e254", 1, false).text == "254");
  CHECK(resolveField(lists, "big", "e255", 1, false).error == "\"e255\" is entry 255 of lists/big.yaml, and a uint8_t field holds entries 0 to 254");
  CHECK(resolveField(lists, "big", "e127", 1, true).text == "127");
  CHECK(resolveField(lists, "big", "e128", 1, true).error.find("int8_t field holds entries 0 to 127") != std::string::npos);
  CHECK(resolveField(lists, "big", "e299", 2, false).text == "299");
}
