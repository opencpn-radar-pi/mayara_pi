/******************************************************************************
 * mayara_pi - an angle, shown and edited in degrees. See AngleField.h.
 *****************************************************************************/
#include "AngleField.h"
#include "PopupCompat.h"
#include "WxCompat.h"

#include <algorithm>
#include <cmath>

#include <wx/dcbuffer.h>
#include <wx/display.h>
#include <wx/popupwin.h>
#include <wx/timer.h>

namespace {

wxColour Mix(const wxColour& a, const wxColour& b, double t) {
  return wxColour(
      static_cast<unsigned char>(a.Red() + (b.Red() - a.Red()) * t),
      static_cast<unsigned char>(a.Green() + (b.Green() - a.Green()) * t),
      static_cast<unsigned char>(a.Blue() + (b.Blue() - a.Blue()) * t));
}

// An explicit code point rather than a literal: MSVC decodes the source in the
// active code page unless /utf-8 is passed, which mangles it.
const wxString& Degree() {
  static const wxString s(wxUniChar(0x00B0));
  return s;
}

int ClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

}  // namespace

// The tall slider a tap on an AngleField opens. Owner-drawn and transient,
// like ThemedChoicePopup, and for the same reasons dismissed by watching the
// real mouse state rather than by the base class's capture and focus paths.
class AnglePopup : public TransientPopup {
 public:
  AnglePopup(AngleField* field, const MayaraTheme& theme, const wxString& title,
             double deg)
      : TransientPopup(field, wxBORDER_NONE),
        m_field(field),
        m_theme(theme),
        m_title(title),
        m_deg(deg) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &AnglePopup::OnPaint, this);
    Bind(wxEVT_LEFT_DOWN, &AnglePopup::OnLeftDown, this);
    Bind(wxEVT_LEFT_DCLICK, &AnglePopup::OnLeftDown, this);
    Bind(wxEVT_LEFT_UP, &AnglePopup::OnLeftUp, this);
    Bind(wxEVT_MOTION, &AnglePopup::OnMotion, this);
    Bind(wxEVT_MOUSEWHEEL, &AnglePopup::OnWheel, this);
    // Keys normally reach the field, which forwards them (see HandleKey), but
    // where the platform does give the popup focus they arrive here.
    Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) { HandleKey(e); });
    m_watch.SetOwner(this, kWatchTimer);
    m_repeat.SetOwner(this, kRepeatTimer);
    Bind(wxEVT_TIMER, &AnglePopup::OnWatch, this, kWatchTimer);
    Bind(wxEVT_TIMER, &AnglePopup::OnRepeat, this, kRepeatTimer);
  }

  // The field is going away under us: forget it, and stop anything that could
  // still call into it before the window system gets round to deleting us.
  void Detach() {
    m_field = nullptr;
    m_watch.Stop();
    m_repeat.Stop();
  }

  void Close(bool keep) {
    m_keep = keep;
    DismissAndNotify();
  }

  // Beside the field, the side with more room, centred on it vertically and
  // kept on the screen. As tall as the screen comfortably allows: the taller
  // the track, the finer a finger can place the thumb.
  void ShowBeside(wxWindow* anchor) {
    const wxRect area = wxDisplay(DisplayIndexOf(anchor)).GetClientArea();
    const int margin = FromDIP(8);
    const int w = FromDIP(170);
    const int h = std::max(FromDIP(260),
                           std::min(FromDIP(560), area.height - 2 * margin));
    SetSize(w, h);
    const wxRect a = anchor->GetScreenRect();
    const int room_right = area.GetRight() - a.GetRight();
    const int room_left = a.GetLeft() - area.GetLeft();
    int x = room_right >= w + margin || room_right >= room_left
                ? a.GetRight() + margin
                : a.GetLeft() - margin - w;
    int y = a.GetTop() + a.height / 2 - h / 2;
    x = ClampInt(x, area.GetLeft(), std::max(area.GetLeft(), area.GetRight() - w));
    y = ClampInt(y, area.GetTop(), std::max(area.GetTop(), area.GetBottom() - h));
    MoveOnScreen(wxPoint(x, y));
    Layout();
    Popup();
    m_watch.Start(30);
  }

  // The field forwards its keys while we are open: a borderless popup does not
  // reliably get keyboard focus in this embedding (see ThemedChoicePopup).
  void HandleKey(wxKeyEvent& e) {
    const int code = e.GetKeyCode();
    switch (code) {
      case WXK_ESCAPE:
        Close(false);
        return;
      case WXK_RETURN:
      case WXK_NUMPAD_ENTER:
        if (!m_typed.empty()) {
          double d = 0;
          if (m_typed.ToCDouble(&d)) MoveTo(Scale().Wrap(d));
        }
        Close(true);
        return;
      case WXK_UP:
      case WXK_RIGHT:
        Step(+1);
        return;
      case WXK_DOWN:
      case WXK_LEFT:
        Step(-1);
        return;
      case WXK_PAGEUP:
        MoveTo(Scale().Snap(m_deg + 10.0));
        return;
      case WXK_PAGEDOWN:
        MoveTo(Scale().Snap(m_deg - 10.0));
        return;
      case WXK_HOME:
        MoveTo(Scale().lo);
        return;
      case WXK_END:
        MoveTo(Scale().hi);
        return;
      case WXK_BACK:
        if (!m_typed.empty()) {
          m_typed.RemoveLast();
          Refresh();
        }
        return;
      default:
        break;
    }
    const int uc = e.GetUnicodeKey();
    if ((uc >= '0' && uc <= '9') || uc == '-' || uc == '.' || uc == ',') {
      TypeChar(uc == ',' ? '.' : static_cast<char>(uc));
      return;
    }
    e.Skip();
  }

  void TypeChar(char c) {
    if (m_typed.length() >= 7) return;
    if (c == '-' && !m_typed.empty()) return;
    if (c == '.' && m_typed.Contains(".")) return;
    m_typed += c;
    Refresh();
  }

 protected:
  void OnDismiss() override {
    if (m_dismissed) return;
    m_dismissed = true;
    m_watch.Stop();
    m_repeat.Stop();
    if (m_field) {
      AngleField* f = m_field;
      m_field = nullptr;
      f->SetFocus();
      f->PopupClosed(m_keep, m_reopen_suppressed);
    }
    Destroy();
  }

 private:
  enum { kWatchTimer = wxID_HIGHEST + 1, kRepeatTimer };
  enum Target { kNone, kTrack, kPlus, kMinus, kDone };

  const AngleScale& Scale() const {
    static const AngleScale fallback;
    return m_field ? m_field->Scale() : fallback;
  }

  // Layout, all in client pixels. Top to bottom: title, readout, +, the track,
  // -, Done.
  int Pad() const { return FromDIP(8); }
  int ButtonH() const { return FromDIP(44); }
  int ThumbR() const { return FromDIP(15); }
  wxRect TitleRect() const {
    return wxRect(Pad(), Pad(), GetClientSize().x - 2 * Pad(), FromDIP(20));
  }
  wxRect ReadoutRect() const {
    const wxRect t = TitleRect();
    return wxRect(Pad(), t.GetBottom() + 1, t.width, FromDIP(40));
  }
  wxRect PlusRect() const {
    const wxRect r = ReadoutRect();
    return wxRect(Pad(), r.GetBottom() + 1 + FromDIP(4), r.width, ButtonH());
  }
  wxRect DoneRect() const {
    const wxSize cs = GetClientSize();
    return wxRect(Pad(), cs.y - Pad() - ButtonH(), cs.x - 2 * Pad(), ButtonH());
  }
  wxRect MinusRect() const {
    const wxRect d = DoneRect();
    return wxRect(Pad(), d.GetTop() - FromDIP(6) - ButtonH(), d.width,
                  ButtonH());
  }
  // The whole band between + and - takes a press; the line itself is inset by
  // the thumb's radius so the thumb never overhangs the buttons.
  wxRect TrackBand() const {
    const wxRect p = PlusRect(), m = MinusRect();
    return wxRect(0, p.GetBottom() + 1, GetClientSize().x,
                  m.GetTop() - p.GetBottom() - 1);
  }
  int TrackTop() const { return TrackBand().GetTop() + ThumbR() + FromDIP(4); }
  int TrackBottom() const {
    return TrackBand().GetBottom() - ThumbR() - FromDIP(4);
  }
  int TrackX() const { return GetClientSize().x * 5 / 8; }

  int YFor(double deg) const {
    const int t = TrackTop(), b = TrackBottom();
    return b - static_cast<int>(std::lround(Scale().ToFraction(deg) * (b - t)));
  }
  double DegAt(int y) const {
    const int t = TrackTop(), b = TrackBottom();
    if (b <= t) return m_deg;
    return Scale().FromFraction(static_cast<double>(b - y) / (b - t));
  }

  Target HitTest(const wxPoint& p) const {
    if (PlusRect().Contains(p)) return kPlus;
    if (MinusRect().Contains(p)) return kMinus;
    if (DoneRect().Contains(p)) return kDone;
    if (TrackBand().Contains(p)) return kTrack;
    return kNone;
  }

  void MoveTo(double deg) {
    m_typed.clear();
    if (deg == m_deg) {
      Refresh();
      return;
    }
    m_deg = deg;
    Refresh();
    if (m_field) m_field->PopupMoved(m_deg);
  }

  void Step(int dir) {
    const AngleScale& s = Scale();
    MoveTo(s.Snap(m_deg + dir * s.step));
  }

  void OnLeftDown(wxMouseEvent& e) {
    m_press = HitTest(e.GetPosition());
    if (m_press == kTrack) {
      m_dragging = true;
      MoveTo(DegAt(e.GetY()));
    } else if (m_press == kPlus || m_press == kMinus) {
      Step(m_press == kPlus ? +1 : -1);
      m_repeat.StartOnce(450);  // held: keep stepping
    }
    Refresh();
  }

  void OnMotion(wxMouseEvent& e) {
    if (m_dragging && e.LeftIsDown()) MoveTo(DegAt(e.GetY()));
  }

  void OnLeftUp(wxMouseEvent& e) {
    const Target was = m_press;
    m_press = kNone;
    m_repeat.Stop();
    if (m_dragging) {
      m_dragging = false;
      MoveTo(DegAt(e.GetY()));
    }
    Refresh();
    if (was == kDone && HitTest(e.GetPosition()) == kDone) Close(true);
  }

  void OnWheel(wxMouseEvent& e) {
    const int delta = e.GetWheelDelta() > 0 ? e.GetWheelDelta() : 120;
    m_spun += e.GetWheelRotation();
    const int notches = m_spun / delta;
    if (notches == 0) return;
    m_spun -= notches * delta;
    const AngleScale& s = Scale();
    MoveTo(s.Snap(m_deg + notches * s.step));
  }

  void OnRepeat(wxTimerEvent&) {
    if (!wxGetMouseState().LeftIsDown() ||
        HitTest(ScreenToClient(wxGetMousePosition())) != m_press) {
      m_press = kNone;
      Refresh();
      return;
    }
    if (m_press == kPlus || m_press == kMinus) {
      Step(m_press == kPlus ? +1 : -1);
      m_repeat.StartOnce(60);
    }
  }

  // A drag that wanders off the popup keeps going (nothing holds capture, so
  // follow the real pointer), and a press anywhere else closes it, keeping the
  // value: on a touch screen, tapping away is how you say "done".
  void OnWatch(wxTimerEvent&) {
    const wxMouseState ms = wxGetMouseState();
    if (m_dragging) {
      if (!ms.LeftIsDown()) {
        m_dragging = false;
        m_press = kNone;
        Refresh();
      } else {
        MoveTo(DegAt(ScreenToClient(wxGetMousePosition()).y));
      }
      return;
    }
    wxPoint at = wxGetMousePosition();
    if ((ms.LeftIsDown() && !GetScreenRect().Contains(at)) ||
        TakeOutsidePress(&at)) {
      // Only a press on the field itself must not reopen the slider on its
      // release; a press anywhere else just closes it.
      m_reopen_suppressed =
          m_field && m_field->GetScreenRect().Contains(at);
      Close(true);
    }
  }

  void DrawButton(wxDC& dc, const wxRect& r, const wxString& label,
                  bool down) const {
    dc.SetBrush(wxBrush(down ? Mix(m_theme.lozenge_bg, m_theme.text, 0.35)
                             : m_theme.lozenge_bg));
    dc.SetPen(wxPen(m_theme.lozenge_border));
    dc.DrawRoundedRectangle(r, FromDIP(6));
    wxCoord tw, th;
    dc.GetTextExtent(label, &tw, &th);
    dc.SetTextForeground(m_theme.text);
    dc.DrawText(label, r.x + (r.width - tw) / 2, r.y + (r.height - th) / 2);
  }

  void OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    const wxSize cs = GetClientSize();
    dc.SetPen(wxPen(m_theme.lozenge_border));
    dc.SetBrush(wxBrush(m_theme.panel_bg));
    dc.DrawRectangle(0, 0, cs.x, cs.y);

    const wxFont base = GetFont();
    dc.SetFont(base);
    dc.SetTextForeground(m_theme.dim_text);
    {
      const wxRect r = TitleRect();
      const wxString t =
          wxControl::Ellipsize(m_title, dc, wxELLIPSIZE_END, r.width);
      wxCoord tw, th;
      dc.GetTextExtent(t, &tw, &th);
      dc.DrawText(t, r.x + (r.width - tw) / 2, r.y);
    }

    // The readout, large. While digits are being typed it shows those, with a
    // caret, so it is plain that Enter will take them.
    {
      wxFont big = base;
      SetPointSizeOf(big, std::max(14, PointSizeOf(base) * 2));
      big.MakeBold();
      dc.SetFont(big);
      const wxString s = m_typed.empty()
                             ? (m_field ? m_field->Format(m_deg) : wxString())
                             : m_typed + "_";
      dc.SetTextForeground(m_typed.empty() ? m_theme.text : m_theme.accent);
      const wxRect r = ReadoutRect();
      wxCoord tw, th;
      dc.GetTextExtent(s, &tw, &th);
      dc.DrawText(s, r.x + (r.width - tw) / 2, r.y + (r.height - th) / 2);
    }

    wxFont mid = base;
    SetPointSizeOf(mid, std::max(11, PointSizeOf(base) * 3 / 2));
    mid.MakeBold();
    dc.SetFont(mid);
    DrawButton(dc, PlusRect(), "+", m_press == kPlus);
    DrawButton(dc, MinusRect(), "-", m_press == kMinus);
    dc.SetFont(base);
    DrawButton(dc, DoneRect(), _("Done"), m_press == kDone);

    // The track: a scale of labelled ticks on the left, filled from zero (or
    // from the bottom, on a range that does not include zero) to the thumb.
    const AngleScale& s = Scale();
    const int x = TrackX(), top = TrackTop(), bot = TrackBottom();
    if (bot <= top) return;
    const double span = s.hi - s.lo;
    double every = 180;
    for (double c : {15.0, 30.0, 45.0, 90.0, 180.0}) {
      if ((bot - top) * c / span >= FromDIP(26)) {
        every = c;
        break;
      }
    }
    dc.SetFont(base);
    dc.SetPen(wxPen(m_theme.dim_text));
    dc.SetTextForeground(m_theme.dim_text);
    for (double d = std::ceil(s.lo / every) * every; d <= s.hi + 1e-9;
         d += every) {
      const int y = YFor(d);
      dc.DrawLine(x - FromDIP(18), y, x - FromDIP(8), y);
      const wxString lab = wxString::Format("%.0f", d) + Degree();
      wxCoord tw, th;
      dc.GetTextExtent(lab, &tw, &th);
      dc.DrawText(lab, x - FromDIP(22) - tw, y - th / 2);
    }

    const int w = FromDIP(6);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(m_theme.lozenge_border));
    dc.DrawRoundedRectangle(x - w / 2, top, w, bot - top, w / 2);
    const double from = (s.lo <= 0 && s.hi >= 0) ? 0.0 : s.lo;
    const int y0 = YFor(from), y1 = YFor(m_deg);
    dc.SetBrush(wxBrush(m_theme.text));
    dc.DrawRectangle(x - w / 2, std::min(y0, y1), w, std::abs(y1 - y0) + 1);
    dc.SetBrush(wxBrush(m_dragging ? m_theme.accent : m_theme.text));
    dc.SetPen(wxPen(m_theme.panel_bg, FromDIP(2)));
    dc.DrawCircle(x, y1, ThumbR());
  }

  AngleField* m_field;
  MayaraTheme m_theme;
  wxString m_title;
  double m_deg;
  wxString m_typed;
  Target m_press = kNone;
  bool m_dragging = false;
  bool m_keep = true;
  bool m_dismissed = false;
  bool m_reopen_suppressed = false;
  int m_spun = 0;
  wxTimer m_watch;
  wxTimer m_repeat;
};

