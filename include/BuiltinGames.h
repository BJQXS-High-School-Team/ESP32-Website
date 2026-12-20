#pragma once

#include "NativeText.h"

#include "BuiltinGamesData.h"

// Games baked into flash at build time (tools/gen_builtin_games.py). They are
// served from /play so the board still has something to show when the relay
// host cannot be reached: the cloud copies are the updatable ones.
namespace BuiltinGames {

size_t count();
const BuiltinGame& at(size_t index);

// `name` is the page name, e.g. "neon-drift". nullptr when it is not built in.
const BuiltinGame* find(const String& name);
const BuiltinGame* find(const char* name);

}  // namespace BuiltinGames
