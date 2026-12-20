/******************************************************************************
 * mayara_pi - an angle, shown and edited in degrees.
 *
 * Looks like a value field. A tap opens a tall vertical slider next to it,
 * bottom to top over the control's range (-180..180 for most), sized for a
 * finger rather than a mouse: a drag anywhere along the track, - and + for
 * single steps, the wheel, the arrow keys, or digits typed straight in.
 *
 * Events, both wxCommandEvent with GetInt() unused (read GetDegrees()):
 *   wxEVT_SLIDER      the value moved while the slider is open (live)
 *   wxEVT_TEXT_ENTER  the value was settled: the slider closed on a changed
 *                     value, or an arrow key stepped it while closed
 * Escape closes the slider and puts the value back as it was.
 *****************************************************************************/
#ifndef MAYARA_ANGLE_FIELD_H_
#define MAYARA_ANGLE_FIELD_H_

#include <wx/control.h>
#include <wx/timer.h>
#include <wx/wx.h>

#include "AngleScale.h"
#include "MayaraTheme.h"

class AnglePopup;  // defined in AngleField.cpp

class AngleField : public wxControl {
 public:
  AngleField(wxWindow* parent, const MayaraTheme& theme,
             const AngleScale& scale, const wxString& title);
  ~AngleField() override;

  double GetDegrees() const { return m_deg; }
  // Ignored while the slider is open: a value arriving from the radar must not
  // yank the thumb out from under a finger.
  void SetDegrees(double deg);
  bool IsEditing() const { return m_popup != nullptr; }
  // Read-only fields look dimmed and do not open.
  void SetReadOnly(bool ro);
  const AngleScale& Scale() const { return m_scale; }
  wxString Format(double deg) const;

  // AnglePopup's way back in.
  void PopupMoved(double deg);
  void PopupClosed(bool keep, bool reopen_suppressed);

 private:
  void OnPaint(wxPaintEvent&);
  void OnClick(wxMouseEvent&);
  void OnKeyDown(wxKeyEvent&);
  void OnWheel(wxMouseEvent&);
  void Open();
  void ForgetClosingPress();
  void Send(const wxEventType& type);

  MayaraTheme m_theme;
  AngleScale m_scale;
  wxString m_title;
  double m_deg = 0;
  double m_before = 0;  // the value when the slider opened, for Escape
  bool m_read_only = false;
  bool m_pressed_here = false;
  bool m_suppress_next_open = false;
  // The slider was just closed by a press on this field whose LEFT_DOWN has
  // not been delivered yet; that LEFT_DOWN takes it as its own. Lasts only
  // until that press ends: m_release_watch polls the button and drops it.
  bool m_closed_by_this_press = false;
  wxTimer m_release_watch;
  // Events queued by Send() and not yet delivered. While any are, the value
  // they report must not be overwritten by a refresh from the model.
  int m_pending_sends = 0;
  AnglePopup* m_popup = nullptr;
};

#endif  // MAYARA_ANGLE_FIELD_H_
