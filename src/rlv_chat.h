#pragma once
// RLV's rules for what is said and heard (doc/rlv.md): what a line of chat becomes under @sendchat, which channels may be
// used, who may be heard or written to. Pure: text and ids in, an answer out; the glue is ui_rlv_chat.cpp, and
// Session's gates. Main thread only, as the engine is.
#include "rlv.h"

namespace prism::rlv {
// The engine's side of it: checks and queries of the chat behaviours. Once, at start (Parts).
void register_chat(Engine&);
}
