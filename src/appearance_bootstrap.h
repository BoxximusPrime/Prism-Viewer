#pragma once
#include "session_capabilities.h"
#include "session_messages.h"

namespace prism::session {
enum class AppearanceStage : unsigned { unavailable, root, outfit, bake, accepted, cancelled };
enum class AppearanceFailure : unsigned { none, transport, response };
struct AppearanceBootstrapResult {
    AppearanceStage stage=AppearanceStage::unavailable;
    AppearanceFailure failure=AppearanceFailure::none;
    HttpError error=HttpError::none;
    unsigned status=0;
    unsigned attachment_status=0,attachment_count=0; // 0 unavailable, 1 ready, 2 invalid/failed.
    unsigned attachment_normalized_types=0;
    // Why the attachment list failed: the source line that gave up, and its request's error and HTTP status. Links the
    // list left out (broken, duplicated, not the agent's), and how many times the whole exchange has been tried.
    unsigned attachment_site=0,attachment_http=0,attachment_skipped=0,attempts=0;
    HttpError attachment_error=HttpError::none;
};
// Read the existing outfit, request its appearance version and optionally publish
// validated attachment targets. Never writes inventory or wearable selections.
// The bake is asked for first and the attachment list does not depend on its answer; one link the list cannot use is
// left out and the rest are still published. A caller that needs the list tries again when attachment_status is 2.
AppearanceBootstrapResult bootstrap_appearance(const Uuid& agent,const Uuid& root,
    const AppearanceCapabilities&,std::stop_token,const HttpTransport&,
    const std::function<void(std::vector<AttachmentItem>)>& attachments={});
}
