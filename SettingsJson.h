#pragma once
#include <Arduino.h>
#include <optional>
#include <cstring>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

// А17. Разбираем весь документ перед записью. Из вложенных объектов
// значения в настройки не переносятся. Повторные ключи запрещены.
class SettingsJson {
  struct Field {
    std::string name;
    char type;
    std::string value;
  };
  std::vector<Field> fields;
  const char* pos;
  const char* end;
  String& error;

  char peek() const { return pos < end ? *pos : 0; }
  bool take(char c) {
    if (peek() != c) return false;
    ++pos;
    return true;
  }
  void spaces() {
    while (peek() == ' ' || peek() == '\t' || peek() == '\r' || peek() == '\n') ++pos;
  }
  bool digits() {
    const char* first = pos;
    while (peek() >= '0' && peek() <= '9') ++pos;
    return first != pos;
  }
  bool literal(const char* word) {
    while (*word) if (!take(*word++)) return false;
    return true;
  }
  // Декодируем также экранированные ключи, иначе один ключ можно передать дважды.
  bool hex4(unsigned& code) {
    code = 0;
    for (int i=0; i<4; ++i) {
      char c = peek();
      unsigned n;
      if (c >= '0' && c <= '9') n = c-'0';
      else if (c >= 'a' && c <= 'f') n = c-'a'+10;
      else if (c >= 'A' && c <= 'F') n = c-'A'+10;
      else return false;
      ++pos;
      code = code * 16 + n;
    }
    return true;
  }
  bool quoted(std::string& text) {
    if (!take('"')) return false;
    while (!take('"')) {
      unsigned char c = peek();
      if (c < 32) return false;
      ++pos;
      if (c >= 128) {
        // Проверяем последовательность UTF-8 до копирования в настройки.
        if (c < 0xc2 || c > 0xf4) return false;
        int n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        unsigned char next = peek();
        if ((c==0xe0 && next<0xa0) || (c==0xed && next>=0xa0) ||
            (c==0xf0 && next<0x90) || (c==0xf4 && next>=0x90)) return false;
        text += c;
        while (n--) {
          if ((peek() & 0xc0) != 0x80) return false;
          text += *pos++;
        }
      } else if (c != '\\') text += c;
      else if (take('u')) {
        unsigned u;
        if (!hex4(u)) return false;
        if (u >= 0xd800 && u <= 0xdbff) {
          unsigned low;
          if (!take('\\') || !take('u') || !hex4(low) || low<0xdc00 || low>0xdfff) return false;
          u = 0x10000 + (u-0xd800)*1024 + (low-0xdc00);
        } else if (u >= 0xdc00 && u <= 0xdfff) return false;
        if (u < 128) text += char(u);
        else {
          if (u >= 65536) text += char(0xf0 | (u>>18));
          if (u >= 2048) text += char((u<65536 ? 0xe0 : 0x80) | ((u>>12)&63));
          text += char((u<2048 ? 0xc0 : 0x80) | ((u>>6)&63));
          text += char(0x80 | (u&63));
        }
      } else {
        const char* codes = "\"\\/bfnrt";
        const char* found = peek() ? strchr(codes,peek()) : nullptr;
        if (!found) return false;
        text += "\"\\/\b\f\n\r\t"[found-codes];
        ++pos;
      }
    }
    return true;
  }
  bool scalar(Field& f) {
    f.type = peek();
    if (f.type == '"') return quoted(f.value);
    const char* start = pos;
    if (f.type == 't') return literal("true");
    if (f.type == 'f') return literal("false");
    if (f.type == 'n') return literal("null");
    take('-');
    if (!take('0') && !digits()) return false;
    if (take('.') && !digits()) return false;
    if (take('e') || take('E')) {
      if (!take('+')) take('-');
      if (!digits()) return false;
    }
    f.type = '#';
    f.value.assign(start,pos-start);
    return true;
  }
  // Вместо рекурсии используем список открытых объектов и массивов.
  bool parse() {
    spaces();
    if (!take('{')) return false;
    struct Level { char close; std::vector<std::string> keys; bool first=true; };
    std::vector<Level> stack;
    stack.push_back({'}',{}});
    while (!stack.empty()) {
      auto& level = stack.back();
      spaces();
      if (take(level.close)) { stack.pop_back(); continue; }
      if (!level.first && !take(',')) return false;
      level.first = false;
      spaces();
      Field f{};
      if (level.close == '}') {
        if (!quoted(f.name)) return false;
        for (const auto& key : level.keys) if (key == f.name) {
          error = "Повтор поля JSON";
          return false;
        }
        level.keys.push_back(f.name);
        spaces();
        if (!take(':')) return false;
        spaces();
      }
      f.type = peek();
      const bool nested = f.type == '{' || f.type == '[';
      if (!nested && !scalar(f)) return false;
      if (stack.size() == 1) fields.push_back(std::move(f));
      if (nested) stack.push_back({*pos++ == '{' ? '}' : ']',{}});
    }
    spaces();
    return pos == end;
  }
  const Field* find(const char* key) const {
    for (const auto& f : fields) if (f.name == key) return &f;
    return nullptr;
  }
  void invalid(const char* key, const char* reason) {
    // Только известное имя поля и причина. Введённые данные в журнал не попадают.
    if (!error.length()) error = String(key) + ": " + reason;
  }
public:
  SettingsJson(const String& body, String& why) : pos(body.c_str()), end(pos+body.length()), error(why) {
    if (!parse() && !error.length()) error = "Повреждён JSON настроек";
  }
  std::optional<int> getInt(const char* key) {
    const auto* f = find(key);
    if (!f) return {};
    if (f->type == '#' && f->value.find_first_of(".eE") == std::string::npos) {
      errno = 0;
      const long v = strtol(f->value.c_str(),nullptr,10);
      if (!errno && v >= INT_MIN && v <= INT_MAX) return int(v);
    }
    invalid(key,"нужно целое число в диапазоне int");
    return {};
  }
  std::optional<float> getFloat(const char* key) {
    const auto* f = find(key);
    if (!f) return {};
    if (f->type == '#') {
      errno = 0;
      const float v = strtof(f->value.c_str(),nullptr);
      if (!errno && std::isfinite(v)) return v;
    }
    invalid(key,"нужно конечное число");
    return {};
  }
  std::optional<bool> getBool(const char* key) {
    const auto* f = find(key);
    if (!f) return {};
    if (f->type == 't' || f->value == "1" && f->type == '#') return true;
    if (f->type == 'f' || f->value == "0" && f->type == '#') return false;
    invalid(key,"нужны true, false, 0 или 1");
    return {};
  }
  std::optional<String> getString(const char* key) {
    const auto* f = find(key);
    if (!f) return {};
    if (f->type != '"' || f->value.find('\0') != std::string::npos) {
      invalid(key,"нужна строка");
      return {};
    }
    String value(f->value.c_str());
    value.trim();
    return value;
  }
};
