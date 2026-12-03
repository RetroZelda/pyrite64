/**
* @copyright 2026 - Full-Frontal fork
* @license MIT
*/
// Fork: project lists (E1 in the binder plan of 3 December 2026). See projectLists.h.
#include "projectLists.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <set>

#include "../../utils/fs.h"
#include "../../utils/hash.h"

namespace Project::Lists
{
  const Value* Value::get(const std::string &key) const
  {
    for(auto &f : fields) {
      if(f.key == key)return &f.value;
    }
    return nullptr;
  }

  int32_t List::find(const std::string &entryName) const
  {
    auto it = byName.find(entryName);
    return it == byName.end() ? -1 : static_cast<int32_t>(it->second);
  }

  namespace
  {
    std::string trimRight(const std::string &s)
    {
      size_t end = s.size();
      while(end > 0 && (s[end-1] == ' ' || s[end-1] == '\t'))--end;
      return s.substr(0, end);
    }

    std::string trim(const std::string &s)
    {
      size_t start = 0;
      while(start < s.size() && (s[start] == ' ' || s[start] == '\t'))++start;
      return trimRight(s.substr(start));
    }

    // One line of the file: its indent, and its text without the indent or a comment
    struct Line
    {
      int number{0};
      int indent{0};
      std::string text{};
      bool tabIndent{false};
    };

    // The text before a comment. A '#' starts one at the start of the text or after a space,
    // outside quotes.
    std::string stripComment(const std::string &s)
    {
      char quote = 0;
      for(size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if(quote == '\'') {
          if(c == '\'') {
            if(i + 1 < s.size() && s[i+1] == '\'')++i; // '' is a quote inside the string
            else quote = 0;
          }
          continue;
        }
        if(quote == '"') {
          if(c == '\\')++i;
          else if(c == '"')quote = 0;
          continue;
        }
        if(c == '\'' || c == '"') {
          quote = c;
          continue;
        }
        if(c == '#' && (i == 0 || s[i-1] == ' ' || s[i-1] == '\t'))return s.substr(0, i);
      }
      return s;
    }

    std::vector<Line> splitLines(const std::string &text)
    {
      std::vector<Line> lines{};
      size_t pos = 0;
      int number = 1;
      // a UTF-8 byte order mark is not text
      if(text.size() >= 3 && (uint8_t)text[0] == 0xEF && (uint8_t)text[1] == 0xBB && (uint8_t)text[2] == 0xBF)pos = 3;

      while(pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if(end == std::string::npos)end = text.size();
        std::string raw = text.substr(pos, end - pos);
        if(!raw.empty() && raw.back() == '\r')raw.pop_back();

        Line line{};
        line.number = number;
        size_t i = 0;
        while(i < raw.size() && (raw[i] == ' ' || raw[i] == '\t')) {
          if(raw[i] == '\t')line.tabIndent = true;
          ++i;
        }
        line.indent = static_cast<int>(i);
        line.text = trimRight(stripComment(raw.substr(i)));
        lines.push_back(line);

        ++number;
        if(end >= text.size())break;
        pos = end + 1;
      }
      return lines;
    }

    // How many brackets ([ and {) the text leaves open, outside quotes. Negative if more close than open.
    int openBrackets(const std::string &s)
    {
      int depth = 0;
      char quote = 0;
      for(size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if(quote == '\'') {
          if(c == '\'') {
            if(i + 1 < s.size() && s[i+1] == '\'')++i;
            else quote = 0;
          }
          continue;
        }
        if(quote == '"') {
          if(c == '\\')++i;
          else if(c == '"')quote = 0;
          continue;
        }
        if(c == '\'' || c == '"')quote = c;
        else if(c == '[' || c == '{')++depth;
        else if(c == ']' || c == '}')--depth;
      }
      return depth;
    }

    // Reads one value from a line's text (a flow collection, a quoted or a plain scalar)
    class FlowParser
    {
      public:
        FlowParser(const std::string &text, int line) : s{text}, line{line} {}

        std::string error{};

