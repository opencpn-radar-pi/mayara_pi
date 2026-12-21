/******************************************************************************
 * mayara_pi - a transient popup that also works under OpenCPN Android's wxQt.
 *
 * wxQt 3.1.0, which OpenCPN for Android runs, has a wxPopupWindow whose
 * constructors are empty: no Qt widget is ever made, and the first SetSize()
 * dereferences null. Every themed dropdown and the angle slider crashed there.
 *
 * TransientPopup is wxPopupTransientWindow everywhere else. Under wxQt it is a
 * borderless child of the owner's top-level window, raised over its siblings,
 * so no extra top-level window is needed at all. Only what the plugin's popups
 * use is provided: Popup(), Dismiss(), DismissAndNotify() and OnDismiss(). The
 * popups do their own dismissal on an outside click, so the base's is unused;
 * TakeOutsidePress() tells them of a tap too short for their polling to see.
 *****************************************************************************/
#ifndef MAYARA_POPUP_COMPAT_H_
#define MAYARA_POPUP_COMPAT_H_

#include <algorithm>

#include <wx/app.h>
#include <wx/event.h>
#include <wx/popupwin.h>
#include <wx/window.h>

#ifdef __WXQT__

class TransientPopup : public wxWindow, private wxEventFilter {
 public:
  TransientPopup(wxWindow* owner, int style)
      : wxWindow(wxGetTopLevelParent(owner), wxID_ANY, wxDefaultPosition,
                 wxDefaultSize, style),
        m_owner(owner) {
    Hide();
    // A popup elsewhere is its owner's child and goes with it; this one is the
    // top-level window's, so it follows the owner out explicitly. The owners'
    // destructors only hide their popup, counting on that.
    m_owner->Bind(wxEVT_DESTROY, &TransientPopup::OnOwnerDestroyed, this);
  }
  ~TransientPopup() override {
    StopWatching();
    if (m_owner)
      m_owner->Unbind(wxEVT_DESTROY, &TransientPopup::OnOwnerDestroyed, this);
  }

  // The control that opened it (GetParent() is the top-level window here).
  wxWindow* PopupOwner() const { return m_owner; }

  // Places it at a screen position, kept inside the top-level window, which
  // clips it -- shrunk to fit, as it was sized against the whole display.
  void MoveOnScreen(const wxPoint& screen) {
    wxWindow* top = GetParent();
    wxPoint p = top->ScreenToClient(screen);
    const wxSize area = top->GetClientSize();
    wxSize sz = GetSize();
    if (sz.x > area.x || sz.y > area.y) {
      sz.DecTo(area);
      SetSize(sz);
    }
    p.x = std::max(0, std::min(p.x, area.x - sz.x));
    p.y = std::max(0, std::min(p.y, area.y - sz.y));
    Move(p);
  }

  virtual void Popup(wxWindow* focus = nullptr) {
    Show();
    Raise();
    (focus ? focus : this)->SetFocus();
    m_outside_press = false;
    if (!m_watching) {
      wxEvtHandler::AddFilter(this);
      m_watching = true;
    }
  }
  virtual void Dismiss() {
    StopWatching();
    Hide();
  }

  // Whether a press has landed outside it since the last call, and where (in
  // screen coordinates). The popups poll the mouse button for that, which a
  // tap -- over before the next poll -- slips through; every press reaches the
  // event filter, however short.
  bool TakeOutsidePress(wxPoint* at) {
    if (!m_outside_press) return false;
    m_outside_press = false;
    if (at) *at = m_press_at;
    return true;
  }

  // Deferred, as wx defers it for a real popup: the popups destroy themselves
  // from their own handlers and go on using `this` for a moment afterwards. A
  // plain child window's Destroy() would delete it there and then.
  bool Destroy() override {
    Hide();
    if (m_scheduled) return true;
    if (wxTheApp) {
      m_scheduled = true;
      wxTheApp->ScheduleForDestruction(this);
      return true;
    }
    return wxWindow::Destroy();
  }
  virtual void DismissAndNotify() {
    Dismiss();
    OnDismiss();
  }

 protected:
  virtual void OnDismiss() {}

 private:
  int FilterEvent(wxEvent& e) override {
    if (e.GetEventType() != wxEVT_LEFT_DOWN || !IsShown()) return Event_Skip;
    wxWindow* w = wxDynamicCast(e.GetEventObject(), wxWindow);
    if (!w) return Event_Skip;
    for (wxWindow* p = w; p; p = p->GetParent())
      if (p == this) return Event_Skip;  // inside: its own handlers deal
    m_outside_press = true;
    m_press_at = w->ClientToScreen(static_cast<wxMouseEvent&>(e).GetPosition());
    return Event_Skip;  // still delivered: the press may be for that window
  }

  void StopWatching() {
    if (!m_watching) return;
    wxEvtHandler::RemoveFilter(this);
    m_watching = false;
  }

  void OnOwnerDestroyed(wxWindowDestroyEvent& e) {
    e.Skip();
    if (e.GetEventObject() != m_owner) return;
    m_owner = nullptr;  // its event table goes with it: nothing to unbind
    // Already on its way out (its timers stopped before that): leave it to it.
    if (m_scheduled) return;
    // Now, not at idle: the popups' timers call into the owner they belong to.
    delete this;
  }

  wxWindow* m_owner;
  bool m_scheduled = false;  // Destroy() has queued it for deletion
  bool m_watching = false;   // registered as an event filter
  bool m_outside_press = false;
  wxPoint m_press_at;
};

#else

class TransientPopup : public wxPopupTransientWindow {
 public:
  TransientPopup(wxWindow* owner, int style)
      : wxPopupTransientWindow(owner, style) {}
  wxWindow* PopupOwner() const { return GetParent(); }
  void MoveOnScreen(const wxPoint& screen) { Move(screen); }
  // Polling the mouse button catches presses well enough with a mouse.
  bool TakeOutsidePress(wxPoint*) { return false; }
};

#endif

#endif  // MAYARA_POPUP_COMPAT_H_
