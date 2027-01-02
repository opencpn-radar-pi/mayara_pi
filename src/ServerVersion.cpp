/******************************************************************************
 * mayara_pi - comparing mayara-server release versions.
 *****************************************************************************/
#include "ServerVersion.h"

#include <cctype>

namespace {

// Reads one number at `pos`, moving past it. -1 when there is none.
long ReadNumber(const std::string& s, size_t* pos) {
  if (*pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[*pos])))
    return -1;
  long n = 0;
  while (*pos < s.size() &&
         std::isdigit(static_cast<unsigned char>(s[*pos]))) {
    if (n < 1000000) n = n * 10 + (s[*pos] - '0');
    ++*pos;
  }
  return n;
}

}  // namespace

bool VersionAtLeast(const std::string& version, int major, int minor,
                    int patch) {
  size_t pos = 0;
  if (pos < version.size() && (version[pos] == 'v' || version[pos] == 'V'))
    ++pos;
  long parts[3] = {0, 0, 0};
  for (int i = 0; i < 3; ++i) {
    const long n = ReadNumber(version, &pos);
    if (n < 0) {
      if (i == 0) return false;  // not a version at all
      break;                     // "3.22" means 3.22.0
    }
    parts[i] = n;
    if (pos >= version.size() || version[pos] != '.') break;
    ++pos;
  }
  const long want[3] = {major, minor, patch};
  for (int i = 0; i < 3; ++i)
    if (parts[i] != want[i]) return parts[i] > want[i];
  return true;
}