        bool parseValue(Value &out, bool inFlow)
        {
          skipSpaces();
          out.line = line;
          if(pos >= s.size()) {
            if(inFlow)return fail("a value is missing");
            out.kind = Value::Kind::SCALAR;
            return true;
          }
          char c = s[pos];
          if(c == '[')return parseSeq(out);
          if(c == '{')return parseMap(out);
          if(c == '"' || c == '\'') {
            out.kind = Value::Kind::SCALAR;
            return parseQuoted(out.scalar);
          }
          if(c == '&' || c == '*')return fail("anchors and aliases (& and *) are not supported");
          if(c == '!')return fail("tags (!) are not supported");
          if(c == '|' || c == '>')return fail("block scalars (| and >) are not supported: write the text on one line");
          if(c == '%' || c == '@' || c == '`')return fail(std::string{"a value cannot start with '"} + c + "': put it in quotes");
          if(c == '-' && (pos + 1 >= s.size() || s[pos+1] == ' '))return fail("a list inside a list item is not supported: write it in brackets, [a, b]");
          out.kind = Value::Kind::SCALAR;
          return parsePlain(out.scalar, inFlow, false);
        }

        bool atEnd()
        {
          skipSpaces();
          return pos >= s.size();
        }

        // A map key, then its ':'. For a section name too.
        bool parseKey(std::string &key)
        {
          skipSpaces();
          if(pos < s.size() && (s[pos] == '"' || s[pos] == '\'')) {
            if(!parseQuoted(key))return false;
          } else {
            if(pos < s.size() && (s[pos] == '[' || s[pos] == '{' || s[pos] == '-'))return fail("expected a name followed by ':'");
            if(!parsePlain(key, true, true))return false;
          }
          skipSpaces();
          if(pos >= s.size() || s[pos] != ':')return fail("expected ':' after \"" + key + "\"");
          ++pos;
          if(pos < s.size() && s[pos] != ' ' && s[pos] != '\t' && s[pos] != '[' && s[pos] != '{' && s[pos] != ',' && s[pos] != '}' && s[pos] != ']')
            return fail("expected a space after ':'");
          if(key.empty())return fail("a name is empty");
          return true;
        }

        std::string rest() const { return pos < s.size() ? s.substr(pos) : std::string{}; }

      private:
        const std::string &s;
        size_t pos{0};
        int line{0};

        bool fail(const std::string &msg)
        {
          if(error.empty())error = msg;
          return false;
        }

        void skipSpaces()
        {
          while(pos < s.size() && (s[pos] == ' ' || s[pos] == '\t'))++pos;
        }

        bool parseSeq(Value &out)
        {
          out.kind = Value::Kind::SEQ;
          ++pos; // [
          for(;;) {
            skipSpaces();
            if(pos >= s.size())return fail("a '[' is not closed");
            if(s[pos] == ']') {
              ++pos;
              return true;
            }
            Value item{};
            if(!parseValue(item, true))return false;
            out.items.push_back(std::move(item));
            skipSpaces();
            if(pos >= s.size())return fail("a '[' is not closed");
            if(s[pos] == ',') {
              ++pos;
              continue;
            }
            if(s[pos] == ']') {
              ++pos;
              return true;
            }
            return fail(std::string{"expected ',' or ']' but found '"} + s[pos] + "'");
          }
        }

        bool parseMap(Value &out)
        {
          out.kind = Value::Kind::MAP;
          ++pos; // {
          for(;;) {
            skipSpaces();
            if(pos >= s.size())return fail("a '{' is not closed");
            if(s[pos] == '}') {
              ++pos;
              return true;
            }
            std::string key{};
            if(!parseKey(key))return false;
            if(out.get(key))return fail("\"" + key + "\" is in the map twice");
            Value val{};
            skipSpaces();
            if(pos < s.size() && (s[pos] == ',' || s[pos] == '}'))return fail("\"" + key + "\" has no value");
            if(!parseValue(val, true))return false;
            out.fields.push_back({key, std::move(val)});
            skipSpaces();
            if(pos >= s.size())return fail("a '{' is not closed");
            if(s[pos] == ',') {
              ++pos;
              continue;
            }
            if(s[pos] == '}') {
              ++pos;
              return true;
            }
            return fail(std::string{"expected ',' or '}' but found '"} + s[pos] + "'");
          }
        }

        bool parseQuoted(std::string &out)
        {
          char quote = s[pos++];
          out.clear();
          while(pos < s.size()) {
            char c = s[pos++];
            if(quote == '\'') {
              if(c == '\'') {
                if(pos < s.size() && s[pos] == '\'') {
                  out += '\'';
                  ++pos;
                  continue;
                }
                return true;
              }
              out += c;
              continue;
            }
            if(c == '"')return true;
            if(c == '\\') {
              if(pos >= s.size())break;
              char e = s[pos++];
              switch(e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '0': out += '\0'; break;
                default: return fail(std::string{"the escape \\"} + e + " is not supported");
              }
              continue;
            }
            out += c;
          }
          return fail(std::string{"a "} + (quote == '"' ? "\"" : "'") + " is not closed");
        }

