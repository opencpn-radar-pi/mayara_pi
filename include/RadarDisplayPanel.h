/******************************************************************************
 * mayara_pi - the radar-image panel (CPU-rendered PPI) inside the radar window.
 *
 * Draws the radar image, the power/range lozenges (like the web GUI), and hosts
 * the hamburger button that toggles the control panel.
 *****************************************************************************/
#ifndef MAYARA_RADAR_DISPLAY_PANEL_H_
#define MAYARA_RADAR_DISPLAY_PANEL_H_

#include <cstdint>
#include <functional>
#include <string>

#include <wx/wx.h>
#include <wx/timer.h>

#include "KeyboardCursor.h"
#include "MayaraTheme.h"
#include "NavState.h"
#include "Raster.h"

class MayaraClient;

enum PpiOrientation { kHeadUp = 0, kNorthUp = 1, kCourseUp = 2 };

// Which extra layers to paint over the radar picture.
struct PpiLayers {
  bool range_rings = true;
  bool compass = true;  // degree ring with bearing ticks/labels
  bool heading_line = true;
  bool cog_line = true;
  bool north_marker = true;
  bool ais = true;
  bool arpa = true;         // server-tracked radar targets
  bool guard_zones = true;  // server guard zones (guardZone1/2)
  bool extreme_range = true;  // ring at the outer edge of the spoke data
};

// A guard zone being edited on the picture. The controls panel and the picture
// share one of these, so dragging a handle and typing in a field are the same
// edit seen from two places. Values are the zone's own: bow-relative radians
// and metres. Nothing is sent to the radar until the edit is committed.
struct ZoneEdit {
  bool active = false;
  int radar_index = -1;
  std::string id;  // "guardZone1" / "guardZone2"
  double start_rad = 0, end_rad = 0;
  double start_m = 0, end_m = 0;
};

// One VRM/EBL marker: a bearing line and a range ring that cross at the point
// being measured. Bow-relative radians and metres, like a guard zone -- but
// these live only in the plugin; the radar knows nothing about them.
struct VrmEbl {
  bool enabled = false;
  double bearing_rad = 0;
  double distance_m = 0;
};
const int kVrmEblCount = 2;

// What a bearing is being read against, so that everything printing one
// agrees. Two readouts of the same marker disagreeing by the heading, with
// neither of them labelled, is worse than either convention on its own.
struct BearingRef {
  double heading_deg = 0;    // own-ship heading, true
  bool has_heading = false;  // no heading, no true bearing to be had
  int orientation = kHeadUp;
};

// A bearing in (-180, 180] -- signed, so "40 degrees off the port bow" reads
// as -40 rather than as 320.
double SignedRelative(double deg);

// A bearing, formatted the way radar_pi formats every angle it prints (see
// RadarInfo::FormatAngle): the T/R suffix is never optional, head-up reads
// relative and signed, and every other orientation reads true. Without a
// heading there is no true bearing to be had, so it stays relative whatever
// the orientation asks for.
wxString FormatBearing(double relative_deg, const BearingRef& ref);

// Display preferences that are the operator's, not the radar's, so they are
// held by the plugin and pushed down rather than read from the control schema.
struct PpiPrefs {
  int refresh_hz = 5;       // PPI repaint rate, 1..15
  bool reverse_zoom = false;  // invert the wheel's zoom direction
  int menu_autohide = 0;    // 0 = never, 1 = 10 s, 2 = 30 s
  int overlay_alpha = 100;  // chart-overlay opacity, 25/50/75/100 %
  bool overlay_zones = true;  // draw guard zones on the chart too
  bool nest_range = false;    // nest the short radar at a quarter of the long
  bool lock_pan = false;      // dragging does not move the picture
};

// Everything the picture and the layers over it are placed by. Computed once
// per use so the paint path, the hit tests and the layer drawing cannot
// disagree about where the sweep origin is -- which they would, now that the
// origin can be dragged away from the window centre.
struct PpiGeometry {
  wxPoint center;         // sweep origin on screen, pan offset included
  wxPoint offset;         // pan away from the window centre (committed + drag)
  double radius = 0;      // pixels the reported range maps to, at 1x zoom
  double report_m = 0;    // reported (range control) range, metres
  double spoke_m = 0;     // range of the last spoke pixel, metres; >= report_m
  bool metric = false;    // reported range unit
  double zoom = 1.0;      // free display zoom
  double up_bearing = 0;  // true bearing shown at screen-up
  double raster_rot = 0;  // clockwise rotation applied to the picture
  double heading = 0;
  bool has_heading = false;
  bool valid = false;  // usable for placing anything geographic
};