// ------------------------------------------------------------------ AngleField
AngleField::AngleField(wxWindow* parent, const MayaraTheme& theme,
                       const AngleScale& scale, const wxString& title)
    : wxControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                wxBORDER_NONE | wxWANTS_CHARS),
      m_theme(theme),
      m_scale(scale),
      m_title(title) {
  SetBackgroundStyle(wxBG_STYLE_PAINT);
  if (theme.menu_font_pt > 0) {
    wxFont f = GetFont();
    SetPointSizeOf(f, theme.menu_font_pt);
    SetFont(f);
  }
  m_deg = m_scale.Snap(0.0);
  // Wide enough for the widest value this scale can show.
  wxCoord tw1, tw2, th;
  GetTextExtent(Format(m_scale.lo), &tw1, &th);
  GetTextExtent(Format(m_scale.hi), &tw2, &th);
  SetMinSize(wxSize(std::max(tw1, tw2) + FromDIP(18), th + FromDIP(12)));
  Bind(wxEVT_PAINT, &AngleField::OnPaint, this);
  // On LEFT_UP, like ThemedChoice: opening on the press left the popup to read
  // that same press's release as a tap on whatever lay under the pointer.
  Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) {
    m_pressed_here = true;
    // A press here that closes the slider must not reopen it on release: that
    // is the case while the slider is still open, or when the slider's watch
    // already closed it for this very press (it saw the press on the field
    // before this event arrived). Any other press is a fresh tap.
    m_suppress_next_open = m_popup != nullptr || m_closed_by_this_press;
    ForgetClosingPress();
  });
  Bind(wxEVT_LEFT_UP, &AngleField::OnClick, this);
  Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent& e) {
    m_pressed_here = false;
    e.Skip();
  });
  Bind(wxEVT_KEY_DOWN, &AngleField::OnKeyDown, this);
  // The press that closed the slider may never reach this field: it can slide
  // off before LEFT_DOWN or end elsewhere. Follow the button itself, and once
  // it is up, drop the flag after any mouse events still queued for that
  // press have been handled.
  m_release_watch.SetOwner(this);
  Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
    if (wxGetMouseState().LeftIsDown()) return;
    m_release_watch.Stop();
    CallAfter([this] { ForgetClosingPress(); });
  });
  Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
    Refresh();
    e.Skip();
  });
  Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
    Refresh();
    e.Skip();
  });
}

