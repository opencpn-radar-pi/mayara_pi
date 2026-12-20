/******************************************************************************
 * mayara_pi - what newer wxWidgets has and OpenCPN Android's does not.
 *
 * OpenCPN on Android runs a wxQt fork at 3.1.0, a development snapshot from
 * before FromDIP existed, and plugins are compiled against its headers
 * (OCPNAndroidCommon). Everywhere else the plugin is built with wx 3.2 or
 * later, where none of this is active and every call below is the real one.
 *****************************************************************************/
#ifndef MAYARA_WX_COMPAT_H_
#define MAYARA_WX_COMPAT_H_

#include <wx/display.h>
#include <wx/version.h>
#include <wx/window.h>

// FromDIP() arrived with wx 3.1.1 (the 3.1.0 snapshot above lacks it).
#if wxCHECK_VERSION(3, 1, 1)
#define MAYARA_WX_HAS_DIP 1
#else
#define MAYARA_WX_HAS_DIP 0
#endif

#if !MAYARA_WX_HAS_DIP
#include <wx/gdicmn.h>

#include <algorithm>
#include <cmath>

namespace mayara_wx {
// Device pixels per DIP: the display's density over the 96 dpi a DIP means.
// One figure for the process, as the tablet has one screen.
inline double DipScale() {
  static const double scale = [] {
    const wxSize ppi = wxGetDisplayPPI();
    const double s = ppi.y > 0 ? ppi.y / 96.0 : 1.0;
    return std::min(4.0, std::max(1.0, s));
  }();
  return scale;
}
}  // namespace mayara_wx

// Stand-ins for wxWindow::FromDIP. Inside a window's own methods an unqualified
// FromDIP(...) finds the member on newer wx; this old wx has none, so the
// lookup carries on out to these.
inline int FromDIP(int d) {
  return d == wxDefaultCoord
             ? d
             : static_cast<int>(std::lround(d * mayara_wx::DipScale()));
}
inline wxSize FromDIP(const wxSize& s) {
  return wxSize(FromDIP(s.x), FromDIP(s.y));
}
inline wxPoint FromDIP(const wxPoint& p) {
  return wxPoint(FromDIP(p.x), FromDIP(p.y));
}
#endif

// FromDIP of some other window: `DipOf(label, 330)` for `label->FromDIP(330)`.
template <typename T>
inline T DipOf(const wxWindow* w, const T& v) {
#if MAYARA_WX_HAS_DIP
  return w->FromDIP(v);
#else
  (void)w;
  return FromDIP(v);
#endif
}

// The display a window is on, or the first one when it is on none: for
// wxDisplay(DisplayIndexOf(w)), as 3.1 has no wxDisplay(const wxWindow*).
inline unsigned DisplayIndexOf(const wxWindow* w) {
  const int i = wxDisplay::GetFromWindow(w);
  return i == wxNOT_FOUND ? 0u : static_cast<unsigned>(i);
}

#endif  // MAYARA_WX_COMPAT_H_