// What the cached picture was rendered for. Anything here changing means the
// bitmap has to be built again; nothing here changing means it does not.
struct PpiCacheKey {
  uint64_t generation = ~0ull;
  int w = 0, h = 0;
  double zoom = 0, rot = 0, off_x = 0, off_y = 0;
  float intensity = 0;
  int threshold = -1;
  // The translucent shapes blended into the picture (zones, their handles,
  // VRM/EBL), so moving one redraws it.
  raster::Ops shapes;
  bool operator==(const PpiCacheKey& o) const {
    return generation == o.generation && w == o.w && h == o.h &&
           zoom == o.zoom && rot == o.rot && off_x == o.off_x &&
           off_y == o.off_y && intensity == o.intensity &&
           threshold == o.threshold && shapes == o.shapes;
  }
};

class RadarDisplayPanel : public wxPanel {
 public:
  RadarDisplayPanel(wxWindow* parent, MayaraClient* client, int radar_index = 0);

  void SetMenuCallback(std::function<void()> cb) { m_on_menu = std::move(cb); }
  // Where the rendering cost goes, for deciding whether the CPU rasteriser
  // needs help. Set only when the operator asked for verbose logging.
  void SetPerfLog(std::function<void(const wxString&)> cb) {
    m_perf_log = std::move(cb);
  }

  // Where the heading comes from, decided by the plugin rather than here, so
  // the Diagnostics settings (source, fixed value, timeout) mean the same
  // thing on the picture as on the chart. Falls back to the panel's own
  // OpenCPN-then-radar order when unset.
  void SetHeadingProvider(std::function<bool(int, double&)> cb) {
    m_heading_provider = std::move(cb);
  }
  void SetOrientationChangedCallback(std::function<void(int)> cb) {
    m_on_orientation = std::move(cb);
  }
  // The guard-zone alarm sound lozenge: a plugin-wide setting, not a
  // per-radar one, so it is a getter + toggle rather than local state.
  void SetAlarmSoundControl(std::function<bool()> get,
                            std::function<void()> toggle) {
    m_alarm_sound_get = std::move(get);
    m_alarm_sound_toggle = std::move(toggle);
  }
  // Open a single control (gauge icons): the callback gets the control id.
  void SetControlCallback(std::function<void(const std::string&)> cb) {
    m_on_control = std::move(cb);
  }
  // Fired when the picture (not a lozenge) is clicked; the window uses it to
  // focus this radar's controls.
  void SetFocusCallback(std::function<void()> cb) {
    m_on_focus = std::move(cb);
  }
  void SetRadarIndex(int index) { m_index = index; }
  int RadarIndex() const { return m_index; }
  void SetNavProvider(std::function<NavState()> p) { m_nav = std::move(p); }
  // The chart pointer and the chart's click marker, polar from this radar.
  // Asked for on every paint; the plugin owns the geography.
  void SetChartCursorProvider(std::function<ChartCursor(int)> p) {
    m_chart_cursor = std::move(p);
  }
  void SetLayers(const PpiLayers& l) { m_layers = l; Refresh(false); }
  const PpiLayers& Layers() const { return m_layers; }
  void SetOrientation(int o) { m_orientation = o; Refresh(false); }
  int Orientation() const { return m_orientation; }
  // Display echo threshold (0 all, 1 hide weak, 2 only strong). Applied to the
  // shared radar state so the disc re-maps.
  void SetThreshold(int level);
  int Threshold() const { return m_threshold; }
  // Repaint rate and wheel direction; the rest of PpiPrefs is the window's.
  void SetPrefs(const PpiPrefs& p);
  // How a bearing should be read on this panel right now, for anything
  // outside it that has to print one (the controls panel's VRM/EBL rows).
  BearingRef BearingReference() const;
  // The two VRM/EBL markers, for the controls panel to show and switch off.
  const VrmEbl& Marker(int i) const { return m_vrmebl[i]; }
  void SetMarker(int i, const VrmEbl& m) {
    m_vrmebl[i] = m;
    NotifyMarkers();
  }
  // Called whenever a marker changes, so the panel showing them can re-read.
  void SetMarkerChangedCallback(std::function<void()> cb) {
    m_on_markers = std::move(cb);
  }

