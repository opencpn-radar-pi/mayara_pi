/******************************************************************************
 * mayara_pi - owner-drawn, theme-aware controls.
 *
 * Native macOS controls ignore custom colours, so the control panel uses these
 * instead. They emit the same wx events as their native counterparts so the
 * panel logic is largely unchanged:
 *   ThemedButton  -> wxEVT_BUTTON, or wxEVT_TOGGLEBUTTON when toggle=true
 *   ThemedSlider  -> wxEVT_SCROLL_THUMBTRACK / _THUMBRELEASE (value 0..1000)
 *   ThemedChoice  -> wxEVT_CHOICE
 *****************************************************************************/
#ifndef MAYARA_THEMED_CONTROLS_H_
#define MAYARA_THEMED_CONTROLS_H_

#include <functional>
#include <vector>

#include <wx/control.h>
#include <wx/wx.h>

#include "MayaraTheme.h"

class ThemedButton : public wxControl {
 public:
  ThemedButton(wxWindow* parent, const wxString& label, const MayaraTheme& theme,
               bool toggle = false);
  void SetTheme(const MayaraTheme& t);
  // Re-measures: a button whose label changes after construction (Edit
  // becomes Cancel) otherwise keeps the width the first label asked for.
  void SetLabel(const wxString& label) override;
  bool GetValue() const { return m_pressed; }       // toggle state
  void SetValue(bool v);
  void SetActiveColour(const wxColour& c) { m_active = c; m_has_active = true; }

 private:
  void OnPaint(wxPaintEvent&);
  void OnClick(wxMouseEvent&);

  MayaraTheme m_theme;
  bool m_toggle;
  bool m_pressed = false;
  bool m_has_active = false;
  wxColour m_active;
  // Without capture, wx delivers LEFT_UP to whichever window is under the
  // pointer at release, not necessarily the one that got the matching
  // LEFT_DOWN -- so OnClick (bound to LEFT_UP, see the .cpp) only fires when
  // this button itself saw the press.
  bool m_pressed_here = false;
};

class ThemedSlider : public wxControl {
 public:
  ThemedSlider(wxWindow* parent, const MayaraTheme& theme);  // range 0..1000
  void SetTheme(const MayaraTheme& t);
  int GetValue() const { return m_value; }
  void SetValue(int v);
  // Keys, while the slider has the focus: `step(n)` for the arrow keys (n is
  // +1 or -1; right and up increase) and Page Up / Down (+10 / -10), and
  // Enter and Escape. The slider does not move itself: whoever owns the
  // value steps it in its own units and sets it back. Tab goes on to the
  // next control.
  void SetKeyHandlers(std::function<void(int)> step,
                      std::function<void()> enter,
                      std::function<void()> escape);

 private:
  void OnPaint(wxPaintEvent&);
  void OnMouse(wxMouseEvent&);
  void OnKeyDown(wxKeyEvent&);
  void SetFromX(int x, bool dragging);

  MayaraTheme m_theme;
  int m_value = 0;
  bool m_dragging = false;
  std::function<void(int)> m_key_step;
  std::function<void()> m_key_enter;
  std::function<void()> m_key_escape;
};

class ThemedChoicePopup;  // defined in ThemedControls.cpp

class ThemedChoice : public wxControl {
 public:
  ThemedChoice(wxWindow* parent, const MayaraTheme& theme);
  ~ThemedChoice() override;
  void SetTheme(const MayaraTheme& t);
  void Append(const wxString& label, int data = 0);
  void Clear();
  int GetCount() const { return static_cast<int>(m_items.size()); }
  int GetSelection() const { return m_selection; }
  void SetSelection(int i);
  int GetItemData(int i) const;

 private:
  void OnPaint(wxPaintEvent&);
  void OnClick(wxMouseEvent&);
  void OnKeyDown(wxKeyEvent&);
  void OnFocusChange(wxFocusEvent&);
  void OpenPopup();
  void ClosePopup();               // dismisses m_open_popup, if any
  void MoveSelection(int delta);  // arrow keys, closed: change value directly

  struct Item {
    wxString label;
    int data;
  };
  MayaraTheme m_theme;
  std::vector<Item> m_items;
  int m_selection = -1;
  // The open dropdown list, if any -- a wxPopupTransientWindow child of this
  // control. Tracked so it can be dismissed (releasing its mouse capture)
  // before this control is destroyed out from under it: DestroyChildren()
  // (e.g. ControlsPanel::Rebuild(), on a schema change while the list is open)
  // deletes children immediately, bypassing the popup's own deferred-delete
  // Destroy() and any chance to clean up first -- a still-capturing popup
  // deleted that way leaves wxWindow::GetCapture() dangling, crashing on the
  // next mouse event anywhere in the app.
  ThemedChoicePopup* m_open_popup = nullptr;
  // Set when the popup's watchdog dismissed it mid-press (see
  // ThemedChoicePopup::SetOnClose): the LEFT_UP still to come belongs to that
  // same press and must not reopen a fresh popup. OnClick() clears it.
  bool m_suppress_next_open = false;
};

#endif  // MAYARA_THEMED_CONTROLS_H_