AngleField::~AngleField() {
  // Bare Dismiss(), as in ~ThemedChoice: OnDismiss() would call back into
  // this half-destroyed control.
  if (m_popup) {
    m_popup->Detach();
    m_popup->Dismiss();
    m_popup = nullptr;
  }
}

wxString AngleField::Format(double deg) const {
  return wxString::Format("%.*f", m_scale.Decimals(), deg) + Degree();
}

void AngleField::SetDegrees(double deg) {
  if (m_popup || m_pending_sends > 0) return;
  const double v = m_scale.Wrap(deg);
  if (v == m_deg) return;
  m_deg = v;
  Refresh();
}

void AngleField::SetReadOnly(bool ro) {
  if (ro == m_read_only) return;
  m_read_only = ro;
  // Not kept: whatever made the field read-only (Auto, an edit ending) was not
  // the user settling on the value under the thumb.
  if (ro && m_popup) m_popup->Close(false);
  Refresh();
}

void AngleField::Send(const wxEventType& type) {
  // Deferred: a handler may rebuild the panel, which destroys this control;
  // wx drops pending calls for a window that is deleted first.
  ++m_pending_sends;
  CallAfter([this, type]() {
    --m_pending_sends;
    wxCommandEvent e(type, GetId());
    e.SetEventObject(this);
    ProcessWindowEvent(e);
  });
}