        // A plain scalar: in a flow it ends at , ] } (and a key at ':'); outside one at the end of the text
        bool parsePlain(std::string &out, bool inFlow, bool asKey)
        {
          size_t start = pos;
          while(pos < s.size()) {
            char c = s[pos];
            bool colonEnds = c == ':' && (pos + 1 >= s.size() || s[pos+1] == ' ' || s[pos+1] == '\t'
              || (inFlow && (s[pos+1] == ',' || s[pos+1] == ']' || s[pos+1] == '}' || s[pos+1] == '[' || s[pos+1] == '{')));
            if(asKey && colonEnds)break;
            if(!asKey && colonEnds)return fail("a ':' followed by a space starts a map: write a map in braces, { key: value }, or put the text in quotes");
            if(inFlow && (c == ',' || c == ']' || c == '}' || c == '[' || c == '{'))break;
            ++pos;
          }
          out = trimRight(s.substr(start, pos - start));
          if(out.empty() && !asKey)return fail("a value is missing");
          return true;
        }
    };

    bool validNameChar(char c)
    {
      return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '-';
    }

    bool validEntryName(const std::string &name)
    {
      if(name.empty() || !std::isalpha(static_cast<unsigned char>(name[0])))return false;
      return std::all_of(name.begin(), name.end(), validNameChar);
    }

    // Constants the generated header uses itself, and object-like C macros a name could collide with
    const std::set<std::string> RESERVED{
      "COUNT", "BYTES", "FINGERPRINT", "NAMES", "SECTIONS", "SECTION_COUNT",
      "NULL", "EOF", "TRUE", "FALSE", "NAN", "INFINITY",
    };

    std::string escapeString(const std::string &s)
    {
      std::string out{};
      for(char c : s) {
        if(c == '"' || c == '\\') {
          out += '\\';
          out += c;
        } else if(static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\x%02X", static_cast<unsigned char>(c));
          out += buf;
        } else {
          out += c;
        }
      }
      return out;
    }
  }

  ParseResult parseYaml(const std::string &text)
  {
    ParseResult res{};
    res.root.kind = Value::Kind::MAP;
    res.root.line = 1;

    auto lines = splitLines(text);
    auto fail = [&](int line, const std::string &msg) {
      res.error = msg;
      res.errorLine = line;
      res.root.fields.clear();
      return res;
    };

    // Joins the lines a flow collection runs over, until its brackets close.
    // Continuation lines are indented more than 'baseIndent'.
    auto gatherFlow = [&](std::string &textOut, size_t &i, int baseIndent, int startLine) -> std::string {
      int depth = openBrackets(textOut);
      while(depth > 0 && i < lines.size()) {
        const Line &next = lines[i];
        if(next.text.empty()) {
          ++i;
          continue;
        }
        if(next.indent <= baseIndent)break;
        textOut += ' ';
        textOut += next.text;
        depth = openBrackets(textOut);
        ++i;
      }
      if(depth > 0)return "line " + std::to_string(startLine) + ": a '[' or '{' is not closed";
      if(depth < 0)return "line " + std::to_string(startLine) + ": a ']' or '}' closes nothing";
      return {};
    };

    bool seenContent = false;
    size_t i = 0;
    while(i < lines.size())
    {
      const Line &ln = lines[i];
      if(ln.text.empty()) {
        ++i;
        continue;
      }
      if(ln.tabIndent)return fail(ln.number, "tabs cannot indent: use spaces");
      if(ln.text == "---" && ln.indent == 0) {
        if(seenContent)return fail(ln.number, "a second document (---) is not supported");
        seenContent = true;
        ++i;
        continue;
      }
      if(ln.text == "..." && ln.indent == 0)return fail(ln.number, "the end of a document (...) is not supported");
      seenContent = true;
      if(ln.indent != 0)return fail(ln.number, "a section name starts at the beginning of its line");

      FlowParser keyParser{ln.text, ln.number};
      std::string key{};
      if(!keyParser.parseKey(key))return fail(ln.number, keyParser.error);
      for(auto &f : res.root.fields) {
        if(f.key == key)return fail(ln.number, "the section \"" + key + "\" is in the file twice");
      }

      std::string rest = trim(keyParser.rest());
      int keyLine = ln.number;
      ++i;

      Value val{};
      val.line = keyLine;
      if(!rest.empty())
      {
        auto err = gatherFlow(rest, i, 0, keyLine);
        if(!err.empty())return fail(keyLine, err.substr(err.find(": ") + 2));
        FlowParser vp{rest, keyLine};
        if(!vp.parseValue(val, false))return fail(keyLine, vp.error);
        if(!vp.atEnd())return fail(keyLine, "there is more text after the value");
      }
      else
      {
        // "- item" lines, indented, or nothing (an empty section)
        val.kind = Value::Kind::SEQ;
        int itemIndent = -1;
        while(i < lines.size())
        {
          const Line &it = lines[i];
          if(it.text.empty()) {
            ++i;
            continue;
          }
          if(it.tabIndent)return fail(it.number, "tabs cannot indent: use spaces");
          if(it.indent == 0)break;
          bool isItem = it.text == "-" || it.text.rfind("- ", 0) == 0;
          if(!isItem)return fail(it.number, "expected a list item, a line starting with \"- \": maps inside a section are not supported");
          if(itemIndent < 0)itemIndent = it.indent;
          if(it.indent != itemIndent)return fail(it.number, "the list items do not line up: an item continues on this line, write it on one line or in brackets");

          std::string itemText = trim(it.text.substr(1));
          int itemLine = it.number;
          if(itemText.empty())return fail(itemLine, "an empty list item");
          ++i;
          auto err = gatherFlow(itemText, i, itemIndent, itemLine);
          if(!err.empty())return fail(itemLine, err.substr(err.find(": ") + 2));

          Value item{};
          FlowParser ip{itemText, itemLine};
          if(!ip.parseValue(item, false))return fail(itemLine, ip.error);
          if(!ip.atEnd())return fail(itemLine, "there is more text after the value");
          item.line = itemLine;
          val.items.push_back(std::move(item));
        }
      }
      res.root.fields.push_back({key, std::move(val)});
    }
    return res;
  }