  // Share the live guard-zone edit. `set` is called with commit=false while a
  // handle is being dragged (preview only) and commit=true on release.
  // Saves the guard zone being edited, for Enter on the picture; false when
  // nothing was saved.
  void SetZoneSaveCallback(std::function<bool()> cb) {
    m_zone_save = std::move(cb);
  }
  // Gives the picture the keys, as a click on it does: for when the
  // controls close or a guard zone edit starts.
  void TakeKeys();
  void SetZoneEditHandlers(
      std::function<ZoneEdit()> get,
      std::function<void(const ZoneEdit&, bool commit)> set) {
    m_zone_get = std::move(get);
    m_zone_set = std::move(set);
  }
  // Pixels obscured on the right by the open menu, so the picture re-centres in
  // the remaining space.
  void SetObscuredRight(int px) {
    if (px != m_obscured_right) {
      m_obscured_right = px;
      Refresh(false);
    }
  }
  void ApplyTheme(const MayaraTheme& theme);

  // Recentre the picture and reset the free zoom ("look around" -> centred).
  void CenterView();
  bool IsOffCenter() const;

 private:
  void OnPaint(wxPaintEvent& event);
  void OnTimer(wxTimerEvent& event);
  void OnSize(wxSizeEvent& event);
  void OnLeftDown(wxMouseEvent& event);
  void OnLeftUp(wxMouseEvent& event);      // click actions land here, not on
                                           // down, so a drag is not a click
  void OnMotion(wxMouseEvent& event);      // drag to pan + cursor readout
  void OnLeave(wxMouseEvent& event);       // drop the cursor readout
  void OnLeftDClick(wxMouseEvent& event);  // acquire an ARPA target
  void OnMouseWheel(wxMouseEvent& event);  // free PPI display zoom
  void ZoomDisplay(bool in);               // one wheel notch, or I / O

