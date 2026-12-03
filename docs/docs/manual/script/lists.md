# Project Lists

A project can keep named lists of things the game counts by number: story flags, cards, enemy kinds,
counters. Each list is a YAML file in the project's `lists/` folder. The editor numbers the entries in
the order they are written, writes the numbers into a header for your code, and lets a script field pick
an entry by its name.

The scene keeps the name, not the number. Moving an entry, or adding one in the middle, changes the
numbers in the next build, and every scene, prefab and dialog tree that picked it still gets the right one.

## A List File

The file's name is the list's name: `lists/story_flags.yaml` is the list `story_flags`.\
The file is a map of sections, and each section holds entries:

```yaml
# The order is the number: binder.owned is 0, n1.wife_yelled is 1, ...
game:
  - binder.owned
number_one.village:
  - n1.wife_yelled
  - n1.met_wife
number_one.park: [n1.control_power, n1.met_manager]
```

- **An entry** is a name: a letter, then letters, digits, `.`, `_` and `-`. A name is used once in a list.
- **A section** groups entries, for example for a debug page. It does not change the numbers, which run on
  through every section in order.
- **An entry can carry values** for your own tools, written as a map with an `id`. The editor reads the
  `id` and keeps the rest:

```yaml
items:
  - { id: heal, stack: 9 }
enemies:
  - { id: minion, cards: [basic, info, holo],
      at_kills: [1, 10, 50] }
```

The editor reads only this part of YAML: sections of `- item` lines or `[a, b]` lists, items that are
names or `{ ... }` maps (which may run over several lines until their brackets close), quotes and
comments. Anything else, such as tabs for indenting, anchors, `|` text blocks or maps nested as blocks,
stops the build with the file and line.

## The Generated Header

Each build writes `src/p64/lists.h`, with one namespace for each list under `P64::User`. The namespace
is the list's name in capitalized words without a final `s`: `story_flags` gives `StoryFlag`,
`enemy_kinds` gives `EnemyKind`, `cards` gives `Card`.

```cpp
#include "p64/lists.h"

namespace P64::User::StoryFlag {
  inline constexpr uint16_t BINDER_OWNED     = 0;
  inline constexpr uint16_t N1_WIFE_YELLED   = 1;
  // ...
  inline constexpr uint16_t COUNT         = 5;
  inline constexpr uint16_t BYTES         = (COUNT + 7) / 8; // one bit for each entry
  inline constexpr uint16_t FINGERPRINT   = 0x1A2B;          // of the names, in order
  inline constexpr uint16_t SECTION_COUNT = 3;
  inline constexpr const char* NAMES[COUNT] = { "binder.owned", ... };
  inline constexpr ListSection SECTIONS[SECTION_COUNT] = { {"game", 0, 1}, ... };
}
```

- **A constant** is the entry's name in capitals, with `.` and `-` as `_`. Two names that make the same
  constant, or a name that makes one of the header's own (`COUNT`, `NAMES`...), stop the build.
- **`FINGERPRINT`** changes when a name is added, removed, renamed or moved. A save file can store it, to
  tell that it was written with another list.
- **`NAMES` and `SECTIONS`** are for debug pages. Code that never uses them does not take room for them.

## Picking an Entry in a Script

Mark an integer member with `P64::List` and the list's name:

```cpp
P64_DATA(
  [[P64::Name("Flag"), P64::List("story_flags")]]
  uint16_t flag;
);
```

In the inspector the field is a select-box of the list's entries under their sections, with a filter.\
Condition scripts get the same select-box in a dialog tree's condition nodes.

- **No entry picked** is allowed, and is the start of every list field, whatever its default in code.
  It builds as the largest number the member's type holds (`0xFF`, `0xFFFF`, ...), or `-1` if it is
  signed, so it is never below `COUNT`:

```cpp
if(data->flag < StoryFlag::COUNT) { /* an entry was picked */ }
```

- **A name that is not in the list** (removed or misspelled) stops the build, naming the scene or prefab,
  the object, the script and the field. In the inspector it is shown in red.
- **The member's type limits the list:** a `uint8_t` field can pick entries 0 to 254.
- The member is a plain integer at runtime, compared with the constants from `lists.h`.
