/******************************************************************************
 * mayara_pi - radar window content (a grid of radar pictures + a shared
 * control panel), hosted either by a floating frame or a docked AUI pane.
 *****************************************************************************/
#include "PpiWindow.h"
#include "WxCompat.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include <wx/display.h>

#ifdef __WXMSW__
#include <windows.h>
#endif

#include "ControlsPanel.h"
#include "GuardZone.h"
#include "MayaraClient.h"
#include "RadarDisplayPanel.h"

namespace {
// "Mayara radar Halo A" / "Mayara radars Halo A + Halo B".
wxString WindowTitle(MayaraClient* client, const std::vector<int>& idx) {
  std::vector<std::string> names =
      client ? client->RadarNames() : std::vector<std::string>();
  wxString joined;
  for (size_t i = 0; i < idx.size(); ++i) {
    const int ri = idx[i];
    wxString nm = (ri >= 0 && ri < static_cast<int>(names.size()) &&
                   !names[ri].empty())
                      ? wxString::FromUTF8(names[ri].c_str())
                      : wxString::Format("Radar %d", ri + 1);
    if (i) joined += " + ";
    joined += nm;
  }
  if (idx.size() == 1) return "Mayara radar " + joined;
  return "Mayara radars " + joined;
}
}  // namespace

enum { kIdleTimerId = wxID_HIGHEST + 30 };

wxBEGIN_EVENT_TABLE(MayaraPpiWindow, wxPanel)
    EVT_SIZE(MayaraPpiWindow::OnSize)
    EVT_TIMER(kIdleTimerId, MayaraPpiWindow::OnIdleTimer)
wxEND_EVENT_TABLE()

// A picture soloed for an open menu still counts: that hides the others for
// seconds, not long enough to be worth dropping and re-establishing a stream.
std::vector<int> MayaraPpiWindow::RadarIndices() const {
  std::vector<int> out;
  if (!m_pictures_shown) return out;
  for (RadarDisplayPanel* p : m_radars)
    if (p) out.push_back(p->RadarIndex());
  return out;
}

namespace {

// A strip on the docked pane's chart-facing edge that resizes the dock. The
// sash wxAUI draws between dock and chart is a few pixels wide: on a tablet
// no finger finds it. Dragging the strip sets the width. (OpenCPN for Android
// gives every touch in its window to the chart, so the plugin does not dock
// there at all.)
// wxAUI only sizes a dock from its panes when the dock is new, so the width
// goes in the way wxAUI itself restores one: through the dock_size entry of
// a perspective.
class DockGrip : public wxWindow {
 public:
  DockGrip(wxWindow* pane_window)
      : wxWindow(pane_window, wxID_ANY, wxDefaultPosition,
                 wxSize(DipOf(pane_window, 12), -1)),
        m_pane_window(pane_window) {
    SetMinSize(wxSize(FromDIP(12), -1));
    SetCursor(wxCursor(wxCURSOR_SIZEWE));
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &DockGrip::OnPaint, this);
    Bind(wxEVT_LEFT_DOWN, &DockGrip::OnDown, this);
    Bind(wxEVT_MOTION, &DockGrip::OnMotion, this);
    Bind(wxEVT_LEFT_UP, &DockGrip::OnUp, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST,
         [this](wxMouseCaptureLostEvent&) { m_dragging = false; });
  }

  void SetManager(wxAuiManager* aui) { m_aui = aui; }
  void SetColours(const wxColour& bg, const wxColour& ink) {
    m_bg = bg;
    m_ink = ink;
    Refresh();
  }

 private:
  void OnPaint(wxPaintEvent&) {
    wxPaintDC dc(this);
    const wxSize sz = GetClientSize();
    dc.SetBrush(wxBrush(m_bg));
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.DrawRectangle(0, 0, sz.x, sz.y);
    // Three dots, the usual sign of something to drag.
    dc.SetBrush(wxBrush(m_ink));
    const int d = std::max(2, FromDIP(3)), gap = FromDIP(6);
    for (int i = -1; i <= 1; ++i)
      dc.DrawRectangle((sz.x - d) / 2, sz.y / 2 + i * gap - d / 2, d, d);
  }

  void OnDown(wxMouseEvent& e) {
    if (!m_aui) return;
    m_dragging = true;
    m_start_x = ClientToScreen(e.GetPosition()).x;
    m_start_w = m_pane_window->GetSize().x;
    m_applied_w = m_start_w;
    if (!HasCapture()) CaptureMouse();
  }

  void OnMotion(wxMouseEvent& e) {
    if (!m_dragging || !e.LeftIsDown()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now - m_last_move < std::chrono::milliseconds(60))
      return;  // a relayout per pixel is too many
    m_last_move = now;
    Apply(ClientToScreen(e.GetPosition()).x);
  }

  void OnUp(wxMouseEvent& e) {
    if (!m_dragging) return;
    m_dragging = false;
    if (HasCapture()) ReleaseMouse();
    const int x = ClientToScreen(e.GetPosition()).x;
    Apply(x);
  }