void AngleField::PopupMoved(double deg) {
  m_deg = deg;
  Refresh();
  Send(wxEVT_SLIDER);
}

void AngleField::PopupClosed(bool keep, bool reopen_suppressed) {
  m_popup = nullptr;
  // The watch saw a press on this field. If its LEFT_DOWN has not arrived yet
  // (m_pressed_here is still false), that event belongs to the press which
  // closed the slider; once it has, the flag above already covers it.
  m_closed_by_this_press = reopen_suppressed && !m_pressed_here;
  if (m_closed_by_this_press) m_release_watch.Start(30);
  if (!keep && m_deg != m_before) {
    m_deg = m_before;
    Send(wxEVT_SLIDER);  // live listeners follow the value back
  } else if (keep && m_deg != m_before) {
    Send(wxEVT_TEXT_ENTER);
  }
  Refresh();
}

void AngleField::ForgetClosingPress() {
  m_closed_by_this_press = false;
  m_release_watch.Stop();
}

void AngleField::Open() {
  if (m_read_only || !IsEnabled() || m_popup) return;
  m_before = m_deg;
  m_popup = new AnglePopup(this, m_theme, m_title, m_deg);
  m_popup->ShowBeside(this);
  Refresh();
}

void AngleField::OnClick(wxMouseEvent&) {
  const bool fire = m_pressed_here;
  m_pressed_here = false;
  ForgetClosingPress();
  SetFocus();
  if (m_suppress_next_open) {
    // The release of the press that closed the slider (or is closing it, if
    // its watch has not run yet): not a new tap.
    m_suppress_next_open = false;
    if (m_popup) m_popup->Close(true);
    return;
  }
  if (fire && !m_popup) Open();
}