  std::string namespaceName(const std::string &listName)
  {
    std::string out{};
    bool upperNext = true;
    for(char c : listName) {
      if(c == '_' || c == '-' || c == '.' || c == ' ') {
        upperNext = true;
        continue;
      }
      out += upperNext ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
      upperNext = false;
    }
    if(out.size() > 1 && out.back() == 's' && out[out.size()-2] != 's')out.pop_back();
    return out;
  }

  std::string constantName(const std::string &entryName)
  {
    std::string out{};
    for(char c : entryName) {
      if(c == '.' || c == '-')out += '_';
      else out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
  }

  List readList(const std::string &name, const std::string &text)
  {
    List list{};
    list.name = name;
    list.ns = namespaceName(name);

    auto fail = [&](int line, const std::string &msg) {
      list.error = (line > 0 ? "line " + std::to_string(line) + ": " : std::string{}) + msg;
      list.sections.clear();
      list.entries.clear();
      list.byName.clear();
      return list;
    };

    if(list.ns.empty() || !std::isalpha(static_cast<unsigned char>(list.ns[0]))
      || !std::all_of(list.ns.begin(), list.ns.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)); }))
    {
      return fail(0, "the file's name must start with a letter, then letters, digits and _ - .");
    }

    auto parsed = parseYaml(text);
    if(!parsed.error.empty())return fail(parsed.errorLine, parsed.error);

    std::set<std::string> constants{};
    for(auto &[secName, val] : parsed.root.fields)
    {
      Section sec{secName, static_cast<uint32_t>(list.entries.size()), 0};
      auto secIndex = static_cast<uint32_t>(list.sections.size());

      if(val.kind == Value::Kind::MAP)
        return fail(val.line, "the section \"" + secName + "\" holds a map: a section holds a list");
      if(val.kind == Value::Kind::SCALAR && !val.scalar.empty())
        return fail(val.line, "the section \"" + secName + "\" holds one value: write it as a list, [" + val.scalar + "]");

      for(auto &item : val.items)
      {
        Entry e{};
        e.section = secIndex;
        e.line = item.line;
        e.fields.kind = Value::Kind::MAP;
        if(item.kind == Value::Kind::SCALAR) {
          e.name = item.scalar;
        } else if(item.kind == Value::Kind::MAP) {
          auto id = item.get("id");
          if(!id || id->kind != Value::Kind::SCALAR || id->scalar.empty())
            return fail(item.line, "an entry written as a map needs an id: { id: name, ... }");
          e.name = id->scalar;
          e.fields = item;
        } else {
          return fail(item.line, "an entry is a name, or a map with an id: { id: name, ... }");
        }

        if(!validEntryName(e.name))
          return fail(item.line, "\"" + e.name + "\" cannot be a name: start with a letter, then letters, digits and . _ -");
        if(list.byName.count(e.name))
          return fail(item.line, "\"" + e.name + "\" is in the list twice");
        e.constant = constantName(e.name);
        if(RESERVED.count(e.constant))
          return fail(item.line, "\"" + e.name + "\" makes the constant " + e.constant + ", which is taken: rename it");
        if(constants.count(e.constant))
          return fail(item.line, "\"" + e.name + "\" makes the constant " + e.constant + ", as a name before it does");
        if(list.entries.size() >= MAX_ENTRIES)
          return fail(item.line, "a list holds at most " + std::to_string(MAX_ENTRIES) + " entries");

        constants.insert(e.constant);
        list.byName[e.name] = static_cast<uint32_t>(list.entries.size());
        list.entries.push_back(std::move(e));
        ++sec.count;
      }
      list.sections.push_back(sec);
    }

    std::string joined{};
    for(auto &e : list.entries) {
      joined += e.name;
      joined += '\n';
    }
    uint32_t crc = Utils::Hash::crc32(joined);
    list.fingerprint = static_cast<uint16_t>((crc >> 16) ^ (crc & 0xFFFF));
    return list;
  }

  std::vector<List> loadAll(const fs::path &projectRoot)
  {
    std::vector<List> lists{};
    auto dir = folderOf(projectRoot);
    std::error_code ec{};
    if(!fs::is_directory(dir, ec))return lists;

    for(auto &item : fs::directory_iterator(dir, ec))
    {
      if(!item.is_regular_file())continue;
      auto ext = item.path().extension().string();
      if(ext != ".yaml" && ext != ".yml")continue;
      auto list = readList(item.path().stem().string(), Utils::FS::loadTextFile(item.path()));
      list.path = item.path();
      lists.push_back(std::move(list));
    }
    std::sort(lists.begin(), lists.end(), [](const List &a, const List &b) {
      return a.name < b.name;
    });
    return lists;
  }

  std::vector<std::string> checkAll(const std::vector<List> &lists)
  {
    std::vector<std::string> errors{};
    std::map<std::string, std::string> byNs{};
    for(auto &list : lists)
    {
      auto file = list.path.empty() ? list.name : list.path.filename().string();
      if(!list.error.empty())errors.push_back("lists/" + file + ", " + list.error);
      auto [it, added] = byNs.emplace(list.ns, file);
      if(!added)errors.push_back("lists/" + file + " and lists/" + it->second + " both make the namespace P64::User::" + list.ns + ": rename one");
    }
    return errors;
  }

  std::string generateHeader(const std::vector<List> &lists)
  {
    std::string out{};
    out += "// Generated by pyrite64 from the project's lists/*.yaml files. Do not edit.\n";
    out += "// An entry's number is its place in its list. A script field marked [[P64::List(\"name\")]]\n";
    out += "// that names no entry holds the largest number its type can (0xFF, 0xFFFF...), never below COUNT.\n";
    out += "#pragma once\n";
    out += "#include <cstdint>\n\n";
    out += "namespace P64\n{\n";
    out += "  // A section of a list: the entries first to first + count - 1\n";
    out += "  struct ListSection\n  {\n    const char* name;\n    uint16_t first;\n    uint16_t count;\n  };\n";
    out += "}\n";

    for(auto &list : lists)
    {
      auto file = list.path.empty() ? list.name + ".yaml" : list.path.filename().string();
      out += "\n// lists/" + file + "\n";
      if(!list.error.empty())out += "// Not read: " + escapeString(list.error) + "\n";
      out += "namespace P64::User::" + list.ns + "\n{\n";

      size_t width = 0;
      for(auto &e : list.entries)width = std::max(width, e.constant.size());
      for(size_t i = 0; i < list.entries.size(); ++i)
      {
        auto &e = list.entries[i];
        if(e.section < list.sections.size() && list.sections[e.section].first == i) {
          out += "  // " + escapeString(list.sections[e.section].name) + "\n";
        }
        out += "  inline constexpr uint16_t " + e.constant + std::string(width - e.constant.size(), ' ')
          + " = " + std::to_string(i) + ";\n";
      }
      if(!list.entries.empty())out += "\n";

      char fp[8];
      snprintf(fp, sizeof(fp), "0x%04X", list.fingerprint);
      out += "  inline constexpr uint16_t COUNT         = " + std::to_string(list.entries.size()) + ";\n";
      out += "  inline constexpr uint16_t BYTES         = (COUNT + 7) / 8; // one bit for each entry\n";
      out += "  inline constexpr uint16_t FINGERPRINT   = " + std::string{fp} + "; // of the names, in order\n";
      out += "  inline constexpr uint16_t SECTION_COUNT = " + std::to_string(list.sections.size()) + ";\n\n";

      if(list.entries.empty()) {
        out += "  inline constexpr const char* NAMES[1] = {nullptr};\n";
      } else {
        out += "  inline constexpr const char* NAMES[COUNT] = {\n";
        for(auto &e : list.entries)out += "    \"" + escapeString(e.name) + "\",\n";
        out += "  };\n";
      }
      if(list.sections.empty()) {
        out += "  inline constexpr ListSection SECTIONS[1] = {{nullptr, 0, 0}};\n";
      } else {
        out += "  inline constexpr ListSection SECTIONS[SECTION_COUNT] = {\n";
        for(auto &s : list.sections) {
          out += "    {\"" + escapeString(s.name) + "\", " + std::to_string(s.first) + ", " + std::to_string(s.count) + "},\n";
        }
        out += "  };\n";
      }
      out += "}\n";
    }
    return out;
  }

  const List* findList(const std::vector<List> &lists, const std::string &name)
  {
    for(auto &list : lists) {
      if(list.name == name)return &list;
    }
    return nullptr;
  }

  FieldValue resolveField(const std::vector<List> &lists, const std::string &listName,
                          const std::string &value, uint32_t bytes, bool isSigned)
  {
    FieldValue res{};
    const List *list = findList(lists, listName);
    if(!list) {
      res.error = "the project has no lists/" + listName + ".yaml";
      return res;
    }
    if(!list->error.empty()) {
      res.error = "lists/" + listName + ".yaml cannot be read: " + list->error;
      return res;
    }
    if(bytes != 1 && bytes != 2 && bytes != 4) {
      res.error = "a list field is an integer of 1, 2 or 4 bytes";
      return res;
    }

    uint64_t allOnes = (1ull << (bytes * 8)) - 1;
    std::string name = trim(value);
    if(name.empty()) {
      res.text = isSigned ? "-1" : std::to_string(allOnes);
      return res;
    }

    int32_t index = list->find(name);
    if(index < 0) {
      res.error = "\"" + name + "\" is not in lists/" + listName + ".yaml";
      return res;
    }
    // the largest number is "none", so an entry stops one short of it
    uint64_t maxIndex = isSigned ? (allOnes >> 1) : allOnes - 1;
    if(static_cast<uint64_t>(index) > maxIndex) {
      std::string typeName = std::string{isSigned ? "int" : "uint"} + std::to_string(bytes * 8) + "_t";
      res.error = "\"" + name + "\" is entry " + std::to_string(index) + " of lists/" + listName
        + ".yaml, and a " + typeName + " field holds entries 0 to " + std::to_string(maxIndex);
      return res;
    }
    res.text = std::to_string(index);
    return res;
  }

  namespace
  {
    using Stamp = std::vector<std::pair<std::string, fs::file_time_type>>;

    Stamp stampOf(const fs::path &projectRoot)
    {
      Stamp stamp{};
      std::error_code ec{};
      auto dir = folderOf(projectRoot);
      if(!fs::is_directory(dir, ec))return stamp;
      for(auto &item : fs::directory_iterator(dir, ec)) {
        auto ext = item.path().extension().string();
        if(ext != ".yaml" && ext != ".yml")continue;
        stamp.emplace_back(item.path().filename().string(), item.last_write_time(ec));
      }
      std::sort(stamp.begin(), stamp.end());
      return stamp;
    }
  }

  const std::vector<List>& cached(const fs::path &projectRoot)
  {
    struct Cache
    {
      fs::path root{};
      std::vector<List> lists{};
      Stamp stamp{};
      std::chrono::steady_clock::time_point checked{};
      bool loaded{false};
    };
    static Cache cache{};

    auto now = std::chrono::steady_clock::now();
    bool same = cache.loaded && cache.root == projectRoot;
    if(same && now - cache.checked < std::chrono::seconds(1))return cache.lists;
    cache.checked = now;

    auto stamp = stampOf(projectRoot);
    if(same && stamp == cache.stamp)return cache.lists;

    cache.root = projectRoot;
    cache.stamp = std::move(stamp);
    cache.lists = loadAll(projectRoot);
    cache.loaded = true;
    return cache.lists;
  }
}