  void Apply(int screen_x) {
    const int dx = screen_x - m_start_x;
    wxAuiPaneInfo& pane = m_aui->GetPane(m_pane_window);
    if (!pane.IsOk()) return;
    SetWidth(pane.dock_direction == wxAUI_DOCK_LEFT ? m_start_w + dx
                                                    : m_start_w - dx);
  }

  void SetWidth(int w) {
    if (!m_aui) return;
    wxAuiPaneInfo& pane = m_aui->GetPane(m_pane_window);
    if (!pane.IsOk() || !pane.IsDocked()) return;
    const wxWindow* frame = m_aui->GetManagedWindow();
    const int lo = std::max(FromDIP(120), pane.min_size.x);
    // Leave a chart: wxAUI gives the centre what the docks leave over, so
    // count the other docks on the left and right as well. Panes stacked in
    // one dock share its width, so each dock counts once, at its widest.
    std::map<std::tuple<int, int, int>, int> docks;
    const wxAuiPaneInfoArray& panes = m_aui->GetAllPanes();
    for (size_t n = 0; n < panes.GetCount(); ++n) {
      const wxAuiPaneInfo& p = panes.Item(n);
      if (!p.IsOk() || !p.IsShown() || !p.IsDocked() || !p.window) continue;
      if (p.dock_direction != wxAUI_DOCK_LEFT &&
          p.dock_direction != wxAUI_DOCK_RIGHT)
        continue;
      if (p.dock_direction == pane.dock_direction &&
          p.dock_layer == pane.dock_layer && p.dock_row == pane.dock_row)
        continue;  // our own dock
      int& width = docks[{p.dock_direction, p.dock_layer, p.dock_row}];
      width = std::max(width, p.window->GetSize().x);
    }
    int others = 0;
    for (const auto& dock : docks) others += dock.second;
    const int hi = frame->GetClientSize().x - others - FromDIP(160);
    w = std::max(lo, std::min(w, hi));
    if (std::abs(w - m_applied_w) < 2) return;

    const wxString key =
        wxString::Format("dock_size(%d,%d,%d)=", pane.dock_direction,
                         pane.dock_layer, pane.dock_row);
    wxString persp = m_aui->SavePerspective();
    const int at = persp.Find(key);
    if (at == wxNOT_FOUND) return;
    const size_t from = static_cast<size_t>(at) + key.length();
    const size_t to = persp.find('|', from);
    if (to == wxString::npos) return;
    long dock = 0;
    if (!persp.Mid(from, to - from).ToLong(&dock)) return;
    // The dock's width includes the pane's borders: move it by the change.
    dock += w - m_pane_window->GetSize().x;
    persp.replace(from, to - from, wxString::Format("%ld", dock));
    m_aui->LoadPerspective(persp, true);
    m_applied_w = w;
  }

  wxWindow* m_pane_window;
  wxAuiManager* m_aui = nullptr;
  wxColour m_bg = wxColour(90, 90, 96), m_ink = wxColour(230, 230, 235);
  bool m_dragging = false;
  int m_start_x = 0, m_start_w = 0, m_applied_w = 0;
  std::chrono::steady_clock::time_point m_last_move{};
};

}  // namespace