  // Keyboard (#178). The picture takes keys only after a click on it, and
  // gives them up as soon as anything else in OpenCPN gets the focus, such
  // as the chart: OpenCPN uses many of the same keys for the chart.
  void OnKeyDown(wxKeyEvent& event);  // keys that have no character
  void OnChar(wxKeyEvent& event);     // keys that do: + - ? M I O Space
  void OnKeyUp(wxKeyEvent& event);
  void OnKillFocus(wxFocusEvent& event);
  void OnKeyTimer(wxTimerEvent& event);  // moves while an arrow is held
  void ReleaseKeys();
  CursorShip Ship(const PpiGeometry& g) const;
  // Where the keyboard cursor is: screen point, true (or, without a heading,
  // relative) bearing and distance. False while it is hidden.
  bool KeyCursorAt(const PpiGeometry& g, double& x, double& y, double& brg,
                   double& dist);
  void KeyMove(double dx, double dy);  // the cursor, or the marker adjusted
  void KeyPan(double dx, double dy);   // Shift + arrows
  void NudgeMarker(const PpiGeometry& g, double dx, double dy);
  // The guard zone being edited in this picture, if any
  bool EditedZone(ZoneEdit& z) const;
  // Moves the corner of the edited zone the arrow keys have: the start
  // corner is the start side at the inner edge, the end corner the end side
  // at the outer edge.
  void NudgeZone(ZoneEdit z, double dx, double dy);
  double ZoneMaxDistance(const std::string& id) const;
  void KeySelect();      // Enter, Space
  void KeyDrop();        // Delete, Backspace
  void KeyNextMarker();  // M
  bool KeyEscape();      // false when Escape had nothing to do here
  // A short message after the cursor's readout, such as "Acquiring a target".
  void NoteAtCursor(const wxString& note);
  // The target nearest the keyboard cursor, within reach; 0 for none.
  uint64_t TargetAtKeyCursor(const PpiGeometry& g);
  void DrawKeyCursor(wxDC& dc, const PpiGeometry& g, bool chip);
  void DrawKeyHelp(wxDC& dc);
  // Act on a click that was not a drag, at `p`.
  void HandleClick(const wxPoint& p);
  bool OnUiElement(const wxPoint& p) const;  // any button drawn over the picture
  // The current picture placement; see PpiGeometry.
  PpiGeometry Geometry() const;
  // Convert a click in the picture to a true bearing (deg) and distance (m)
  // from the radar. False if outside the picture or the range is unknown.
  bool PointToPolar(const wxPoint& p, double& bearing_deg,
                    double& distance_m) const;
  void DrawLozenges(wxDC& dc, const wxSize& sz);
  void DrawIconBar(wxDC& dc, const wxSize& sz);  // vertical hand-drawn toolbar
  // Paint the extra layers over the picture.
  void DrawLayers(wxDC& dc, const PpiGeometry& g);
  // The translucent, smooth-edged shapes that go into the picture itself:
  // guard zones, the handles of the zone being edited, and the VRM/EBL lines,
  // rings and dots. Drawn without a wxGraphicsContext, which
  // not every wx build has. `geo` as in DrawLayers.
  raster::Ops ShapeLayer(const PpiGeometry& g, double geo) const;
  // Where VRM/EBL marker `i` puts its readout box, and what it says.
  struct VrmReadout {
    wxRect box;
    wxString lines[3];
    int padx = 0, pady = 0, line_h = 0;
  };
  VrmReadout VrmEblReadout(int i, const PpiGeometry& g, double geo) const;
  wxFont VrmEblFont() const;
  // The VRM/EBL readouts, box and text, over everything geographic.
  void DrawVrmEblText(wxDC& dc, const PpiGeometry& g, double geo);
  // Cursor crosshair + a bearing/range readout for the pointer position.
  void DrawCursor(wxDC& dc, const PpiGeometry& g, bool chip = true);
  // The bearing/range chip in the bottom-left corner, in `col`.
  void DrawCursorChip(wxDC& dc, const PpiGeometry& g, double brg, double dist,
                      const wxColour& col,
                      const wxString& note = wxEmptyString);
  // The chart pointer echoed onto this picture, plus the chart click marker.
  // `own_chip`: the picture's own pointer readout is showing, and keeps the
  // chip.
  void DrawChartCursor(wxDC& dc, const PpiGeometry& g, double geo,
                       bool own_chip);
  // Screen position of each handle, in the order start/end/inner/outer.
  // Returns false when the zone cannot be placed.
  bool ZoneHandlePoints(const PpiGeometry& g, double geo, const ZoneEdit& z,
                        wxPoint out[4]) const;
  // Which handle (0..3) is under `p`, or -1.
  int ZoneHandleHit(const wxPoint& p) const;
  // Move the grabbed handle to `p`; commit=true also writes it to the radar.
  void DragZoneHandle(const wxPoint& p, bool commit);
  // Reported range (range control value, metres) + whether the range unit is
  // metric. Leaves the passed default report_m/metric if unavailable.
  void EffectiveRange(double& report_m, bool& metric) const;
  // Resolve the current orientation into: the true bearing shown at screen-up
  // (`up_bearing`), the clockwise raster rotation, and own-ship heading.
  void ResolveOrientation(double& up_bearing, double& raster_rot,
                          double& heading, bool& has_heading) const;
  void TogglePower();
  void StepRange(int direction);  // -1 down, +1 up

  MayaraClient* m_client;  // not owned
  int m_index = 0;         // which radar this panel shows
  wxTimer m_timer;
  std::function<void()> m_on_menu;
  std::function<void(const wxString&)> m_perf_log;
  std::function<bool(int, double&)> m_heading_provider;
  wxBitmap m_picture;      // the rasterised sweep, reused until it changes
  PpiCacheKey m_picture_key;
  int64_t m_render_us = 0, m_convert_us = 0;
  uint64_t m_render_count = 0, m_blit_count = 0;
  // Told when the lozenge cycles the orientation, so the setting is persisted
  // for this radar and the controls follow.
  std::function<void(int)> m_on_orientation;
  std::function<bool()> m_alarm_sound_get;
  std::function<void()> m_alarm_sound_toggle;
  std::function<void(const std::string&)> m_on_control;
  std::function<void()> m_on_focus;
  std::function<NavState()> m_nav;  // own-ship nav provider (may be null)
  std::function<ChartCursor(int)> m_chart_cursor;  // may be null
  PpiLayers m_layers;
  int m_orientation = kHeadUp;
  int m_threshold = 0;          // display echo threshold (0 all/1 weak/2 strong)
  double m_display_zoom = 1.0;  // free PPI magnification (0.5x - 5x), transient
  int m_obscured_right = 0;  // px covered on the right by the open menu

