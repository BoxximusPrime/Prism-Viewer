// RLV in chat and direct messages (doc/rlv.md): the interface's side of the rules in rlv_chat.h. Main thread only.
#include "rlv_chat.h"
#include "ui.h"

namespace prism {
// Once, when the engine is handed over: queries, checks and change handlers that need the chat windows.
void Ui::start_rlv_chat() {}
// Once a frame while RLV is on, after commands have run.
void Ui::update_rlv_chat() {}
}