MayaraPpiWindow::MayaraPpiWindow(wxWindow* parent, MayaraClient* client,
                                 std::vector<int> radar_indices)
    : wxPanel(parent, wxID_ANY), m_idle_timer(this, kIdleTimerId) {
  SetMinSize(FromDIP(wxSize(480, 320)));
  if (radar_indices.empty()) radar_indices.push_back(0);
  m_client = client;
  m_title = WindowTitle(client, radar_indices);

  // The radar pictures live in m_grid; BuildGrid() arranges them by the
  // window's aspect (see DesiredCols).
  m_grid = new wxPanel(this, wxID_ANY);
  for (int ri : radar_indices)
    m_radars.push_back(new RadarDisplayPanel(m_grid, client, ri));
  m_chosen = m_radars.front();
  ArrangePictures();

  // One control panel, bound to the focused radar (the first by default). It
  // floats over the pictures (not in the sizer) so it can pop up next to
  // whichever picture's hamburger was clicked.
  // Child of m_grid, not of this: on MSW a window is only clipped against
  // overlapping SIBLINGS. As a sibling of m_grid the controls sit in a
  // different branch from the RadarDisplayPanels, so their repaint erased it
  // whatever the z-order. As a sibling of the pictures, Raise() + the
  // WS_CLIPSIBLINGS set below keeps them clipped out of the radar repaint.
  m_controls = new ControlsPanel(m_grid, client, radar_indices.front());
  m_controls->SetRadarList(radar_indices);
  m_controls->Hide();  // opened via a picture's hamburger button

#ifdef __WXMSW__
  // wxMSW never sets WS_CLIPSIBLINGS -- see wxWidgets src/msw/window.cpp: it
  // "officially doesn't support overlapping windows". This panel is designed to
  // float over the pictures, so without that style Windows lets each radar
  // repaint paint straight over it: the panel draws once, is erased, and only
  // the widgets that refresh themselves ever reappear (they flash). Add it by
  // hand, to the pictures (the windows doing the painting) and to the panel.
  auto clip_siblings = [](wxWindow* w) {
    if (!w || !w->GetHandle()) return;
    HWND h = static_cast<HWND>(w->GetHandle());
    ::SetWindowLong(h, GWL_STYLE,
                    ::GetWindowLong(h, GWL_STYLE) | WS_CLIPSIBLINGS);
  };
  for (RadarDisplayPanel* p : m_radars) clip_siblings(p);
  clip_siblings(m_controls);
#endif

  m_grip = new DockGrip(this);
  m_grip->Hide();  // only a docked pane has one
  auto* sizer = new wxBoxSizer(wxHORIZONTAL);
  sizer->Add(m_grid, 1, wxEXPAND);
  sizer->Add(m_grip, 0, wxEXPAND);
  SetSizer(sizer);

  ControlsPanel* controls = m_controls;
  // Open (or toggle) the controls next to picture `p`. In a multi-radar window
  // the picture is soloed while its menu is open.
  auto open = [this, controls](RadarDisplayPanel* p) {
    if (controls->IsShown() && controls->RadarIndex() == p->RadarIndex() &&
        controls->SingleControl().empty()) {
      HideControls();
      return;
    }
    controls->SetSingleControl("");
    controls->SetRadarIndex(p->RadarIndex());
    if (m_radars.size() > 1) SoloPicture(p);
    PositionControls(p);
    // The arrow keys work on the first slider straight away. Once the click
    // that opened the controls is over, as it may still move the focus.
    controls->CallAfter([controls]() { controls->FocusFirstSlider(); });
  };
  for (RadarDisplayPanel* p : m_radars) {
    p->SetMenuCallback([open, p]() { open(p); });
    // A gauge icon opens just that one control as a small top-right popup.
    p->SetControlCallback([this, controls, p](const std::string& id) {
      if (controls->IsShown() && controls->SingleControl() == id &&
          controls->RadarIndex() == p->RadarIndex()) {
        HideControls();
        return;
      }
      if (m_solo && m_show_all) BuildGrid();  // the popup doesn't solo it
      controls->SetRadarIndex(p->RadarIndex());
      controls->SetSingleControl(id);
      PositionControlsTopRight();
      controls->CallAfter([controls]() { controls->FocusFirstSlider(); });
    });
    // Clicking a picture re-homes the open controls next to it.
    p->SetFocusCallback([this, controls, p]() {
      if (controls->IsShown()) {
        controls->SetRadarIndex(p->RadarIndex());
        PositionControls(p);
      }
    });
  }
  controls->SetCloseCallback([this]() {
    HideControls();
    Layout();
  });
  // The selector at the top of the controls switches the picture as well.
  controls->SetRadarChosenCallback([this, controls](int ri) {
    RadarDisplayPanel* p = PanelFor(ri);
    if (!p) return;
    if (!m_show_all) {
      m_chosen = p;
      const std::string id = m_client ? m_client->RadarId(ri) : std::string();
      if (m_radar_set && !id.empty()) m_radar_set(id);
    }
    if (m_radars.size() > 1) SoloPicture(p);
    if (controls->IsShown() && controls->SingleControl().empty())
      PositionControls(p, /*allow_grow=*/false);
  });
  WireZoneEditing();
}

RadarDisplayPanel* MayaraPpiWindow::PanelFor(int radar_index) {
  for (RadarDisplayPanel* p : m_radars)
    if (p->RadarIndex() == radar_index) return p;
  return nullptr;
}

void MayaraPpiWindow::ArrangePictures() {
  if (m_radars.size() > 1 && !m_show_all && m_chosen)
    SoloPicture(m_chosen);
  else
    BuildGrid();
}

void MayaraPpiWindow::SetRadarChoiceHandlers(
    std::function<bool()> get_all, std::function<void(bool)> set_all,
    std::function<std::string()> get_radar,
    std::function<void(const std::string&)> set_radar) {
  m_all_set = std::move(set_all);
  m_radar_set = std::move(set_radar);
  if (m_radars.size() < 2) return;
  m_show_all = get_all && get_all();
  const std::string want = get_radar ? get_radar() : std::string();
  for (RadarDisplayPanel* p : m_radars)
    if (m_client && !want.empty() && m_client->RadarId(p->RadarIndex()) == want)
      m_chosen = p;
  if (m_controls) {
    m_controls->SetRadarIndex(m_chosen->RadarIndex());
    m_controls->SetAllRadarsControl(
        [this]() { return m_show_all; },
        [this](bool on) {
          m_show_all = on;
          // Leaving the grid keeps the radar the menu is on. Its id is saved
          // before the mode, so single mode is never stored with an old id.
          if (!on) {
            m_chosen = FocusedPanel();
            // While the client reconnects the roster is empty: keep the
            // saved choice rather than store an empty id.
            const std::string id =
                m_client && m_chosen ? m_client->RadarId(m_chosen->RadarIndex())
                                     : std::string();
            if (m_radar_set && !id.empty()) m_radar_set(id);
          }
          if (m_all_set) m_all_set(on);
          // The open menu keeps its picture soloed either way; the grid
          // comes back when it closes.
          if (!(m_controls && m_controls->IsShown())) ArrangePictures();
        });
  }
  if (!(m_controls && m_controls->IsShown())) ArrangePictures();
}

