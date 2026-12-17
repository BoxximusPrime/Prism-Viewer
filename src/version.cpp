#include "version.h"
#include "prism_version.h"

namespace prism {
const char* version_text() {return PRISM_VERSION_TEXT;}
const char* build_commit() {return PRISM_COMMIT;}
const char* build_date() {return PRISM_BUILD_DATE;}
}
