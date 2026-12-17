#pragma once

namespace prism {
// The viewer's version (src/prism_version.h.in): major.minor.patch, as "0.1.1".
const char* version_text();
// The commit it was built from, with "-modified" when the tree had changes not committed, and the UTC build date.
const char* build_commit();
const char* build_date();
}