wxWindow* MayaraPpiWindow::HostWindow() {
  return m_frame ? static_cast<wxWindow*>(m_frame) : this;
}

void MayaraPpiWindow::ShowWindow(bool show) {
  if (m_frame) {
    m_frame->Show(show);
  } else if (m_aui) {
    m_aui->GetPane(this).Show(show);
    m_aui->Update();
  }
}

bool MayaraPpiWindow::IsWindowShown() {
  if (m_frame) return m_frame->IsShown();
  if (m_aui) return m_aui->GetPane(this).IsShown();
  return false;
}

void MayaraPpiWindow::SetFloatingHost(wxFrame* frame) {
  m_frame = frame;
  m_docked = false;
  // Full screen is a floating window's own: a docked pane is part of
  // OpenCPN's frame and follows OpenCPN's full screen instead. Not offered
  // on Android, where the floating window already fills OpenCPN's screen.
#ifndef __ANDROID__
  if (m_controls)
    m_controls->SetFullScreenControl([this]() { return IsUserFullScreen(); },
                                     [this](bool on) { SetUserFullScreen(on); });
#endif
  // Esc leaves it: with the window's border gone there is nothing else to
  // reach for while the menu is auto-hidden.
  frame->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
    if (e.GetKeyCode() == WXK_ESCAPE && IsUserFullScreen()) {
      SetUserFullScreen(false);
      return;
    }
    e.Skip();
  });
}

void MayaraPpiWindow::SetUserFullScreen(bool on) {
  if (on == IsUserFullScreen() || !m_frame) return;
  if (on) {
    // Already full screen with OpenCPN: drop that first so the geometry saved
    // to restore to is the window's own, not the tile it was given.
    LeaveFullScreen();
    EnterFullScreen(wxDisplay(DisplayIndex()).GetGeometry(), /*solo=*/true);
    m_fs_user = m_fs;
  } else {
    LeaveFullScreen();
  }
}

int MayaraPpiWindow::DisplayIndex() {
  const int d = wxDisplay::GetFromWindow(
      m_frame ? static_cast<wxWindow*>(m_frame) : this);
  return d == wxNOT_FOUND ? 0 : d;
}

// While full screen these speak for the geometry it will return to, so that
// persistence and auto layout neither save nor disturb the full-screen rect.
wxRect MayaraPpiWindow::WindowRect() {
  if (m_fs) return m_fs_saved;
  return m_frame ? m_frame->GetScreenRect() : GetScreenRect();
}

void MayaraPpiWindow::SetWindowRect(const wxRect& r) {
  if (m_fs)
    m_fs_saved = r;
  else if (m_frame)
    m_frame->SetSize(r);
}

void MayaraPpiWindow::EnterFullScreen(const wxRect& target, bool solo) {
  if (m_docked || !m_frame || m_fs) return;
  m_fs = true;
  m_fs_solo = solo;
  m_fs_saved = m_frame->GetScreenRect();
  if (solo) {
    m_frame->ShowFullScreen(true, wxFULLSCREEN_ALL);
  } else {
    m_fs_style = m_frame->GetWindowStyleFlag();
    m_frame->SetWindowStyleFlag(wxBORDER_NONE);
    m_frame->SetSize(target);
    m_frame->Raise();
  }
}

void MayaraPpiWindow::LeaveFullScreen() {
  if (!m_fs || !m_frame) return;
  m_fs = false;
  m_fs_user = false;
  if (m_fs_solo) {
    m_frame->ShowFullScreen(false);
  } else {
    m_frame->SetWindowStyleFlag(m_fs_style);
  }
  m_frame->SetSize(m_fs_saved);
}

void MayaraPpiWindow::SetDockedHost(wxAuiManager* aui) {
  m_aui = aui;
  m_docked = true;
  static_cast<DockGrip*>(m_grip)->SetManager(aui);
}

void MayaraPpiWindow::UpdateGrip() {
  int dir = 0;
  if (m_aui) {
    const wxAuiPaneInfo& pane = m_aui->GetPane(this);
    if (pane.IsOk() && pane.IsDocked() &&
        (pane.dock_direction == wxAUI_DOCK_LEFT ||
         pane.dock_direction == wxAUI_DOCK_RIGHT))
      dir = pane.dock_direction;
  }
  if (dir == m_grip_dir) return;
  m_grip_dir = dir;
  wxSizer* sizer = GetSizer();
  sizer->Detach(m_grip);
  if (dir == wxAUI_DOCK_RIGHT)
    sizer->Insert(0, m_grip, 0, wxEXPAND);  // the chart is to the left
  else
    sizer->Add(m_grip, 0, wxEXPAND);
  m_grip->Show(dir != 0);
  Layout();
}

void MayaraPpiWindow::ApplyTheme(const MayaraTheme& theme) {
  SetBackgroundColour(theme.panel_bg);
  static_cast<DockGrip*>(m_grip)->SetColours(theme.lozenge_border, theme.text);
  for (RadarDisplayPanel* p : m_radars) p->ApplyTheme(theme);
  if (m_controls) m_controls->ApplyTheme(theme);
  Refresh();
}