  // Off-centre view ("look around"): drag the picture away from the window
  // centre. m_drag is the in-flight delta, folded into m_off_center on release.
  wxPoint m_off_center = wxPoint(0, 0);
  wxPoint m_drag = wxPoint(0, 0);
  wxPoint m_mouse_down = wxPoint(0, 0);
  bool m_dragging = false;
  bool m_press_on_ui = false;  // the press landed on a button, not the picture
  bool m_lock_pan = false;     // from PpiPrefs

  // VRM/EBL markers. m_ebl_arm is which one a click places: 0 none, 1 or 2 for
  // the marker of that number. A placed marker stays until switched off, so
  // arming the other one does not disturb it.
  VrmEbl m_vrmebl[kVrmEblCount];
  int m_ebl_arm = 0;
  std::function<void()> m_on_markers;
  // A marker is the plugin's own, so nothing on the wire changes when one
  // moves: the panel would otherwise never re-read it, because its updaters
  // only run when the radar sends a control update.
  void NotifyMarkers() {
    Refresh(false);
    if (m_on_markers) m_on_markers();
  }

  // Pointer position, for the cursor readout. Only while over the picture.
  wxPoint m_cursor = wxPoint(0, 0);
  bool m_cursor_in = false;

  bool m_reverse_zoom = false;  // from PpiPrefs

  // Keyboard. m_has_keys: the picture was clicked and nothing else in
  // OpenCPN has had the focus since.
  bool m_has_keys = false;
  bool m_key_cursor_on = false;
  GroundCursor m_key_cursor;
  bool m_chip_keys = false;  // the keyboard moved last, so its readout shows
  KeyMover m_key_move;       // arrows: the cursor or a marker
  KeyMover m_key_pan;        // Shift + arrows: the picture
  double m_pan_x = 0, m_pan_y = 0;  // pan not yet a whole pixel
  wxTimer m_key_timer;
  wxString m_note;
  int64_t m_note_until_us = 0;
  bool m_show_help = false;
  // Corner of the edited zone the arrow keys move: 0 none yet, 1 start,
  // 2 end; for the zone m_zone_corner_id.
  int m_zone_corner = 0;
  std::string m_zone_corner_id;
  std::function<bool()> m_zone_save;

  // Live guard-zone edit, shared with the controls panel.
  std::function<ZoneEdit()> m_zone_get;
  std::function<void(const ZoneEdit&, bool)> m_zone_set;
  int m_zone_drag = -1;        // handle being dragged, or -1
  wxPoint m_zone_pts[4];       // last drawn handle positions, for hit testing
  bool m_zone_pts_valid = false;

  MayaraTheme m_theme;

  // Clickable overlay regions, updated each paint.
  wxRect m_menu_rect;    // icon-bar: Menu (hamburger)
  wxRect m_icon_ais;     // icon-bar: AIS on/off
  wxRect m_icon_gain;    // icon-bar: Gain gauge
  wxRect m_icon_sea;     // icon-bar: Sea gauge
  wxRect m_icon_rain;    // icon-bar: Rain gauge
  wxRect m_icon_ebl;
  wxRect m_orient_rect;  // lozenge: which way is up, click to cycle
  wxRect m_alarm_rect;   // lozenge: guard-zone alarm sound on/off, click to toggle
  wxRect m_power_rect;
  wxRect m_range_minus_rect;
  wxRect m_range_plus_rect;
  wxRect m_recenter_rect;  // "centre" chip, only while off-centre or zoomed

  wxDECLARE_EVENT_TABLE();
};

#endif  // MAYARA_RADAR_DISPLAY_PANEL_H_
