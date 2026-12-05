#pragma once

#include <stdint.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

class Preferences
{
public:
  bool begin(const char *name, bool)
  {
    namespace_ = name;
    return true;
  }

  size_t getBytesLength(const char *key) const
  {
    const auto item = values_.find(fullKey(key));
    return item == values_.end() ? 0 : item->second.size();
  }

  size_t getBytes(const char *key, void *buffer, size_t length) const
  {
    const auto item = values_.find(fullKey(key));
    if (item == values_.end() || item->second.size() != length)
      return 0;
    memcpy(buffer, item->second.data(), length);
    return length;
  }

  size_t putBytes(const char *key, const void *buffer, size_t length)
  {
    if (failNextWrite)
    {
      failNextWrite = false;
      return 0;
    }
    const auto *bytes = static_cast<const uint8_t *>(buffer);
    values_[fullKey(key)] = std::vector<uint8_t>(bytes, bytes + length);
    return length;
  }

  static void clear()
  {
    values_.clear();
    failNextWrite = false;
  }

  static bool failNextWrite;

private:
  std::string fullKey(const char *key) const
  {
    return namespace_ + "/" + key;
  }

  std::string namespace_;
  static std::map<std::string, std::vector<uint8_t>> values_;
};