void MayaraPpiWindow::SetOverlayControl(std::function<bool()> get,
                                        std::function<void(bool)> set) {
  if (!m_controls) return;
  m_controls->SetViewControls(
      std::move(get), std::move(set),
      [this]() { return m_pictures_shown; },
      [this](bool show) {
        ShowPictures(show);
        if (show) {
          Layout();
          if (m_frame) {
            const int h = m_frame->GetSize().y;
            m_frame->SetSize(wxSize(std::max(m_frame->GetSize().x, 820), h));
          }
        } else if (m_controls) {
          // Show only the menu: dock the floating controls to fill a narrow
          // window (floating only; a docked pane keeps its size).
          const int ctrl_w = ControlsWidth();
          if (m_frame) m_frame->SetClientSize(ctrl_w, m_frame->GetClientSize().y);
          m_controls->SetSize(0, 0, ctrl_w, GetClientSize().y);
          m_controls->Show(true);
          m_controls->Raise();
        }
      });
}

void MayaraPpiWindow::SetSettingsControl(std::function<void()> open) {
  if (m_controls) m_controls->SetSettingsCallback(std::move(open));
}

void MayaraPpiWindow::SetAutoLayoutControl(std::function<void()> cb) {
  if (m_controls) m_controls->SetAutoLayoutCallback(std::move(cb));
}

void MayaraPpiWindow::SetDockControl(std::function<bool()> get,
                                     std::function<void(bool)> set) {
  if (m_controls) m_controls->SetDockControl(std::move(get), std::move(set));
}

void MayaraPpiWindow::SetPerfLog(std::function<void(const wxString&)> cb) {
  for (RadarDisplayPanel* p : m_radars) p->SetPerfLog(cb);
}

void MayaraPpiWindow::SetHeadingProvider(std::function<bool(int, double&)> cb) {
  for (RadarDisplayPanel* p : m_radars) p->SetHeadingProvider(cb);
}

void MayaraPpiWindow::SetNavProvider(std::function<NavState()> provider) {
  for (RadarDisplayPanel* p : m_radars) p->SetNavProvider(provider);
}

void MayaraPpiWindow::SetChartCursorProvider(
    std::function<ChartCursor(int)> provider) {
  for (RadarDisplayPanel* p : m_radars) p->SetChartCursorProvider(provider);
}

void MayaraPpiWindow::SetAlarmSoundControl(std::function<bool()> get,
                                          std::function<void()> toggle) {
  for (RadarDisplayPanel* p : m_radars) p->SetAlarmSoundControl(get, toggle);
}

RadarDisplayPanel* MayaraPpiWindow::FocusedPanel() {
  const int ri = m_controls ? m_controls->RadarIndex()
                            : (m_radars.empty() ? 0 : m_radars[0]->RadarIndex());
  for (RadarDisplayPanel* p : m_radars)
    if (p->RadarIndex() == ri) return p;
  return m_radars.empty() ? nullptr : m_radars[0];
}

// Width the controls need: the content, plus room for the native vertical
// scrollbar. GetEffectiveMinSize() describes the content only and the bar sits
// outside the client area, so without the allowance the controls are laid out
// wider than their client and their right edge ends up under the bar.
int MayaraPpiWindow::ControlsWidth() const {
  if (!m_controls) return 0;
  int w = std::max(320, m_controls->GetEffectiveMinSize().x);
#ifdef __WXMSW__
  w += wxSystemSettings::GetMetric(wxSYS_VSCROLL_X, m_controls);
#endif
  return w;
}

void MayaraPpiWindow::PositionControls(RadarDisplayPanel* focused,
                                       bool allow_grow) {
  if (!m_controls || !focused) return;
  const int ctrl_w = ControlsWidth();
  const int kMinPicture = 240;  // keep at least this much picture beside it
  // Right edge of the focused picture, in this panel's client coordinates.
  wxPoint tr = focused->GetScreenPosition();
  tr.x += focused->GetSize().x;
  int x = ScreenToClient(tr).x;
  wxSize cs = GetClientSize();
  if (x + ctrl_w > cs.x) {
    // No room to the right of the picture: dock the controls at the right edge
    // (overlaying the picture). Only widen the window if that would leave too
    // little picture -- so repeatedly opening the menu doesn't keep growing it.
    x = cs.x - ctrl_w;
    if (allow_grow && !m_docked && !m_fs && x < kMinPicture) {
      if (!m_grew) {  // remember the size so we can restore it on close
        m_pre_grow = WindowRect();
        m_grew = true;
      }
      GrowForControls(kMinPicture - x);
      cs = GetClientSize();
      x = cs.x - ctrl_w;
    }
    x = std::max(0, x);
  }
  m_controls->SetSize(x, 0, ctrl_w, cs.y);
  m_controls->Show(true);
  m_controls->Raise();
  // Re-centre the picture in the space the menu doesn't cover.
  for (RadarDisplayPanel* q : m_radars)
    q->SetObscuredRight(q == focused ? cs.x - x : 0);
}

