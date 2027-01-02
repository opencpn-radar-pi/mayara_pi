/******************************************************************************
 * mayara_pi - comparing mayara-server release versions.
 *
 * Kept free of wx so the tests can reach it.
 *****************************************************************************/
#ifndef MAYARA_SERVER_VERSION_H_
#define MAYARA_SERVER_VERSION_H_

#include <string>

// True when `version` ("v3.22.0", "3.22.1", "v3.22.0-beta.1") is at least
// major.minor.patch. A pre-release counts as its release: a beta of 3.22
// already has what 3.22 has. False for anything that does not start with
// numbers, so an unknown version never unlocks a newer flag.
bool VersionAtLeast(const std::string& version, int major, int minor,
                    int patch = 0);

#endif  // MAYARA_SERVER_VERSION_H_
