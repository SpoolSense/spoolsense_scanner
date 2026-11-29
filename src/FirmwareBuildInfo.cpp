#include "FirmwareBuildInfo.h"

// Sole includer of the generated header, so a new commit rebuilds only this file.
#if __has_include("gen/FirmwareBuildCommit.h")
#include "gen/FirmwareBuildCommit.h"
#endif

#ifndef FW_GIT_COMMIT
#define FW_GIT_COMMIT "unknown"
#endif

const char* firmwareBuildCommit() { return FW_GIT_COMMIT; }