void AngleField::OnKeyDown(wxKeyEvent& e) {
  if (m_popup) {
    m_popup->HandleKey(e);
    return;
  }
  if (m_read_only || !IsEnabled()) {
    e.Skip();
    return;
  }
  const int code = e.GetKeyCode();
  if (code == WXK_UP || code == WXK_DOWN) {
    const double v =
        m_scale.Snap(m_deg + (code == WXK_UP ? m_scale.step : -m_scale.step));
    if (v != m_deg) {
      m_deg = v;
      Refresh();
      Send(wxEVT_TEXT_ENTER);
    }
    return;
  }
  if (code == WXK_RETURN || code == WXK_NUMPAD_ENTER || code == WXK_SPACE) {
    Open();
    return;
  }
  // Typing a number opens the slider with what was typed so far; Enter takes
  // it. So a keyboard still does what a text field would.
  const int uc = e.GetUnicodeKey();
  if ((uc >= '0' && uc <= '9') || uc == '-') {
    Open();
    if (m_popup) m_popup->TypeChar(static_cast<char>(uc));
    return;
  }
  e.Skip();
}

void AngleField::OnPaint(wxPaintEvent&) {
  wxAutoBufferedPaintDC dc(this);
  const wxSize sz = GetClientSize();
  dc.SetBackground(wxBrush(m_theme.panel_bg));
  dc.Clear();
  const bool live = !m_read_only && IsEnabled();
  dc.SetBrush(wxBrush(live ? m_theme.lozenge_bg : m_theme.panel_bg));
  const bool lit = m_popup != nullptr || HasFocus();
  dc.SetPen(wxPen(lit && live ? m_theme.text : m_theme.lozenge_border,
                  lit && live ? 2 : 1));
  dc.DrawRoundedRectangle(0, 0, sz.x, sz.y, FromDIP(4));
  dc.SetFont(GetFont());
  dc.SetTextForeground(live ? m_theme.text : m_theme.dim_text);
  const wxString s = Format(m_deg);
  wxCoord tw, th;
  dc.GetTextExtent(s, &tw, &th);
  dc.DrawText(s, sz.x - FromDIP(8) - tw, (sz.y - th) / 2);
}
