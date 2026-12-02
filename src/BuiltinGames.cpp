#include "BuiltinGames.h"

#include <cstring>

namespace BuiltinGames {

size_t count() { return kBuiltinGameCount; }

const BuiltinGame& at(size_t index) {
  if (index >= kBuiltinGameCount) index = 0;
  return kBuiltinGames[index];
}

const BuiltinGame* find(const char* name) {
  if (name == nullptr) return nullptr;
  for (size_t i = 0; i < kBuiltinGameCount; ++i) {
    if (std::strcmp(kBuiltinGames[i].name, name) == 0) return &kBuiltinGames[i];
  }
  return nullptr;
}

const BuiltinGame* find(const String& name) { return find(name.c_str()); }

}  // namespace BuiltinGames
