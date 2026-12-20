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

#include <wx/dcclient.h>
#include <wx/display.h>
#include <wx/font.h>
#include <wx/gdicmn.h>
#include <wx/stattext.h>
#include <wx/version.h>
#include <wx/window.h>

#include <algorithm>
#include <cmath>

#ifdef __WXQT__
#include <QtGui/QColor>
#include <QtGui/QPalette>
#include <QtWidgets/QWidget>
#endif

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

// Wraps a label at `dip` DIPs. wxQt breaks the text into lines but leaves the
// label one line high, so a sizer shows only the first: there the label is
// also given the height its lines take.
inline void WrapLabel(wxStaticText* label, int dip) {
  label->Wrap(DipOf(label, dip));
#ifdef __WXQT__
  wxClientDC dc(label);
  dc.SetFont(label->GetFont());
  wxCoord w = 0, h = 0;
  dc.GetMultiLineTextExtent(label->GetLabel(), &w, &h);
  label->SetMinSize(wxSize(w + DipOf(label, 4), h));  // Qt draws a bit wider
#endif
}

// The display a window is on, or the first one when it is on none: for
// wxDisplay(DisplayIndexOf(w)), as 3.1 has no wxDisplay(const wxWindow*).
inline unsigned DisplayIndexOf(const wxWindow* w) {
  const int i = wxDisplay::GetFromWindow(w);
  return i == wxNOT_FOUND ? 0u : static_cast<unsigned>(i);
}

// A font's size in points. wxQt on Android hands out fonts defined in pixels,
// whose GetPointSize() is -1: "one size up" from that set a 1 pt font, and
// the PPI's labels came out as dots. Such a font's size is worked out from
// its pixel height and the display's density instead. Elsewhere these are
// just GetPointSize() and SetPointSize().
inline int PointSizeOf(const wxFont& f) {
  const int pt = f.GetPointSize();
  if (pt > 0) return pt;
  const int px = f.GetPixelSize().GetHeight();
  const int ppi = wxGetDisplayPPI().y;
  if (px <= 0 || ppi <= 0) return 10;
  return std::max(1, static_cast<int>(std::lround(px * 72.0 / ppi)));
}

// Sets it, in pixels when that is how the font is defined.
inline void SetPointSizeOf(wxFont& f, int pt) {
  const int ppi = wxGetDisplayPPI().y;
  if (f.GetPointSize() > 0 || ppi <= 0) {
    f.SetPointSize(pt);
    return;
  }
  f.SetPixelSize(
      wxSize(0, std::max(1, static_cast<int>(std::lround(pt * ppi / 72.0)))));
}

// wxQt 3.1.0 keeps a window's colours on the wx side and never hands them to
// the Qt widget, which goes on drawing its text in the palette's black: the
// controls panel's labels and values were black on near-black. This copies
// them into the widget's palette -- foreground for text, background for the
// base of a text field. Elsewhere SetForegroundColour() and friends already
// do the job, and this does nothing.
inline void SyncQtPalette(wxWindow* w) {
#ifdef __WXQT__
  QWidget* q = w ? w->GetHandle() : nullptr;
  if (!q) return;
  auto qc = [](const wxColour& c) {
    return QColor(c.Red(), c.Green(), c.Blue(), c.Alpha());
  };
  QPalette p = q->palette();
  const wxColour fg = w->GetForegroundColour(), bg = w->GetBackgroundColour();
  if (fg.IsOk()) {
    p.setColor(QPalette::WindowText, qc(fg));
    p.setColor(QPalette::Text, qc(fg));
    p.setColor(QPalette::ButtonText, qc(fg));
  }
  if (bg.IsOk()) p.setColor(QPalette::Base, qc(bg));
  q->setPalette(p);
#else
  (void)w;
#endif
}

#endif  // MAYARA_WX_COMPAT_H_