void MayaraPpiWindow::HideControls() {
  // A hidden slider that kept the keyboard would go on changing its control
  // unseen: the keys go back to the picture instead.
  bool had_keys = false;
  for (wxWindow* w = wxWindow::FindFocus(); w && m_controls; w = w->GetParent())
    if (w == m_controls) had_keys = true;
  if (m_controls) m_controls->Hide();
  if (had_keys)
    if (RadarDisplayPanel* p = FocusedPanel()) p->TakeKeys();
  for (RadarDisplayPanel* p : m_radars) p->SetObscuredRight(0);
  if (m_solo) ArrangePictures();
  if (m_grew) {  // undo any widening the menu caused
    SetWindowRect(m_pre_grow);
    m_grew = false;
  }
}

int MayaraPpiWindow::DesiredCols() const {
  const int n = static_cast<int>(m_radars.size());
  if (n <= 1) return 1;
  const wxSize cs = GetClientSize();
  if (cs.y > cs.x) return 1;  // narrow window: stack top-to-bottom
  return std::max(1, static_cast<int>(std::ceil(std::sqrt((double)n))));
}

void MayaraPpiWindow::BuildGrid() {
  m_solo = false;
  m_solo_panel = nullptr;
  for (RadarDisplayPanel* p : m_radars) p->Show(m_pictures_shown);
  const int n = static_cast<int>(m_radars.size());
  m_grid_cols = DesiredCols();
  const int rows = (n + m_grid_cols - 1) / m_grid_cols;
  auto* g = new wxGridSizer(rows, m_grid_cols, 2, 2);
  for (RadarDisplayPanel* p : m_radars) g->Add(p, 1, wxEXPAND);
  m_grid->SetSizer(g);  // deletes the previous sizer
  m_grid->Layout();
}

void MayaraPpiWindow::SoloPicture(RadarDisplayPanel* only) {
  m_solo = true;
  m_solo_panel = only;
  m_grid_cols = -1;
  for (RadarDisplayPanel* p : m_radars) p->Show(m_pictures_shown && p == only);
  auto* s = new wxBoxSizer(wxHORIZONTAL);
  s->Add(only, 1, wxEXPAND);
  m_grid->SetSizer(s);  // deletes the previous sizer
  m_grid->Layout();
}

// Hide the pictures rather than m_grid: m_controls is a child of m_grid (so it
// is clipped out of the pictures' repaint -- see the constructor), and hiding
// the container would take the panel with it, leaving nothing on screen to
// switch the pictures back on with.
void MayaraPpiWindow::ShowPictures(bool show) {
  m_pictures_shown = show;
  for (RadarDisplayPanel* p : m_radars)
    p->Show(show && (!m_solo || p == m_solo_panel));
  if (m_grid) m_grid->Layout();
}

void MayaraPpiWindow::PositionControlsTopRight() {
  if (!m_controls) return;
  const int h = 120, barW = 52;  // clear of the icon bar
  int w = 300;
#ifdef __WXMSW__
  // As in ControlsWidth(): the native bar is outside the client area, so a
  // fixed total width leaves the content short and clips its right edge.
  w += wxSystemSettings::GetMetric(wxSYS_VSCROLL_X, m_controls);
#endif
  const wxSize cs = GetClientSize();
  const int x = std::max(6, cs.x - barW - w);
  m_controls->SetSize(x, 6, w, std::min(h, cs.y - 12));
  m_controls->Show(true);
  m_controls->Raise();
}

void MayaraPpiWindow::OnSize(wxSizeEvent& event) {
  event.Skip();
  // Docking, undocking or moving to another side all resize the pane.
  if (m_docked) CallAfter([this]() { UpdateGrip(); });
  // Re-flow the (non-soloed) grid when the window's aspect flips.
  if (!m_solo && m_radars.size() > 1 && DesiredCols() != m_grid_cols)
    BuildGrid();
  if (m_controls && m_controls->IsShown()) {
    if (!m_controls->SingleControl().empty())
      PositionControlsTopRight();
    else
      PositionControls(FocusedPanel(), /*allow_grow=*/false);
  }
}

void MayaraPpiWindow::SetOrientationHandlers(
    std::function<int(const std::string&)> get_mode,
    std::function<void(const std::string&, int)> set_mode) {
  m_orient_get = std::move(get_mode);
  m_orient_set = std::move(set_mode);
  // Initialise each picture from its radar's persisted orientation.
  for (RadarDisplayPanel* p : m_radars) {
    const std::string id = m_client ? m_client->RadarId(p->RadarIndex()) : "";
    p->SetOrientation(m_orient_get ? m_orient_get(id) : 0);
  }
  // The lozenge on each picture cycles that picture's own orientation, so the
  // setting is stored against its radar rather than the focused one.
  for (RadarDisplayPanel* p : m_radars) {
    RadarDisplayPanel* panel = p;
    panel->SetOrientationChangedCallback([this, panel](int mode) {
      const std::string id =
          m_client ? m_client->RadarId(panel->RadarIndex()) : "";
      if (m_orient_set) m_orient_set(id, mode);
      if (m_controls) m_controls->SyncNow();
      panel->Refresh(false);
    });
  }
  // Drive the View toggle from/into the focused radar's picture.
  if (m_controls)
    m_controls->SetOrientationControl(
        [this]() {
          RadarDisplayPanel* p = FocusedPanel();
          return p ? p->Orientation() : 0;
        },
        [this](int o) {
          RadarDisplayPanel* p = FocusedPanel();
          if (!p) return;
          p->SetOrientation(o);
          const std::string id =
              m_client ? m_client->RadarId(p->RadarIndex()) : "";
          if (m_orient_set) m_orient_set(id, o);
        });
}

void MayaraPpiWindow::SetThresholdHandlers(
    std::function<int(const std::string&)> get_level,
    std::function<void(const std::string&, int)> set_level) {
  m_thresh_get = std::move(get_level);
  m_thresh_set = std::move(set_level);
  // Initialise each picture from its radar's persisted threshold.
  for (RadarDisplayPanel* p : m_radars) {
    const std::string id = m_client ? m_client->RadarId(p->RadarIndex()) : "";
    p->SetThreshold(m_thresh_get ? m_thresh_get(id) : 0);
  }
  // The lozenge on each picture cycles that picture's own orientation, so the
  // setting is stored against its radar rather than the focused one.
  for (RadarDisplayPanel* p : m_radars) {
    RadarDisplayPanel* panel = p;
    panel->SetOrientationChangedCallback([this, panel](int mode) {
      const std::string id =
          m_client ? m_client->RadarId(panel->RadarIndex()) : "";
      if (m_orient_set) m_orient_set(id, mode);
      if (m_controls) m_controls->SyncNow();
      panel->Refresh(false);
    });
  }
  // Drive the View toggle from/into the focused radar's picture.
  if (m_controls)
    m_controls->SetThresholdControl(
        [this]() {
          RadarDisplayPanel* p = FocusedPanel();
          return p ? p->Threshold() : 0;
        },
        [this](int level) {
          RadarDisplayPanel* p = FocusedPanel();
          if (!p) return;
          p->SetThreshold(level);
          const std::string id =
              m_client ? m_client->RadarId(p->RadarIndex()) : "";
          if (m_thresh_set) m_thresh_set(id, level);
        });
}

void MayaraPpiWindow::SetRangeAutoHandlers(
    std::function<bool(int)> get_relevant,
    std::function<bool(const std::string&)> get,
    std::function<void(const std::string&, bool)> set) {
  m_range_auto_relevant = std::move(get_relevant);
  m_range_auto_get = std::move(get);
  m_range_auto_set = std::move(set);
  // No per-picture lozenge for this one -- just the focused radar's Auto
  // button, next to Range in the controls.
  if (m_controls)
    m_controls->SetRangeAutoControl(
        [this]() {
          RadarDisplayPanel* p = FocusedPanel();
          return p && m_range_auto_relevant &&
                 m_range_auto_relevant(p->RadarIndex());
        },
        [this]() {
          RadarDisplayPanel* p = FocusedPanel();
          if (!p || !m_client || !m_range_auto_get) return false;
          return m_range_auto_get(m_client->RadarId(p->RadarIndex()));
        },
        [this](bool on) {
          RadarDisplayPanel* p = FocusedPanel();
          if (!p || !m_client || !m_range_auto_set) return;
          m_range_auto_set(m_client->RadarId(p->RadarIndex()), on);
        });
}

void MayaraPpiWindow::SetPrefsHandlers(std::function<PpiPrefs()> get,
                                       std::function<void(const PpiPrefs&)> set) {
  m_prefs_get = std::move(get);
  // Re-apply on every change so a new refresh rate takes effect at once.
  m_prefs_set = [this, set](const PpiPrefs& p) {
    if (set) set(p);
    ApplyPrefs();
  };
  if (m_controls) m_controls->SetPrefsControl(m_prefs_get, m_prefs_set);
  ApplyPrefs();
}

// One ZoneEdit, handed to the controls and to every picture. A drag on the
// picture and a keystroke in the panel both land here, and only a commit
// reaches the radar.
// Enter on a picture saves the zone being edited. The controls' Save does it
// when they show that zone; when they show something else, a single control
// for instance, the draft is sent from here, with the zone left on or off as
// the radar has it.
bool MayaraPpiWindow::SaveZoneEdit(
    const std::function<void(const ZoneEdit&, bool)>& set) {
  if (m_controls && m_controls->SaveZoneEdit()) return true;
  ZoneEdit z = m_zone_edit;
  if (!z.active || !m_client) return false;
  RadarControls* controls = m_client->ControlsAt(z.radar_index);
  if (!controls) return false;
  KeepZoneDepth(z.start_m, z.end_m, ZoneMaxDistance(controls, z.id),
                /*moved_inner=*/false);
  ControlValue v = controls->Value(z.id);
  const bool enabled = v.has_enabled ? v.enabled : true;
  char buf[256];
  std::snprintf(buf, sizeof(buf),
                "{\"value\":%s,\"endValue\":%s,\"startDistance\":%s,"
                "\"endDistance\":%s,\"enabled\":%s}",
                JsonNum(z.start_rad).c_str(), JsonNum(z.end_rad).c_str(),
                JsonNum(z.start_m).c_str(), JsonNum(z.end_m).c_str(),
                enabled ? "true" : "false");
  m_client->SetControlAt(z.radar_index, z.id, buf);
  // Shown as sent until the radar says otherwise, as the controls' Save does
  v.value = z.start_rad;
  v.endValue = z.end_rad;
  v.startDistance = z.start_m;
  v.endDistance = z.end_m;
  v.has_enabled = true;
  v.enabled = enabled;
  controls->SetValue(z.id, v);
  set(ZoneEdit(), /*commit=*/false);  // the edit is over
  return true;
}

void MayaraPpiWindow::WireZoneEditing() {
  auto get = [this]() { return m_zone_edit; };
  auto set = [this](const ZoneEdit& z, bool commit) {
    // An edit that starts gives its picture the keys, for the arrow keys to
    // move the zone
    const bool started = z.active && !m_zone_edit.active;
    m_zone_edit = z;
    if (started)
      if (RadarDisplayPanel* p = PanelFor(z.radar_index)) p->TakeKeys();
    if (commit && z.active && m_client) {
      char buf[256];
      std::snprintf(buf, sizeof(buf),
                    "{\"value\":%s,\"endValue\":%s,\"startDistance\":%s,"
                    "\"endDistance\":%s,\"enabled\":true}",
                    JsonNum(z.start_rad).c_str(), JsonNum(z.end_rad).c_str(),
                    JsonNum(z.start_m).c_str(), JsonNum(z.end_m).c_str());
      m_client->SetControlAt(z.radar_index, z.id, buf);
    }
    for (RadarDisplayPanel* p : m_radars) p->Refresh(false);
    // Immediately, not at the next 400 ms tick: a handle being dragged should
    // move the numbers with it, not a beat later.
    if (m_controls) m_controls->SyncNow();
  };
  for (RadarDisplayPanel* p : m_radars) {
    p->SetZoneEditHandlers(get, set);
    p->SetZoneSaveCallback([this, set]() { return SaveZoneEdit(set); });
  }
  if (m_controls) m_controls->SetZoneEditHandlers(get, set);

  // VRM/EBL markers belong to the picture showing them, so the panel reads and
  // writes whichever picture its controls are currently bound to.
  if (m_controls) {
    m_controls->SetVrmEblHandlers(
        [this](int i) {
          RadarDisplayPanel* p = FocusedPanel();
          return p ? p->Marker(i) : VrmEbl();
        },
        [this](int i, const VrmEbl& m) {
          if (RadarDisplayPanel* p = FocusedPanel()) p->SetMarker(i, m);
        });
    // Same picture, so a marker's bearing reads the same in both places.
    m_controls->SetBearingRefProvider([this]() {
      RadarDisplayPanel* p = FocusedPanel();
      return p ? p->BearingReference() : BearingRef();
    });
  }
  // Placing or clearing a marker changes nothing the radar reports, so tell
  // the panel directly; its own updaters would never fire for this.
  for (RadarDisplayPanel* p : m_radars)
    p->SetMarkerChangedCallback([this]() {
      if (m_controls) m_controls->SyncNow();
    });
}


void MayaraPpiWindow::ApplyPrefs() {
  if (!m_prefs_get) return;
  const PpiPrefs p = m_prefs_get();
  for (RadarDisplayPanel* r : m_radars) r->SetPrefs(p);
  m_idle_secs = 0;
  if (p.menu_autohide > 0) {
    if (!m_idle_timer.IsRunning()) m_idle_timer.Start(1000);
  } else {
    m_idle_timer.Stop();
  }
}

// Auto-hide the controls once the pointer has been away from them for the
// chosen time. "Away from" rather than "no clicks in": the panel's own widgets
// swallow their events, and a menu left open under the cursor is being read,
// not forgotten.
void MayaraPpiWindow::OnIdleTimer(wxTimerEvent&) {
  if (!m_prefs_get || !m_controls || !m_controls->IsShown()) {
    m_idle_secs = 0;
    return;
  }
  const int mode = m_prefs_get().menu_autohide;
  if (mode <= 0) return;
  const int limit = mode == 1 ? 10 : 30;
  const wxPoint mouse = wxGetMousePosition();
  if (m_controls->GetScreenRect().Contains(mouse)) {
    m_idle_secs = 0;
    return;
  }
  if (++m_idle_secs >= limit) {
    m_idle_secs = 0;
    HideControls();
    Layout();
  }
}

void MayaraPpiWindow::GrowForControls(int extra) {
  if (m_docked || !m_frame) return;  // can't grow a docked pane
  const wxSize cs = m_frame->GetClientSize();
  m_frame->SetClientSize(cs.x + extra, cs.y);
  // Keep the (now wider) window within the display it is on.
  int disp = wxDisplay::GetFromWindow(m_frame);
  if (disp == wxNOT_FOUND) disp = 0;
  const wxRect area = wxDisplay(static_cast<unsigned>(disp)).GetClientArea();
  const wxRect r = m_frame->GetScreenRect();
  int x = r.x, y = r.y;
  if (r.GetRight() > area.GetRight())
    x = std::max(area.x, area.GetRight() - r.width);
  if (r.GetBottom() > area.GetBottom())
    y = std::max(area.y, area.GetBottom() - r.height);
  if (x != r.x || y != r.y) m_frame->Move(x, y);
}
