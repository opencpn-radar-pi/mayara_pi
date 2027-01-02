/******************************************************************************
 * mayara_pi - OpenCPN plugin for mayara-server.
 *****************************************************************************/
#include "mayara_pi.h"
#include "WxCompat.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <random>

#include <wx/aui/framemanager.h>

#ifdef __WXMSW__
#include <windows.h>
#endif
#if wxCHECK_VERSION(3, 1, 6)
#include <wx/bmpbndl.h>
#endif
#include <wx/busyinfo.h>
#include <wx/clrpicker.h>
#include <wx/dcmemory.h>
#include <wx/display.h>
#include <wx/ffile.h>
#include <wx/fileconf.h>
#include <wx/frame.h>
#include <wx/graphics.h>

#include "GlOverlay.h"
#include "GuardZone.h"
#include "OverlayGeometry.h"
#include "Raster.h"
#include <wx/hyperlink.h>
#include <wx/process.h>
#include <wx/radiobox.h>
#include <wx/settings.h>
#include <wx/spinctrl.h>
#include <wx/statline.h>
#include <wx/textdlg.h>
#include <wx/tokenzr.h>
#include <wx/toplevel.h>
#include <wx/utils.h>

#if defined(USE_ANDROID_GLES2)
#include <GLES2/gl2.h>
#elif defined(__WXOSX__)
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#endif

// Windows ships GL 1.1 headers; GL_CLAMP_TO_EDGE (1.2) may be absent.
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

#include "MayaraClient.h"
#include "RadarPalette.h"
#if MAYARA_LOCAL_SERVER
#include "MayaraServer.h"
#endif
#include "MayaraTheme.h"
#include "ControlsPanel.h"
#include "PpiWindow.h"

namespace {
// A wxTimer that forwards Notify() to a std::function, so the plugin (not a
// wxEvtHandler) can have a periodic heartbeat.
class CallbackTimer : public wxTimer {
 public:
  explicit CallbackTimer(std::function<void()> cb) : m_cb(std::move(cb)) {}
  void Notify() override { if (m_cb) m_cb(); }

 private:
  std::function<void()> m_cb;
};

// --- Changelog rendering ----------------------------------------------------
// A changelog viewer, not a general markdown renderer: this only has to
// handle the fixed shape git-cliff's Keep a Changelog template (cliff.toml)
// produces -- headings, bullet lists (with wrapped continuation lines
// indented under them), inline links/bold/code, and the "[label]: url"
// reference links at the bottom of each section, which is how git-cliff
// makes heading text like "## [Unreleased]" linkable.

wxString HtmlEscape(const wxString& s) {
  wxString out = s;
  out.Replace("&", "&amp;");
  out.Replace("<", "&lt;");
  out.Replace(">", "&gt;");
  out.Replace("\"", "&quot;");  // safe to drop straight into an href="..."
  return out;
}

// A **bold**/`code`-style marker pair, replaced with the given tags. Assumes
// well-formed (paired) markers -- all this file's generator ever emits --
// and leaves an unmatched marker as literal text.
wxString ReplacePairedMarker(const wxString& s, const wxString& marker,
                             const wxString& open_tag,
                             const wxString& close_tag) {
  wxString out;
  const size_t mlen = marker.Length();
  size_t i = 0;
  while (i < s.Length()) {
    if (s.Mid(i, mlen) == marker) {
      const int close = s.Mid(i + mlen).Find(marker);
      if (close != wxNOT_FOUND) {
        out += open_tag + s.Mid(i + mlen, close) + close_tag;
        i = i + mlen + close + mlen;
        continue;
      }
    }
    out += s[i];
    ++i;
  }
  return out;
}

// [text](url) -> <a href="url">text</a>, the only link form git-cliff emits.
// Scheme-restricted: called on already-HTML-escaped text, and this is the
// only thing in the renderer that produces an attribute (every other tag is
// fixed markup), so it is the one place a scheme like "javascript:" could
// turn into something clickable rather than just inert escaped text.
wxString ReplaceLinks(const wxString& s) {
  wxString out;
  size_t i = 0;
  while (i < s.Length()) {
    if (s[i] == '[') {
      const int close_bracket = s.Mid(i + 1).Find(']');
      if (close_bracket != wxNOT_FOUND) {
        const size_t paren = i + 1 + close_bracket + 1;
        if (paren < s.Length() && s[paren] == '(') {
          const int close_paren = s.Mid(paren + 1).Find(')');
          if (close_paren != wxNOT_FOUND) {
            const wxString text = s.Mid(i + 1, close_bracket);
            const wxString url = s.Mid(paren + 1, close_paren);
            if (url.StartsWith("https://") || url.StartsWith("http://")) {
              out += wxString::Format("<a href=\"%s\">%s</a>", url, text);
              i = paren + 1 + close_paren + 1;
              continue;
            }
          }
        }
      }
    }
    out += s[i];
    ++i;
  }
  return out;
}

// Escape, then the small set of inline markdown this file uses.
wxString InlineMarkdown(const wxString& raw) {
  wxString s = HtmlEscape(raw);
  s = ReplaceLinks(s);
  s = ReplacePairedMarker(s, "**", "<b>", "</b>");
  s = ReplacePairedMarker(s, "`", "<code>", "</code>");
  return s;
}

wxString ChangelogMarkdownToHtml(const wxString& markdown) {
  WxStringVector raw_lines;
  {
    wxStringTokenizer lines(markdown, "\n", wxTOKEN_RET_EMPTY_ALL);
    while (lines.HasMoreTokens()) {
      wxString l = lines.GetNextToken();
      l.Replace("\r", "");
      raw_lines.push_back(l);
    }
  }

  // "[label]: url" reference-link definitions, collected up front so a
  // heading whose bracketed text matches one can be linked below.
  std::map<wxString, wxString> refs;
  for (const wxString& raw : raw_lines) {
    wxString t = raw;
    t.Trim(false);
    if (t.IsEmpty() || t[0] != '[') continue;
    const int close = t.Find("]:");
    if (close == wxNOT_FOUND) continue;
    const wxString label = t.Mid(1, close - 1);
    wxString url = t.Mid(close + 2);
    url.Trim(false);
    url.Trim();
    if (!url.IsEmpty()) refs[label] = url;
  }

  wxString html;
  enum class Block { kNone, kPara, kList };
  Block block = Block::kNone;
  wxString pending;

  auto flush = [&]() {
    if (pending.IsEmpty()) return;
    const wxString rendered = InlineMarkdown(pending);
    html += (block == Block::kList ? "<li>" : "<p>") + rendered +
           (block == Block::kList ? "</li>\n" : "</p>\n");
    pending.Clear();
  };
  auto close_block = [&]() {
    flush();
    if (block == Block::kList) html += "</ul>\n";
    block = Block::kNone;
  };

  for (const wxString& raw : raw_lines) {
    wxString t = raw;
    t.Trim(false);  // leading whitespace tells a continuation from new text
    const bool indented = t.Length() != raw.Length();

    if (t.IsEmpty()) {
      close_block();
      continue;
    }
    if (t[0] == '[' && t.Find("]:") != wxNOT_FOUND) continue;  // ref link def

    if (t[0] == '#') {
      size_t level = 0;
      while (level < t.Length() && t[level] == '#') ++level;
      if (level <= 6 && level < t.Length() && t[level] == ' ') {
        close_block();
        wxString text = t.Mid(level + 1);
        text.Trim(false);
        wxString rendered;
        if (!text.IsEmpty() && text[0] == '[') {
          const int close_bracket = text.Find(']');
          if (close_bracket != wxNOT_FOUND) {
            const wxString label = text.Mid(1, close_bracket - 1);
            const wxString rest = text.Mid(close_bracket + 1);
            const auto it = refs.find(label);
            if (it != refs.end() && (it->second.StartsWith("https://") ||
                                     it->second.StartsWith("http://")))
              rendered = wxString::Format("<a href=\"%s\">%s</a>",
                                          HtmlEscape(it->second),
                                          HtmlEscape(label)) +
                        InlineMarkdown(rest);
          }
        }
        if (rendered.IsEmpty()) rendered = InlineMarkdown(text);
        html += wxString::Format("<h%d>%s</h%d>\n", static_cast<int>(level),
                                 rendered, static_cast<int>(level));
        continue;
      }
    }
    if (t.Mid(0, 2) == "- ") {
      if (block != Block::kList) {
        close_block();
        html += "<ul>\n";
        block = Block::kList;
      } else {
        flush();
      }
      pending = t.Mid(2);
      continue;
    }
    // A continuation of the item/paragraph above, or a new paragraph.
    if (block == Block::kList && !indented) close_block();
    if (block == Block::kNone) block = Block::kPara;
    if (!pending.IsEmpty()) pending += " ";
    pending += t;
  }
  close_block();
  return html;
}

wxString ChangelogPage(const wxString& body) {
  return wxString::Format(
      "<!doctype html><html><head><meta charset=\"utf-8\"><title>%s</title>"
      "<style>"
      "body{font:15px/1.6 -apple-system,'Segoe UI',sans-serif;"
      "max-width:760px;margin:2em auto;padding:0 1em;color:#1a1a1a}"
      "h1{font-size:1.6em;border-bottom:1px solid #ddd;padding-bottom:.3em}"
      "h2{font-size:1.25em;margin-top:1.8em;color:#0a6b46}"
      "h3{font-size:.95em;text-transform:uppercase;letter-spacing:.04em;"
      "color:#888;margin:1em 0 .3em}"
      "ul{margin:.2em 0 1em;padding-left:1.4em}"
      "li{margin:.3em 0}"
      "a{color:#0969da;text-decoration:none}"
      "a:hover{text-decoration:underline}"
      "code{background:#f2f2f2;padding:.1em .35em;border-radius:3px;"
      "font-size:.9em}"
      "</style></head><body>%s</body></html>",
      _("Mayara Changelog"), body);
}
}  // namespace
#include "RadarState.h"
#include "version.h"  // generated by FE2 from CMakeLists.txt values

// Map an OpenCPN colour scheme to the plugin's UI theme.
static MayaraTheme ThemeFor(PI_ColorScheme cs, int menu_font_pt) {
  MayaraTheme t;  // day / RGB defaults
  t.menu_font_pt = menu_font_pt;
  switch (cs) {
    case PI_GLOBAL_COLOR_SCHEME_NIGHT:
      t.panel_bg = wxColour(18, 6, 6);
      t.text = wxColour(190, 90, 90);
      t.dim_text = wxColour(120, 60, 60);
      t.lozenge_bg = wxColour(28, 10, 10);
      t.lozenge_border = wxColour(90, 40, 40);
      t.accent = wxColour(215, 80, 80);
      t.accent_dim = wxColour(150, 70, 60);
      t.radar_intensity = 0.5f;
      break;
    case PI_GLOBAL_COLOR_SCHEME_DUSK:
      t.panel_bg = wxColour(20, 20, 26);
      t.text = wxColour(165, 165, 175);
      t.dim_text = wxColour(110, 110, 120);
      t.lozenge_bg = wxColour(22, 22, 28);
      t.lozenge_border = wxColour(70, 70, 80);
      t.accent = wxColour(110, 190, 110);
      t.accent_dim = wxColour(175, 155, 95);
      t.radar_intensity = 0.72f;
      break;
    default:
      break;  // day/rgb use the struct defaults
  }
  return t;
}

// mayara-server is normally found via mDNS (it advertises _signalk-http._tcp).
// MAYARA_SERVER forces a specific address; kMayaraServerFallback is used only
// if discovery finds nothing.
static const char* kMayaraServerFallback = "http://10.56.0.1:6502";

static std::string MayaraExplicitUrl() {
  const char* env = std::getenv("MAYARA_SERVER");
  return (env && *env) ? std::string(env) : std::string();
}

// The two factory functions OpenCPN's PluginManager dlsym()s to load us.
extern "C" DECL_EXP opencpn_plugin* create_pi(void* ppimgr) {
  return new mayara_pi(ppimgr);
}

extern "C" DECL_EXP void destroy_pi(opencpn_plugin* p) { delete p; }

// Radar / PPI glyph with a transparent background and light strokes, matching
// the OpenCPN toolbar. Embedded and rasterized in-process so the plugin needs
// no shipped image files (and can be updated by replacing the .dylib alone).
static const char kRadarSvg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' "
    "stroke='#e8e8e8' stroke-width='1.6' stroke-linecap='round' "
    "stroke-linejoin='round'>"
    "<circle cx='12' cy='12' r='9.5'/>"
    "<circle cx='12' cy='12' r='6'/>"
    "<circle cx='12' cy='12' r='2.3'/>"
    "<path d='M12 12 L12 2.5 A9.5 9.5 0 0 1 20.4 7.2 Z' fill='#e8e8e8' "
    "fill-opacity='0.25' stroke='none'/>"
    "<line x1='12' y1='12' x2='12' y2='2.5'/>"
    "<circle cx='16' cy='8' r='1.1' fill='#e8e8e8' stroke='none'/>"
    "</svg>";

#if wxCHECK_VERSION(3, 1, 6)
static wxBitmap RadarIcon(int px) {
  wxBitmapBundle bb = wxBitmapBundle::FromSVG(kRadarSvg, wxSize(px, px));
  if (bb.IsOk()) return bb.GetBitmap(wxSize(px, px));
  return wxBitmap(px, px, 32);  // transparent fallback
}
#else
// No wxBitmapBundle to rasterise the SVG before wx 3.1.6 (OpenCPN Android's
// wxQt is 3.1.0), so the same glyph is drawn with the PPI's rasterizer, in
// the SVG's 24-unit coordinates scaled to `px`.
static wxBitmap RadarIcon(int px) {
  const double k = px / 24.0;
  auto ink = [](uint8_t a) {
    Rgba c;
    c.r = c.g = c.b = 0xe8;
    c.a = a;
    return c;
  };
  const double w = 1.6 * k;
  const double c = 12 * k;
  // The sweep: from straight up, clockwise to the point (20.4, 7.2).
  const double a0 = -M_PI / 2, a1 = std::atan2(7.2 - 12, 20.4 - 12);
  raster::Ops ops;
  ops.push_back(raster::Sector(c, c, 0, 9.5 * k, a0, a1, false, ink(64)));
  for (double r : {9.5, 6.0, 2.3})
    ops.push_back(raster::Ring(c, c, r * k, w, ink(255)));
  ops.push_back(raster::Line(c, c, c, 2.5 * k, w, ink(255)));
  ops.push_back(raster::Disc(16 * k, 8 * k, 1.1 * k, ink(255)));
  std::vector<uint8_t> rgba(static_cast<size_t>(px) * px * 4, 0);
  raster::Draw(raster::Surface(rgba.data(), px, px, 4), ops);
  wxImage img(px, px);
  img.InitAlpha();
  for (int i = 0; i < px * px; ++i) {
    img.GetData()[3 * i] = rgba[4 * i];
    img.GetData()[3 * i + 1] = rgba[4 * i + 1];
    img.GetData()[3 * i + 2] = rgba[4 * i + 2];
    img.GetAlpha()[i] = rgba[4 * i + 3];
  }
  return wxBitmap(img);
}
#endif

mayara_pi::mayara_pi(void* ppimgr) : opencpn_plugin_121(ppimgr) {
  m_panel_bitmap = RadarIcon(48);
  m_tool_bitmap = RadarIcon(32);
}

mayara_pi::~mayara_pi() = default;

int mayara_pi::Init() {
  m_parent_window = GetOCPNCanvasWindow();
  m_aui = GetFrameAuiManager();  // may be null in some builds
  // Before the first _(): our strings and the server's control text both come
  // from this catalog (po/*.po, installed as opencpn-mayara_pi.mo).
  AddLocaleCatalog(_T("opencpn-mayara_pi"));
  LoadConfig();

  m_tool_id = InsertPlugInTool(
      _("Mayara"), &m_tool_bitmap, &m_tool_bitmap, wxITEM_CHECK,
      _("Mayara Radar"), _("Show or hide the Mayara radar PPI window"),
      nullptr, -1, 0, this);

  // wxQt gives every menu item a QAction owned by its parent menu, and with no
  // parent it dereferences null: on Android OpenCPN crashed on enabling the
  // plugin. The items are never appended to this menu; it only has to exist.
  // It is never freed either: OpenCPN keeps the items for the life of the
  // process, and deleting the menu would delete their actions under them.
#ifdef __WXQT__
  static wxMenu* const item_parent = new wxMenu;
#else
  wxMenu* const item_parent = nullptr;
#endif

  // Canvas right-click context menu. The overlay entry pops a menu of its own
  // rather than carrying a submenu: OpenCPN only began passing submenu clicks
  // back to plugins in September 2025, and before that they were silently
  // dropped -- an entry that does nothing is worse than one more click.
  {
    m_mi_overlay_item = new wxMenuItem(item_parent, wxID_ANY,
                                       _("Mayara radar overlay"),
                                       wxEmptyString, wxITEM_NORMAL);
    m_mi_overlay = AddCanvasContextMenuItem(m_mi_overlay_item, this);

    m_mi_menu_item = new wxMenuItem(item_parent, wxID_ANY, _("Mayara radar menu"),
                                    wxEmptyString, wxITEM_NORMAL);
    m_mi_menu = AddCanvasContextMenuItem(m_mi_menu_item, this);

    // Label says what the click will do, so it is never a guess.
    m_mi_ppi_item = new wxMenuItem(item_parent, wxID_ANY, _("Show Mayara PPI"),
                                   wxEmptyString, wxITEM_NORMAL);
    m_mi_ppi = AddCanvasContextMenuItem(m_mi_ppi_item, this);

    // ARPA from the chart, at the right-clicked spot, as radar_pi offers.
    // Shown only while they can do something (see RefreshContextMenu).
    m_mi_acquire_item = new wxMenuItem(item_parent, wxID_ANY,
                                       _("Acquire Mayara radar target"),
                                       wxEmptyString, wxITEM_NORMAL);
    m_mi_acquire = AddCanvasContextMenuItem(m_mi_acquire_item, this);
    m_mi_delete_item = new wxMenuItem(item_parent, wxID_ANY,
                                      _("Delete Mayara radar target"),
                                      wxEmptyString, wxITEM_NORMAL);
    m_mi_delete = AddCanvasContextMenuItem(m_mi_delete_item, this);
    m_mi_delete_all_item = new wxMenuItem(
        item_parent, wxID_ANY, _("Delete all Mayara radar targets"),
        wxEmptyString, wxITEM_NORMAL);
    m_mi_delete_all = AddCanvasContextMenuItem(m_mi_delete_all_item, this);

    m_mi_ov_none = wxWindow::NewControlId();
    m_mi_ov_all = wxWindow::NewControlId();
    for (int k = 0; k < kMaxMenuRadars; ++k)
      m_mi_ov_radar[k] = wxWindow::NewControlId();
  }


#if MAYARA_LOCAL_SERVER
  // Optional mayara-server of our own: start it before the client so it is
  // already listening on loopback by the time discovery runs.
  m_server = std::make_unique<MayaraServer>(this);
  m_server->LoadConfig();
  // Before m_client exists, so a config saved stale from before this fix
  // (Enabled() false, m_saved_server_url still the loopback address) is
  // cleaned up before it is ever read into the client as "remembered".
  ForgetLocalServerIfDisabled();
  if (m_server->Enabled()) m_server->Start();
  m_server->CheckLatest();  // silent when github.com is unreachable
#endif

  m_client = std::make_unique<MayaraClient>(MayaraExplicitUrl(),
                                            kMayaraServerFallback);
  if (!m_saved_server_url.empty())
    m_client->SetRememberedUrl(m_saved_server_url);  // fast reconnect
  if (!m_explicit_server_url.empty())
    m_client->SetServerUrl(m_explicit_server_url);   // Settings override wins
#if MAYARA_LOCAL_SERVER
  SyncLocalServerUrl();
#endif
  m_client->SetHintUrl(OpenCpnSignalKUrl());
  m_client->SetClientId(m_client_id);
  if (!m_sk_token.empty())
    m_client->SetAuthToken(m_sk_token_server, m_sk_token);
  m_client->SetPalette(ActivePalette());  // before the first radar arrives
  LogSettings();
  m_client->Start();
  // An access request posted in an earlier session may still be waiting for
  // someone to approve it; pick it up where we left off.
  if (!m_sk_pending_href.empty())
    m_client->ResumeAccessRequest(m_sk_pending_server, m_sk_pending_href);

  // 1 Hz heartbeat: re-open windows persisted as shown once radars appear, and
  // keep a live geometry snapshot for saving (independent of a GPS fix).
  m_heartbeat = std::make_unique<CallbackTimer>([this]() {
#if MAYARA_LOCAL_SERVER
    if (m_server) {
      m_server->Poll();  // weekly release check + notice a died-on-us server
      MaybeOfferServerUpdate();
    }
#endif
    SyncAccessConfig();
    if (m_windows_visible && m_windows.empty() && m_client &&
        m_client->RadarCount() > 0) {
      RebuildWindows();
      if (m_tool_id != -1) SetToolbarItemState(m_tool_id, true);
    }
    // Follow OpenCPN in/out of full screen.
    const bool fs = GetFullScreen();
    if (fs != m_ocpn_fullscreen) {
      m_ocpn_fullscreen = fs;
      SyncRadarFullScreen(fs);
    }
    // Snapshot geometry and shown/hidden state for persistence, but not while
    // full-screen (that would save the full-screen rects) or while the whole
    // group is off: every window reads as hidden then, which would capture
    // over each window's real individual state with a uniform "all hidden"
    // the moment the master toggle -- not the user closing one window --
    // is why they are all hidden right now.
    if (!m_ocpn_fullscreen && !m_windows.empty() && m_windows_visible)
      CaptureWindowState();
    SyncWatchedRadars();

    if (m_client && m_diag.log_level > 0)
      for (const auto& line : m_client->TakeLog())
        Log(line.first, wxString::FromUTF8(line.second.c_str()));
    else if (m_client)
      m_client->TakeLog();  // keep the queue from filling while logging is off

    // Say when the answer to "where is the picture" changes, which is the
    // transition worth having in a log rather than the steady state.
    {
      double h = 0.0;
      wxString src;
      const bool have = ResolveHeading(-1, &h, &src);
      const wxString now = have ? src : wxString("none");
      if (now != m_last_heading_source) {
        Log(have ? 2 : 1,
            wxString::Format("heading source: %s -> %s",
                             m_last_heading_source.IsEmpty()
                                 ? wxString("(start)")
                                 : m_last_heading_source,
                             now));
        m_last_heading_source = now;
      }
    }

    PollGuardAlarms();
    FeedHeading();
    FeedTargets();
    SyncChartRange();
    SyncAutoRange();  // after it: the nested radar follows the outer one
    FitChartMenu();
    const int under = CanvasUnderMouse();
    if (under >= 0) m_menu_canvas = under;
    RefreshContextMenu(m_menu_canvas);

    // Remember the server that answered (fast reconnect next boot). Not gated
    // on a radar streaming: a server with nothing attached is still the right
    // address, and waiting for a radar meant a stale one that never answers
    // stayed first in line for every future session.
    if (m_client) {
      const std::string url = m_client->ConnectedUrl();
      if (!url.empty() && url != m_saved_server_url) {
        m_saved_server_url = url;
        SaveConfig();
      }
    }
    // When the radar can't be found, offer the search/manual-entry dialog --
    // or, once we know exactly which server we're talking to, point at its
    // own GUI instead (it has the brand-specific "why can't it find my
    // radar" guidance; we don't need to duplicate that here).
    if (m_client && m_client->Connected()) {
      m_no_radar_ticks = 0;
      m_no_radar_notice_dismissed = false;  // reset for the next time it goes quiet
      if (m_search_dialog) {
        m_search_dialog->Destroy();
        m_search_dialog = nullptr;
      }
    } else if (m_client) {
      ++m_no_radar_ticks;
      const std::string connected_url = m_client->ConnectedUrl();
      if (!connected_url.empty()) {
        // The radar API answered but listed nothing. This is the right
        // server either way (ours or a remote one) -- it just has no radar
        // to show, so the "where's the server" dialog below does not apply.
        if (m_no_radar_ticks >= 10 && !m_no_radar_notice_open &&
            !m_no_radar_notice_dismissed)
          ShowNoRadarNotice(connected_url, m_client->HelpUrl());
      } else {
        // The search dialog is for "we cannot find a server". When we are
        // running one ourselves we know exactly where it is, so silence about
        // a radar we have not found is the radar's problem, not the
        // locator's -- offering to go looking for a server would just be
        // wrong. If our own server is enabled but not running (the port was
        // taken, it crashed), the dialog is still the right thing to show.
#if MAYARA_LOCAL_SERVER
        const bool own_server_up =
            m_server && m_server->Enabled() && m_server->Running();
#else
        const bool own_server_up = false;
#endif
        if (m_no_radar_ticks >= 10 && !own_server_up && !m_search_dialog &&
            !m_search_dismissed)
          ShowSearchDialog();
      }
    }
  });
  m_heartbeat->Start(1000);

  // The overlay is drawn when OpenCPN repaints the chart, and nothing made it
  // repaint for new radar data: on a desktop a position fix comes every
  // second and the picture kept up more or less, but OpenCPN on Android
  // hardly repaints a chart that isn't moving, and the overlay sat still. So
  // ask for a repaint, at the PPI's rate, whenever a spoke has come in.
  m_overlay_timer = std::make_unique<CallbackTimer>([this]() {
    const int ms = 1000 / std::max(1, std::min(15, m_prefs.refresh_hz));
    if (m_overlay_timer->GetInterval() != ms) m_overlay_timer->Start(ms);
    if (!m_client) return;
    uint64_t gen = 0;
    const int radars = m_client->RadarCount();
    for (int i = 0; i < radars; ++i)
      if (RadarState* st = m_client->StateAt(i)) gen += st->Generation();
    if (gen == m_overlay_gen) return;
    m_overlay_gen = gen;
    const int n = GetCanvasCount();
    for (int c = 0; c < (n > 0 ? n : 1); ++c) {
      if (!OverlayOn(c)) continue;
      wxWindow* w = n > 0 ? GetCanvasByIndex(c) : GetOCPNCanvasWindow();
      if (w) RequestRefresh(w);
    }
  });
  m_overlay_timer->Start(200);

  // Capabilities.
  //
  // WANTS_NMEA_EVENTS is what gets us SetPositionFixEx at all:
  // SendPositionFixToAllPlugIns() gates *both* the basic and the extended fix
  // on that flag, so without it OpenCPN never hands over position, COG, SOG or
  // heading -- the plugin was running entirely on what the radar stamps into
  // its own spokes.
  //
  // INSTALLS_CONTEXTMENU_ITEMS is what gets PrepareContextMenu called:
  // PrepareAllPluginContextMenus() skips any plugin without it. The menu items
  // themselves appear regardless, which is why this was invisible -- the menu
  // was there, it just never got the chance to update its labels.
  return WANTS_OPENGL_OVERLAY_CALLBACK | WANTS_OVERLAY_CALLBACK |
         WANTS_TOOLBAR_CALLBACK | INSTALLS_TOOLBAR_TOOL | WANTS_CURSOR_LATLON |
         WANTS_NMEA_EVENTS | INSTALLS_CONTEXTMENU_ITEMS | WANTS_PREFERENCES |
         WANTS_MOUSE_EVENTS |
         USES_AUI_MANAGER;
}

bool mayara_pi::DeInit() {
  DestroyChartMenu();
  // Destroy the window first (synchronously) so its panels' timers stop calling
  // into the client before we free it.
  if (m_overlay_timer) {
    m_overlay_timer->Stop();
    m_overlay_timer.reset();
  }
  if (m_heartbeat) {
    m_heartbeat->Stop();
    m_heartbeat.reset();
  }
  if (m_search_dialog) {
    m_search_dialog->Destroy();
    m_search_dialog = nullptr;
  }
  if (m_access_dialog) {
    m_access_status = nullptr;
    m_access_button = nullptr;
    m_access_dialog->Destroy();
    m_access_dialog = nullptr;
  }
  SaveWindowState();  // remember visibility + positions before tearing down
  DestroyWindows(/*sync=*/true);
  if (m_tool_id != -1) {
    RemovePlugInTool(m_tool_id);
    m_tool_id = -1;
  }
  if (m_mi_overlay != -1) RemoveCanvasContextMenuItem(m_mi_overlay);
  if (m_mi_ppi != -1) RemoveCanvasContextMenuItem(m_mi_ppi);
  if (m_mi_acquire != -1) RemoveCanvasContextMenuItem(m_mi_acquire);
  if (m_mi_delete != -1) RemoveCanvasContextMenuItem(m_mi_delete);
  if (m_mi_delete_all != -1) RemoveCanvasContextMenuItem(m_mi_delete_all);
  m_mi_overlay = m_mi_ppi = -1;
  if (m_client) {
    m_client->Stop();
    m_client.reset();
  }
#if MAYARA_LOCAL_SERVER
  m_server.reset();  // stops the local mayara-server if we started one
#endif
  // Drain any pending (possibly cross-thread) log records now, while this
  // plugin's dylib -- and the string literals its log records point at -- is
  // still mapped. Otherwise OpenCPN flushes them on a later idle tick after
  // unloading us, dereferencing freed memory in OcpnLog::DoLogRecord.
  wxLog::FlushActive();
  return true;
}

// --- Preferences / settings ------------------------------------------------

static const char* kConfigGroup = "/PlugIns/mayara";

namespace {
// The per-window entries in the current config group: (window number, key)
// for each Win<n>_radar and Win<n>_allRadars.
std::vector<std::pair<int, wxString>> PpiWindowEntries(wxFileConfig* cfg) {
  std::vector<std::pair<int, wxString>> out;
  wxString key;
  long cookie = 0;
  for (bool more = cfg->GetFirstEntry(key, cookie); more;
       more = cfg->GetNextEntry(key, cookie)) {
    if (!key.StartsWith("Win")) continue;
    if (!key.EndsWith("_radar") && !key.EndsWith("_allRadars")) continue;
    long k = -1;
    if (key.Mid(3).BeforeFirst('_').ToLong(&k) && k >= 0)
      out.emplace_back(static_cast<int>(k), key);
  }
  return out;
}
}  // namespace

void mayara_pi::LoadConfig() {
  wxFileConfig* cfg = GetOCPNConfigObject();
  if (!cfg) return;
  cfg->SetPath(kConfigGroup);
  int windows = 1;
  cfg->Read("WindowsCount", &windows, 1);
  m_windows_count = windows < 1 ? 1 : windows;
  m_ppi_all_radars.clear();
  m_ppi_radar.clear();
  // Every Win<n>_radar / Win<n>_allRadars entry, whatever n: there are as
  // many windows as the radars need.
  for (const auto& [k, key] : PpiWindowEntries(cfg)) {
    if (key.EndsWith("_radar")) {
      wxString id;
      if (cfg->Read(key, &id) && !id.IsEmpty()) m_ppi_radar[k] = id.ToStdString();
    } else {
      bool all = false;
      if (cfg->Read(key, &all) && all) m_ppi_all_radars.insert(k);
    }
  }
  LoadPalettes(cfg);
  long hs = 0, hto = 5, lvl = 0;
  bool cog = false;
  cfg->Read("HeadingSource", &hs, 0);
  cfg->Read("HeadingTimeout", &hto, 5);
  cfg->Read("CogAsHeading", &cog, false);
  cfg->Read("LogLevel", &lvl, 0);
  // 3 was kFixedHeading before fixed heading/position was removed; map a
  // config saved under that version to Automatic, same as the dropdown
  // itself showed while fixed mode had it disabled.
  if (hs == 3) hs = Diagnostics::kAuto;
  m_diag.heading_source = static_cast<int>(
      hs < 0 ? 0 : (hs > Diagnostics::kRadarOnly ? Diagnostics::kRadarOnly : hs));
  m_diag.heading_timeout_s = static_cast<int>(hto < 0 ? 0 : (hto > 3600 ? 3600 : hto));
  m_diag.cog_as_heading = cog;
  m_diag.log_level = static_cast<int>(lvl < 0 ? 0 : (lvl > 2 ? 2 : lvl));
  // "OverlayOffCanvases" is a comma list; the old single OverlayEnabled flag is
  // still honoured so an existing config does not silently switch the overlay
  // back on.
  // "OverlaySel" is "canvas:selection;..."; the older OverlayOffCanvases list
  // and the original single flag are still honoured so an existing config keeps
  // its meaning.
  m_overlay_sel.clear();
  bool overlay = true;
  cfg->Read("OverlayEnabled", &overlay, true);
  wxString sel;
  if (cfg->Read("OverlaySel", &sel) && !sel.IsEmpty()) {
    wxStringTokenizer tok(sel, ";");
    while (tok.HasMoreTokens()) {
      const wxString pair = tok.GetNextToken();
      const int colon = pair.Find(':');
      long c = 0, v = 0;
      if (colon != wxNOT_FOUND && pair.Left(colon).ToLong(&c) &&
          pair.Mid(colon + 1).ToLong(&v))
        m_overlay_sel[static_cast<int>(c)] = static_cast<int>(v);
    }
  } else {
    wxString off;
    if (cfg->Read("OverlayOffCanvases", &off) && !off.IsEmpty()) {
      wxStringTokenizer tok(off, ",");
      while (tok.HasMoreTokens()) {
        long c = 0;
        if (tok.GetNextToken().ToLong(&c))
          m_overlay_sel[static_cast<int>(c)] = kOverlayNone;
      }
    } else if (!overlay) {
      m_overlay_sel[0] = kOverlayNone;
    }
  }
  // "ChartMenuRect" is "canvas:x,y,w,h;...", same shape as OverlaySel above.
  m_chart_menu_rect.clear();
  wxString menu_rects;
  if (cfg->Read("ChartMenuRect", &menu_rects) && !menu_rects.IsEmpty()) {
    wxStringTokenizer tok(menu_rects, ";");
    while (tok.HasMoreTokens()) {
      const wxString entry = tok.GetNextToken();
      const int colon = entry.Find(':');
      if (colon == wxNOT_FOUND) continue;
      long c = 0;
      if (!entry.Left(colon).ToLong(&c)) continue;
      wxStringTokenizer nums(entry.Mid(colon + 1), ",");
      long x, y, w, h;
      if (nums.CountTokens() == 4 && nums.GetNextToken().ToLong(&x) &&
          nums.GetNextToken().ToLong(&y) && nums.GetNextToken().ToLong(&w) &&
          nums.GetNextToken().ToLong(&h) && w > 0 && h > 0)
        m_chart_menu_rect[static_cast<int>(c)] = wxRect(x, y, w, h);
    }
  }
  long hz = 5, autohide = 0;
  bool reverse_zoom = false, lock_pan = false;
  cfg->Read("RefreshHz", &hz, 5);
  cfg->Read("ReverseZoom", &reverse_zoom, false);
  cfg->Read("LockPicturePosition", &lock_pan, false);
  cfg->Read("MenuAutoHide", &autohide, 0);
  long alpha = 100;
  bool ozones = true;
  cfg->Read("OverlayAlpha", &alpha, 100);
  cfg->Read("OverlayZones", &ozones, true);
  // "AutoRange" was this setting's name when it was the only one; read it once
  // so an existing config keeps its meaning, but write the honest name.
  bool fhead = false, ftarg = false;
  cfg->Read("SendHeadingToOpenCPN", &fhead, false);
  cfg->Read("SendTargetsToOpenCPN", &ftarg, false);
  m_feed_heading = fhead;
  m_feed_targets = ftarg;
  cfg->Read("GuardAlarmSound", &m_guard_alarm_sound, true);
  bool nrange = false;
  cfg->Read("AutoRange", &nrange, false);
  cfg->Read("NestSecondRadar", &nrange, nrange);
  m_prefs.nest_range = nrange;
  m_prefs.overlay_alpha =
      static_cast<int>(alpha < 25 ? 25 : (alpha > 100 ? 100 : alpha));
  m_prefs.overlay_zones = ozones;
  m_prefs.refresh_hz = static_cast<int>(hz < 1 ? 1 : (hz > 15 ? 15 : hz));
  m_prefs.reverse_zoom = reverse_zoom;
  m_prefs.lock_pan = lock_pan;
  m_prefs.menu_autohide =
      static_cast<int>(autohide < 0 ? 0 : (autohide > 2 ? 2 : autohide));
  // Per-radar orientation: "id=mode;id=mode;..."
  m_orient.clear();
  wxString orient;
  if (cfg->Read("Orientations", &orient) && !orient.IsEmpty()) {
    wxStringTokenizer tok(orient, ";");
    while (tok.HasMoreTokens()) {
      const wxString pair = tok.GetNextToken();
      const int eq = pair.Find('=');
      if (eq == wxNOT_FOUND) continue;
      long m = 0;
      if (pair.Mid(eq + 1).ToLong(&m) && m >= 0 && m <= 2)
        m_orient[std::string(pair.Left(eq).mb_str())] = static_cast<int>(m);
    }
  }
  // Per-radar echo threshold: "id=level;id=level;..."
  m_threshold.clear();
  wxString thresh;
  if (cfg->Read("Thresholds", &thresh) && !thresh.IsEmpty()) {
    wxStringTokenizer tok(thresh, ";");
    while (tok.HasMoreTokens()) {
      const wxString pair = tok.GetNextToken();
      const int eq = pair.Find('=');
      if (eq == wxNOT_FOUND) continue;
      long m = 0;
      if (pair.Mid(eq + 1).ToLong(&m) && m >= 0 && m <= 2)
        m_threshold[std::string(pair.Left(eq).mb_str())] = static_cast<int>(m);
    }
  }
  // Per-radar Range Auto: "id=0/1;id=0/1;..."
  m_range_auto.clear();
  wxString rauto;
  if (cfg->Read("RangeAuto", &rauto) && !rauto.IsEmpty()) {
    wxStringTokenizer tok(rauto, ";");
    while (tok.HasMoreTokens()) {
      const wxString pair = tok.GetNextToken();
      const int eq = pair.Find('=');
      if (eq == wxNOT_FOUND) continue;
      long m = 0;
      if (pair.Mid(eq + 1).ToLong(&m))
        m_range_auto[std::string(pair.Left(eq).mb_str())] = m != 0;
    }
  }
  bool shown = false;
  cfg->Read("WindowsVisible", &shown, false);
  m_windows_visible = shown;  // restored on the next fix (see SetPositionFixEx)
  bool docked = false;
  cfg->Read("Docked", &docked, false);
#ifdef __ANDROID__
  // OpenCPN for Android sends every touch inside its window to the chart,
  // taps included, so a docked pane cannot be used at all: the floating
  // window, a window of its own, is the only host there.
  docked = false;
#endif
  m_docked = docked;
  // wxFRAME_FLOAT_ON_PARENT is technically a global NSWindowLevel on macOS
  // too (see m_ppi_stay_on_top), not truly parent-scoped -- but live testing
  // against a plain wxFrame (this window is one; radar_pi's own "broken on
  // Mac" experience with this style was all wxDialogs, which wxWidgets'
  // Cocoa backend gives separate, dialog-specific level handling) found no
  // trouble, so on by default everywhere.
  cfg->Read("PpiStayOnTop", &m_ppi_stay_on_top, true);
  cfg->Read("MenuFontPt", &m_menu_font_pt, 0);
  if (m_menu_font_pt > 0 && m_menu_font_pt < 7) m_menu_font_pt = 7;
  if (m_menu_font_pt < 0) m_menu_font_pt = 0;
  wxString url;
  cfg->Read("ServerUrl", &url);
  m_saved_server_url = std::string(url.mb_str());
  wxString xurl;
  cfg->Read("ExplicitServerUrl", &xurl);
  m_explicit_server_url = std::string(xurl.mb_str());
#if MAYARA_LOCAL_SERVER
  wxString declined;
  cfg->Read("LocalServerUpdateDeclined", &declined);
  m_update_declined = std::string(declined.mb_str());
#endif
  // Signal K device access.
  wxString s;
  cfg->Read("SignalKClientId", &s);
  m_client_id = std::string(s.mb_str());
  if (m_client_id.empty()) {
    // A stable identity for this OpenCPN installation, so an approval given
    // once in the Signal K admin UI keeps working.
    std::random_device rd;
    wxString id = "mayara-pi-";
    for (int i = 0; i < 4; ++i) id += wxString::Format("%08x", rd());
    m_client_id = std::string(id.mb_str());
    cfg->Write("SignalKClientId", id);
    cfg->Flush();
  }
  s.Clear();
  cfg->Read("SignalKToken", &s);
  m_sk_token = std::string(s.mb_str());
  s.Clear();
  cfg->Read("SignalKTokenServer", &s);
  m_sk_token_server = std::string(s.mb_str());
  s.Clear();
  cfg->Read("SignalKPendingHref", &s);
  m_sk_pending_href = std::string(s.mb_str());
  s.Clear();
  cfg->Read("SignalKPendingServer", &s);
  m_sk_pending_server = std::string(s.mb_str());
}

int mayara_pi::OrientationFor(const std::string& radar_id) const {
  auto it = m_orient.find(radar_id);
  return it != m_orient.end() ? it->second : 0;
}

void mayara_pi::SetOrientationFor(const std::string& radar_id, int mode) {
  m_orient[radar_id] = mode;
  SaveConfig();
}

int mayara_pi::ThresholdFor(const std::string& radar_id) const {
  auto it = m_threshold.find(radar_id);
  return it != m_threshold.end() ? it->second : 0;
}

void mayara_pi::SetThresholdFor(const std::string& radar_id, int level) {
  m_threshold[radar_id] = level;
  SaveConfig();
}

bool mayara_pi::RangeAutoFor(const std::string& radar_id) const {
  auto it = m_range_auto.find(radar_id);
  return it != m_range_auto.end() && it->second;
}

void mayara_pi::SetRangeAutoFor(const std::string& radar_id, bool on) {
  m_range_auto[radar_id] = on;
  SaveConfig();
  // A radar just switched into Range Auto has never had SyncChartRange act
  // on it; without this it would wait for the chart to move before applying
  // -- forcing a fresh pass makes the switch itself set it once.
  m_chart_range_last_want.clear();
  SyncChartRange();
}

// The outer/front radar on some canvas -- the only one SyncChartRange can
// currently drive (a nested second radar is steered off the outer one's
// range instead; see SyncAutoRange). Narrower than "appears anywhere in an
// overlay" on purpose: showing Auto on a radar this canvas would never
// actually apply it to would be a button that silently does nothing.
bool mayara_pi::RadarInOverlay(int radar_index) const {
  const int n = GetCanvasCount();
  for (int c = 0; c < (n > 0 ? n : 1); ++c) {
    const std::vector<int> radars = OverlayRadars(c);
    if (!radars.empty() && radars.front() == radar_index) return true;
  }
  return false;
}

// The radars with a picture on screen: composited on a chart canvas, or in a
// PPI window that is shown. Only those hold a spoke stream, so a hidden
// picture does not keep the radar transmitting (see MayaraClient::SetWatched).
void mayara_pi::SyncWatchedRadars() {
  if (!m_client) return;
  std::vector<int> watched;
  const int n = GetCanvasCount();
  for (int c = 0; c < (n > 0 ? n : 1); ++c)
    for (int i : OverlayRadars(c)) watched.push_back(i);
  for (MayaraPpiWindow* w : m_windows)
    if (w && w->IsWindowShown())
      for (int i : w->RadarIndices()) watched.push_back(i);
  m_client->SetWatched(watched);
}

// Snapshot geometry + visibility while the windows are definitely alive. wx may
// destroy top-level windows before DeInit, so we never read them at shutdown.
void mayara_pi::CaptureWindowState() {
  m_shown_cache.clear();
  for (MayaraPpiWindow* w : m_windows)
    m_shown_cache.push_back(w != nullptr && w->IsWindowShown());
  if (m_docked) {
    // Docked: remember each pane's AUI layout (dock side, float pos/size, ...).
    m_persp_cache.clear();
    if (m_aui)
      for (MayaraPpiWindow* w : m_windows) {
        if (!w) continue;
        wxAuiPaneInfo pane = m_aui->GetPane(w);
        if (!pane.IsOk()) {
          m_persp_cache.push_back(wxString());
          continue;
        }
        // Dragging a dock's sash resizes the dock, not the pane: wxAUI keeps
        // that width in the dock itself, which SavePaneInfo does not record,
        // and a dock rebuilt next launch sizes itself from the pane's best
        // size instead -- so the user's width was lost on every restart
        // (#122). Store the current docked size as the best size, on this
        // copy only so the live layout is untouched. A hidden pane's window
        // size is stale, so it keeps the best size it was restored with.
        if (pane.IsDocked() && pane.IsShown()) {
          const wxSize sz = w->GetSize();
          if (sz.x > 0 && sz.y > 0) pane.BestSize(sz);
        }
        m_persp_cache.push_back(m_aui->SavePaneInfo(pane));
      }
    return;
  }
  m_geom_cache.clear();
  for (MayaraPpiWindow* w : m_windows)
    if (w) m_geom_cache.push_back(w->WindowRect());
}

void mayara_pi::SaveWindowState() {
  wxFileConfig* cfg = GetOCPNConfigObject();
  if (!cfg) return;
  cfg->SetPath(kConfigGroup);
  cfg->Write("WindowsVisible", m_windows_visible);
  // Per-window shown/hidden, independent of WinCount/PaneRCount (which only
  // exist for the active host mode): a window closed on its own should stay
  // closed next launch rather than reappear with the rest. DeInit() calls
  // this even when no PPI window was ever built this session (no radar,
  // say), which leaves m_shown_cache empty -- write nothing then, or that
  // session would wipe out a previous one's real per-window record with an
  // empty one.
  if (!m_shown_cache.empty()) {
    cfg->Write("ShownCount", static_cast<int>(m_shown_cache.size()));
    for (size_t i = 0; i < m_shown_cache.size(); ++i)
      cfg->Write(wxString::Format("Win%d_shown", static_cast<int>(i)),
                 static_cast<bool>(m_shown_cache[i]));
  }
  cfg->Write("WinCount", static_cast<int>(m_geom_cache.size()));
  for (size_t i = 0; i < m_geom_cache.size(); ++i) {
    const wxRect& r = m_geom_cache[i];
    const int k = static_cast<int>(i);
    cfg->Write(wxString::Format("Win%d_x", k), r.x);
    cfg->Write(wxString::Format("Win%d_y", k), r.y);
    cfg->Write(wxString::Format("Win%d_w", k), r.width);
    cfg->Write(wxString::Format("Win%d_h", k), r.height);
  }
  // Docked pane layouts (AUI perspective per pane). The "R" key version was
  // bumped when the default dock moved to a full-height right column.
  cfg->Write("PaneRCount", static_cast<int>(m_persp_cache.size()));
  for (size_t i = 0; i < m_persp_cache.size(); ++i)
    cfg->Write(wxString::Format("PaneR%d", static_cast<int>(i)),
               m_persp_cache[i]);
  cfg->Flush();
}

// `r` made to fit `area`: no larger than it, and moved onto it if it hangs off.
static wxRect FitInArea(wxRect r, const wxRect& area) {
  if (area.IsEmpty()) return r;
  r.width = std::min(r.width, area.width);
  r.height = std::min(r.height, area.height);
  r.x = std::max(area.x, std::min(r.x, area.GetRight() - r.width + 1));
  r.y = std::max(area.y, std::min(r.y, area.GetBottom() - r.height + 1));
  return r;
}

bool mayara_pi::RestoreWindowGeometry() {
  wxFileConfig* cfg = GetOCPNConfigObject();
  if (!cfg) return false;
  cfg->SetPath(kConfigGroup);
  int wc = 0;
  cfg->Read("WinCount", &wc, 0);
  if (wc <= 0 || wc != static_cast<int>(m_windows.size())) return false;
  for (size_t i = 0; i < m_windows.size(); ++i) {
    if (!m_windows[i]) continue;
    const int k = static_cast<int>(i);
    int x, y, w, h;
    if (cfg->Read(wxString::Format("Win%d_x", k), &x) &&
        cfg->Read(wxString::Format("Win%d_y", k), &y) &&
        cfg->Read(wxString::Format("Win%d_w", k), &w) &&
        cfg->Read(wxString::Format("Win%d_h", k), &h) && w > 80 && h > 80) {
      // Saved before a resolution change, or on a display since unplugged,
      // it may not fit where it is now: keep it on the display it overlaps
      // most, or the window's own when it overlaps none.
      const wxRect saved(x, y, w, h);
      int d = wxNOT_FOUND;
      long best = 0;
      for (unsigned n = 0; n < wxDisplay::GetCount(); ++n) {
        const wxRect o = wxDisplay(n).GetGeometry().Intersect(saved);
        const long a = static_cast<long>(o.width) * o.height;
        if (!o.IsEmpty() && a > best) {
          best = a;
          d = static_cast<int>(n);
        }
      }
      if (d == wxNOT_FOUND) d = DisplayIndexOf(m_windows[i]);
      const wxRect area = wxDisplay(d).GetClientArea();
      m_windows[i]->SetWindowRect(FitInArea(saved, area));
    }
  }
  return true;
}

bool mayara_pi::RestoreWindowShown() {
  wxFileConfig* cfg = GetOCPNConfigObject();
  if (!cfg) return false;
  cfg->SetPath(kConfigGroup);
  int sc = 0;
  cfg->Read("ShownCount", &sc, 0);
  if (sc <= 0 || sc != static_cast<int>(m_windows.size())) return false;
  for (size_t i = 0; i < m_windows.size(); ++i) {
    if (!m_windows[i]) continue;
    bool shown = true;
    cfg->Read(wxString::Format("Win%d_shown", static_cast<int>(i)), &shown,
              true);
    // The master toggle still wins: an individually-shown window stays
    // hidden while the PPI as a whole is off.
    m_windows[i]->ShowWindow(m_windows_visible && shown);
  }
  return true;
}

wxString mayara_pi::SavedPaneInfo(int index) const {
  wxFileConfig* cfg = GetOCPNConfigObject();
  if (!cfg) return wxString();
  cfg->SetPath(kConfigGroup);
  int pc = 0;
  cfg->Read("PaneRCount", &pc, 0);
  if (index < 0 || index >= pc) return wxString();
  wxString s;
  cfg->Read(wxString::Format("PaneR%d", index), &s);
  return s;
}

void mayara_pi::SaveConfig() {
  wxFileConfig* cfg = GetOCPNConfigObject();
  if (!cfg) return;
  cfg->SetPath(kConfigGroup);
  cfg->Write("WindowsCount", m_windows_count);
  // Only the windows showing all radars are written; drop the rest.
  for (const auto& [k, key] : PpiWindowEntries(cfg))
    if (key.EndsWith("_allRadars") && !m_ppi_all_radars.count(k))
      cfg->DeleteEntry(key);
  for (int k : m_ppi_all_radars)
    cfg->Write(wxString::Format("Win%d_allRadars", k), true);
  for (const auto& kv : m_ppi_radar)
    cfg->Write(wxString::Format("Win%d_radar", kv.first),
               wxString::FromUTF8(kv.second.c_str()));
  SavePalettes(cfg);
  cfg->Write("HeadingSource", static_cast<long>(m_diag.heading_source));
  cfg->Write("HeadingTimeout", static_cast<long>(m_diag.heading_timeout_s));
  cfg->Write("CogAsHeading", m_diag.cog_as_heading);
  cfg->Write("LogLevel", static_cast<long>(m_diag.log_level));
  cfg->Write("OverlayEnabled", OverlayOnAny());
  wxString sel;
  for (const auto& kv : m_overlay_sel)
    sel += wxString::Format("%d:%d;", kv.first, kv.second);
  cfg->Write("OverlaySel", sel);
  wxString menu_rects;
  for (const auto& kv : m_chart_menu_rect)
    menu_rects += wxString::Format("%d:%d,%d,%d,%d;", kv.first, kv.second.x,
                                   kv.second.y, kv.second.width,
                                   kv.second.height);
  cfg->Write("ChartMenuRect", menu_rects);
  cfg->Write("RefreshHz", static_cast<long>(m_prefs.refresh_hz));
  cfg->Write("ReverseZoom", m_prefs.reverse_zoom);
  cfg->Write("LockPicturePosition", m_prefs.lock_pan);
  cfg->Write("MenuAutoHide", static_cast<long>(m_prefs.menu_autohide));
  cfg->Write("OverlayAlpha", static_cast<long>(m_prefs.overlay_alpha));
  cfg->Write("OverlayZones", m_prefs.overlay_zones);
  cfg->Write("SendHeadingToOpenCPN", m_feed_heading);
  cfg->Write("SendTargetsToOpenCPN", m_feed_targets);
  cfg->Write("GuardAlarmSound", m_guard_alarm_sound);
  cfg->Write("NestSecondRadar", m_prefs.nest_range);
  wxString orient;
  for (const auto& kv : m_orient)
    orient += wxString::Format("%s=%d;", kv.first.c_str(), kv.second);
  cfg->Write("Orientations", orient);
  wxString thresh;
  for (const auto& kv : m_threshold)
    thresh += wxString::Format("%s=%d;", kv.first.c_str(), kv.second);
  cfg->Write("Thresholds", thresh);
  wxString rauto;
  for (const auto& kv : m_range_auto)
    rauto += wxString::Format("%s=%d;", kv.first.c_str(), kv.second ? 1 : 0);
  cfg->Write("RangeAuto", rauto);
  cfg->Write("Docked", m_docked);
  cfg->Write("PpiStayOnTop", m_ppi_stay_on_top);
  cfg->Write("MenuFontPt", m_menu_font_pt);
  cfg->Write("ServerUrl", wxString::FromUTF8(m_saved_server_url.c_str()));
  cfg->Write("ExplicitServerUrl",
             wxString::FromUTF8(m_explicit_server_url.c_str()));
#if MAYARA_LOCAL_SERVER
  cfg->Write("LocalServerUpdateDeclined",
             wxString::FromUTF8(m_update_declined.c_str()));
#endif
  cfg->Flush();
}

// Keep the persisted Signal K access state in step with the client, and raise
// the approval dialog the first time a control write is refused.
void mayara_pi::SyncAccessConfig() {
  if (!m_client) return;
  bool dirty = false;
  const std::string token = m_client->AuthToken();
  if (token != m_sk_token) {
    m_sk_token = token;
    m_sk_token_server = m_client->AuthTokenServer();
    dirty = true;
  }
  const std::string href = m_client->PendingHref();
  if (href != m_sk_pending_href) {
    m_sk_pending_href = href;
    m_sk_pending_server = m_client->PendingServer();
    dirty = true;
  }
  if (dirty) {
    wxFileConfig* cfg = GetOCPNConfigObject();
    if (cfg) {
      cfg->SetPath(kConfigGroup);
      cfg->Write("SignalKToken", wxString::FromUTF8(m_sk_token.c_str()));
      cfg->Write("SignalKTokenServer",
                 wxString::FromUTF8(m_sk_token_server.c_str()));
      cfg->Write("SignalKPendingHref",
                 wxString::FromUTF8(m_sk_pending_href.c_str()));
      cfg->Write("SignalKPendingServer",
                 wxString::FromUTF8(m_sk_pending_server.c_str()));
      cfg->Flush();
    }
  }

  const MayaraClient::AuthState state = m_client->Auth();
  // The radar silently ignoring the transmit button is the worst outcome, so
  // explain it as soon as the server refuses a write.
  if (!m_access_dialog && !m_access_dismissed &&
      (state == MayaraClient::AuthState::kNeeded ||
       state == MayaraClient::AuthState::kPending))
    ShowAccessDialog();
  UpdateAccessDialog();
}

// Shown when the Signal K server refuses radar control: explains the approval
// step and drives Signal K's access-request flow.
void mayara_pi::ShowAccessDialog() {
  if (m_access_dialog) return;
  auto* dlg = new wxDialog(m_parent_window, wxID_ANY,
                           _("Mayara - permission needed"), wxDefaultPosition,
                           wxDefaultSize, wxDEFAULT_DIALOG_STYLE);
  m_access_dialog = dlg;
  auto* top = new wxBoxSizer(wxVERTICAL);
  auto* intro = new wxStaticText(
      dlg, wxID_ANY,
      _("Your Signal K server allows this plugin to read radar data, but not "
        "to control the radar, so buttons like Transmit do nothing.\n\n"
        "Ask the server for permission below, then approve the request in the "
        "Signal K web interface under Security -> Access Requests. The "
        "permission is remembered, so this is only needed once."));
  WrapLabel(intro, 420);
  top->Add(intro, 0, wxALL, 12);

  m_access_status = new wxStaticText(dlg, wxID_ANY, wxEmptyString);
  top->Add(m_access_status, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  m_access_button = new wxButton(dlg, wxID_ANY, _("Ask for permission"));
  auto* later = new wxButton(dlg, wxID_ANY, _("Not now"));
  btns->AddStretchSpacer();
  btns->Add(later, 0, wxRIGHT, 8);
  btns->Add(m_access_button, 0);
  top->Add(btns, 0, wxEXPAND | wxALL, 12);
  dlg->SetSizerAndFit(top);

  m_access_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (m_client) m_client->RequestAccess();
    UpdateAccessDialog();
  });
  auto close = [this](wxEvent&) {
    m_access_dismissed = true;
    m_access_status = nullptr;
    m_access_button = nullptr;
    if (m_access_dialog) {
      m_access_dialog->Destroy();
      m_access_dialog = nullptr;
    }
  };
  later->Bind(wxEVT_BUTTON, close);
  dlg->Bind(wxEVT_CLOSE_WINDOW, close);
  UpdateAccessDialog();
  dlg->Show();
}

void mayara_pi::UpdateAccessDialog() {
  if (!m_access_dialog || !m_client || !m_access_status) return;
  const MayaraClient::AuthState state = m_client->Auth();
  const wxString detail = wxString::FromUTF8(m_client->AuthMessage().c_str());
  wxString line;
  bool can_ask = true;
  switch (state) {
    case MayaraClient::AuthState::kRequesting:
      line = _("Asking the server...");
      can_ask = false;
      break;
    case MayaraClient::AuthState::kPending:
      line = _("Waiting - approve \"Mayara radar plugin for OpenCPN\" in "
               "Signal K under Security -> Access Requests.");
      can_ask = false;
      break;
    case MayaraClient::AuthState::kApproved:
      line = _("Approved. Radar control works now.");
      can_ask = false;
      break;
    case MayaraClient::AuthState::kDenied:
      line = _("The request was refused. You can ask again.");
      break;
    case MayaraClient::AuthState::kUnavailable:
      line = _("This server does not hand out permissions this way; it has to "
               "be granted in its own configuration.");
      can_ask = false;
      break;
    default:
      line = _("No permission yet.");
      break;
  }
  if (!detail.IsEmpty()) line += "\n(" + detail + ")";
  if (line == m_access_last_line) return;  // called once a second; don't churn
  m_access_last_line = line;
  m_access_status->SetLabel(line);
  WrapLabel(m_access_status, 420);
  if (m_access_button) m_access_button->Enable(can_ask);
  m_access_dialog->Layout();
  m_access_dialog->Fit();
  // Approval is the end of the story; let the user get on with it.
  if (state == MayaraClient::AuthState::kApproved) m_access_dismissed = true;
}

// The client tries our own server ahead of mDNS, but only while we actually
// have one; otherwise it must fall back to the network as before.
// True when the overlay is on for at least one canvas. The View toggle shows
// this, and switching it flips every canvas together -- a panel button has no
// canvas of its own to act on, and "some are on" is not a state a checkbox can
// express honestly.
int mayara_pi::OverlaySel(int canvas) const {
  auto it = m_overlay_sel.find(canvas);
  return it == m_overlay_sel.end() ? kOverlayAll : it->second;
}

// The radars this canvas draws. "All" is every shown radar, which the caller
// then sorts by range so the shorter one nests inside the longer.
std::vector<int> mayara_pi::OverlayRadars(int canvas) const {
  std::vector<int> out;
  if (!m_client) return out;
  const int sel = OverlaySel(canvas);
  if (sel == kOverlayNone) return out;
  for (int i : m_client->ShownRadars())
    if (sel == kOverlayAll || sel == i) out.push_back(i);
  return out;
}

bool mayara_pi::OverlayOnAny() const {
  const int n = GetCanvasCount();
  for (int c = 0; c < (n > 0 ? n : 1); ++c)
    if (OverlayOn(c)) return true;
  return false;
}

void mayara_pi::SetOverlayAll(bool on) {
  const int n = GetCanvasCount();
  m_overlay_sel.clear();
  if (!on)
    for (int c = 0; c < (n > 0 ? n : 1); ++c) m_overlay_sel[c] = kOverlayNone;
  // Every canvas's outer radar may just have changed (or gone away). A stale
  // cached "want" that happens to match the new radar's would wrongly look
  // like Range Auto already did its job on it.
  m_chart_range_last_want.clear();
  SaveConfig();
}

// With two radars nested on one canvas, the inner picture is only useful if it
// is meaningfully shorter than the outer. This keeps it at the settable range
// closest to a quarter of the longer one -- radars accept only the ranges in
// their own schema, so an exact quarter is usually not one of them.
void mayara_pi::SyncAutoRange() {
  if (!m_prefs.nest_range || !m_client) return;
  // Only when some canvas actually nests them; otherwise the two radars are
  // independent pictures and their ranges are the operator's business.
  bool nested = false;
  const int n = GetCanvasCount();
  for (int c = 0; c < (n > 0 ? n : 1); ++c)
    if (OverlaySel(c) == kOverlayAll && OverlayRadars(c).size() > 1)
      nested = true;
  if (!nested) return;

  // A steers B, in the order the radars appear in the menu -- not "whichever is
  // currently longer", which would swap the roles the moment B is ranged out
  // past A and leave the two chasing each other.
  std::vector<int> shown = m_client->ShownRadars();
  if (shown.size() < 2) return;
  const int outer = shown[0], inner = shown[1];

  RadarControls* oc = m_client->ControlsAt(outer);
  RadarControls* ic = m_client->ControlsAt(inner);
  if (!oc || !ic) return;
  const double outer_m = oc->Value("range").value;
  if (outer_m <= 0) return;
  const double want = outer_m / 4.0;

  std::vector<int> vals;
  for (const auto& d : ic->Schema())
    if (d.id == "range") {
      vals = d.validValues;
      break;
    }
  if (vals.empty()) return;
  int best = vals[0];
  for (int v : vals)
    if (std::fabs(v - want) < std::fabs(best - want)) best = v;

  const double cur = ic->Value("range").value;
  if (std::fabs(cur - best) < 1.0) return;  // already there
  m_client->SetControlAt(inner, "range",
                         "{\"value\":" + std::to_string(best) + "}");
}

// The controls on their own, drawn over the chart itself: a real child window
// of the canvas, so it floats above the chart without being a window of its
// own to manage, and it goes away with one click. Clicking the menu entry for
// the canvas it is already on closes it again.
// Let the chart's own zoom drive the radar: the operator zooms once and the
// picture follows. The target is the shortest range the radar offers that
// still covers the chart, so zooming in steps the radar down with it.
// --- Feeding OpenCPN -------------------------------------------------------
// OpenCPN already knows how to draw a heading and a tracked target; what it
// lacks is the radar's version of them. These push NMEA 0183 into its own
// stream, so the radar's heading can drive the chart and its targets land in
// OpenCPN's target list rather than only in our picture.

// $-sentence with the XOR checksum appended. `body` excludes the leading '$'.
static wxString NmeaSentence(const std::string& body) {
  unsigned char sum = 0;
  for (char c : body) sum ^= static_cast<unsigned char>(c);
  return wxString::Format("$%s*%02X\r\n", body.c_str(), sum);
}

// A number with a fixed number of decimals, whatever the locale thinks a
// decimal point is: NMEA says '.', and LC_NUMERIC would happily write ','.
static std::string NmeaNum(double v, int decimals) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
  for (char* p = buf; *p; ++p)
    if (*p == ',') *p = '.';
  return buf;
}

void mayara_pi::FeedHeading() {
  if (!m_feed_heading || !m_client) return;
  // The radar's own heading, not OpenCPN's: feeding its own value back to it
  // would be a loop that says nothing.
  double hdt = 0.0;
  bool have = false;
  for (int i = 0; i < m_client->RadarCount() && !have; ++i) {
    RadarState* st = m_client->StateAt(i);
    if (st && st->Heading(hdt)) have = true;
  }
  // Nothing to say is worth saying once: a radar that reports no heading of
  // its own is the usual reason this feed appears to do nothing.
  if (!have) {
    if (!m_feed_hdt_silent) {
      m_feed_hdt_silent = true;
      Log(1, "HDT feed is on, but no radar reports a heading; nothing sent");
    }
    return;
  }
  m_feed_hdt_silent = false;
  while (hdt < 0) hdt += 360.0;
  while (hdt >= 360.0) hdt -= 360.0;
  const wxString sentence = NmeaSentence("RAHDT," + NmeaNum(hdt, 1) + ",T");
  PushNMEABuffer(sentence);
  // Once a minute: enough to prove it is being sent and what it says, without
  // a line a second. Whether OpenCPN then *uses* it is a question for its
  // source priorities, not for us -- another source may outrank ours.
  if (++m_feed_hdt_count % 60 == 1)
    Log(2, wxString::Format("sent %s (%llu so far)", sentence.Strip(wxString::both),
                            static_cast<unsigned long long>(m_feed_hdt_count)));
}

void mayara_pi::FeedTargets() {
  if (!m_feed_targets || !m_client) return;
  int sent = 0;
  const wxDateTime now = wxDateTime::UNow().ToUTC();
  const std::string stamp = NmeaNum(now.GetHour() * 10000 + now.GetMinute() * 100 +
                                        now.GetSecond() +
                                        now.GetMillisecond() / 1000.0,
                                    2);

  for (int i = 0; i < m_client->RadarCount(); ++i) {
    for (const RadarTarget& t : m_client->TargetsAt(i)) {
      // TTM's target number is two digits, and target ids are not: hand out
      // small numbers and keep them for as long as the target lives, so a
      // target does not change identity under OpenCPN mid-track.
      const std::string key = std::to_string(i) + ":" + std::to_string(t.id);
      auto it = m_ttm_number.find(key);
      if (it == m_ttm_number.end()) {
        if (t.status == RadarTarget::kLost) continue;  // no number to spare
        int n = 0;
        std::set<int> used;
        for (const auto& kv : m_ttm_number) used.insert(kv.second);
        while (n < 100 && used.count(n)) ++n;
        if (n >= 100) continue;  // all 100 in use; drop this one rather than
                                 // steal a number a tracked target is using
        it = m_ttm_number.emplace(key, n).first;
      }
      const int num = it->second;
      if (t.status == RadarTarget::kLost) m_ttm_number.erase(key);

      double brg = t.bearing_deg;
      while (brg < 0) brg += 360.0;
      while (brg >= 360.0) brg -= 360.0;
      const char status = t.status == RadarTarget::kLost      ? 'L'
                          : t.status == RadarTarget::kAcquiring ? 'Q'
                                                              : 'T';
      char nbuf[8];
      std::snprintf(nbuf, sizeof(nbuf), "%02d", num);
      std::string body = std::string("RATTM,") + nbuf;
      body += "," + NmeaNum(t.distance_m / 1852.0, 3);
      body += "," + NmeaNum(brg, 1) + ",T";
      body += "," + (t.has_motion ? NmeaNum(t.speed_kn, 1) : std::string());
      body += "," + (t.has_motion ? NmeaNum(t.course_deg, 1) : std::string());
      body += ",T";
      body += "," + (t.has_danger ? NmeaNum(t.cpa_m / 1852.0, 3) : std::string());
      body += "," + (t.has_danger ? NmeaNum(t.tcpa_s / 60.0, 1) : std::string());
      body += ",N,,";  // speed/distance units, then the (unnamed) target
      body += status;
      body += ",,";  // reference target: none
      body += stamp;
      body += ",";
      body += t.manual ? 'M' : 'A';
      PushNMEABuffer(NmeaSentence(body));
      ++sent;
    }
  }
  if (sent && ++m_feed_ttm_ticks % 60 == 1)
    Log(2, wxString::Format("sent %d TTM sentence(s) this tick", sent));
}

// --- Echo colour profiles --------------------------------------------------
// The four built-ins are rebuilt from code every time, so a later release can
// improve one and every user gets it; only the profiles a user made are stored.
void mayara_pi::LoadPalettes(wxFileConfig* cfg) {
  m_palettes = BuiltinPalettes();
  long count = 0;
  cfg->Read("PaletteCount", &count, 0);
  for (long i = 0; i < count; ++i) {
    wxString line;
    if (!cfg->Read(wxString::Format("Palette%ld", i), &line) || line.IsEmpty())
      continue;
    RadarPalette p;
    if (!PaletteFromString(std::string(line.utf8_str()), &p)) continue;
    // A user profile never shadows a built-in name: the built-in would become
    // unreachable and the list would show the same name twice.
    bool clash = false;
    for (const RadarPalette& b : m_palettes)
      if (b.name == p.name) clash = true;
    if (clash) p.name += " (copy)";
    m_palettes.push_back(p);
  }
  wxString active;
  cfg->Read("PaletteActive", &active, "Standard Mayara");
  m_palette_active = std::string(active.utf8_str());
  // The maker-named profiles were replaced by plain hues; keep a config that
  // selected one pointing at the nearest thing rather than silently resetting.
  if (m_palette_active == "Navico red" || m_palette_active == "Navico yellow")
    m_palette_active = "Yellow";
  else if (m_palette_active == "Garmin")
    m_palette_active = "Green";
  else if (m_palette_active == "Furuno")
    m_palette_active = "Standard Mayara";
}

void mayara_pi::SavePalettes(wxFileConfig* cfg) {
  long n = 0;
  for (const RadarPalette& p : m_palettes) {
    if (p.builtin) continue;
    cfg->Write(wxString::Format("Palette%ld", n),
               wxString::FromUTF8(PaletteToString(p).c_str()));
    ++n;
  }
  cfg->Write("PaletteCount", n);
  cfg->Write("PaletteActive", wxString::FromUTF8(m_palette_active.c_str()));
}

const RadarPalette& mayara_pi::ActivePalette() const {
  for (const RadarPalette& p : m_palettes)
    if (p.name == m_palette_active) return p;
  return m_palettes.front();  // the built-ins are always there
}

void mayara_pi::ApplyPalette() {
  if (!m_client) return;
  m_client->SetPalette(ActivePalette());
  // The pictures redraw on their own timer; the chart overlay only when the
  // chart does, and a colour change is not something it would notice.
  for (MayaraPpiWindow* win : m_windows)
    if (win) win->Refresh(false);
  if (wxWindow* c = GetOCPNCanvasWindow()) c->Refresh(false);
}

// --- Diagnostics -----------------------------------------------------------

static int64_t DiagNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Heading, in the order the operator asked for it. Returning false is a real
// answer: without a heading the picture cannot be laid on the chart at all,
// and drawing it at 0 degrees would be a confident lie.
bool mayara_pi::ResolveHeading(int radar, double* deg, wxString* source) const {
  auto give = [&](double d, const wxString& from) {
    while (d < 0) d += 360.0;
    while (d >= 360.0) d -= 360.0;
    if (deg) *deg = d;
    if (source) *source = from;
    return true;
  };

  // OpenCPN's, if it is a real number and has not gone stale.
  if (m_diag.heading_source != Diagnostics::kRadarOnly && m_nav.has_hdt) {
    const int64_t age = DiagNowMs() - m_hdt_ms;
    if (m_diag.heading_timeout_s <= 0 ||
        age <= m_diag.heading_timeout_s * 1000)
      return give(m_nav.hdt, _("OpenCPN"));
  }

  // The radar's own, derived from the bearing stamped into its spokes.
  if (m_diag.heading_source != Diagnostics::kOpenCpnOnly && m_client) {
    const int first = radar >= 0 ? radar : 0;
    const int last = radar >= 0 ? radar : m_client->RadarCount() - 1;
    for (int i = first; i <= last; ++i) {
      RadarState* st = m_client->StateAt(i);
      double h = 0.0;
      if (!st || !st->Heading(h)) continue;
      const int64_t age = st->HeadingAgeMs();
      if (m_diag.heading_timeout_s > 0 && age >= 0 &&
          age > m_diag.heading_timeout_s * 1000)
        continue;
      return give(h, _("radar"));
    }
  }

  // Course over ground is not heading -- it differs by leeway and set -- so it
  // is only ever used when asked for, and it says so.
  if (m_diag.cog_as_heading && m_nav.has_cog)
    return give(m_nav.cog, _("COG"));

  return false;
}

bool mayara_pi::ResolvePosition(int radar, double* lat, double* lon,
                                wxString* source) const {
  if (m_nav.valid) {
    if (lat) *lat = m_nav.lat;
    if (lon) *lon = m_nav.lon;
    if (source) *source = _("OpenCPN");
    return true;
  }
  // The radar stamps its own position into the spoke data on sets that know
  // it, which is what makes the overlay work on a boat where OpenCPN has no
  // fix of its own.
  if (m_client) {
    const int first = radar >= 0 ? radar : 0;
    const int last = radar >= 0 ? radar : m_client->RadarCount() - 1;
    for (int i = first; i <= last; ++i) {
      RadarState* st = m_client->StateAt(i);
      double a = 0.0, o = 0.0;
      if (st && st->Position(a, o)) {
        if (lat) *lat = a;
        if (lon) *lon = o;
        if (source) *source = _("radar");
        return true;
      }
    }
  }
  return false;
}

// Goes to OpenCPN's own log, which is where anyone debugging a plugin already
// looks. Off by default: a line per second per radar is noise until the moment
// it is the only way to see what happened.
void mayara_pi::Log(int level, const wxString& msg) const {
  if (level > m_diag.log_level) return;
  wxLogMessage("mayara_pi: %s", msg);
}

// What the plugin is set to do, written once when logging is turned on so a
// log sent by a user explains itself without a second round trip.
void mayara_pi::LogSettings() const {
  static const char* kSources[] = {"auto", "OpenCPN only", "radar only"};
  Log(2, wxString::Format(
             "settings: heading source %s (timeout %ds, COG fallback %s), "
             "palette \"%s\", overlay alpha %d%%, nest second radar %s, "
             "feed HDT %s, feed TTM %s",
             kSources[m_diag.heading_source], m_diag.heading_timeout_s,
             m_diag.cog_as_heading ? "on" : "off",
             wxString::FromUTF8(m_palette_active.c_str()),
             m_prefs.overlay_alpha,
             m_prefs.nest_range ? "on" : "off", m_feed_heading ? "on" : "off",
             m_feed_targets ? "on" : "off"));
}


void mayara_pi::SyncChartRange() {
  if (!m_client) return;
  for (const auto& kv : m_canvas_radius_m) {
    const std::vector<int> radars = OverlayRadars(kv.first);
    if (radars.empty() || kv.second <= 0) continue;
    // Only the outer radar: a nested second one is steered by that one.
    const int idx = radars.front();
    // Per-radar: a detail radar overlaid on the chart can follow it while
    // another radar (kept at a fixed long range for weather, say) is left
    // alone even though it never appears on any canvas.
    if (!RangeAutoFor(m_client->RadarId(idx))) continue;
    RadarControls* c = m_client->ControlsAt(idx);
    if (!c) continue;
    std::vector<int> vals;
    for (const auto& d : c->Schema())
      if (d.id == "range") {
        vals = d.validValues;
        break;
      }
    if (vals.empty()) continue;
    int want = 0;
    for (int v : vals)
      if (v >= kv.second && (want == 0 || v < want)) want = v;
    if (want == 0)  // chart wider than the radar reaches: use its longest
      for (int v : vals) want = std::max(want, v);

    // Act only when this canvas's own desired value has changed, not on
    // every heartbeat tick. Comparing against the control's live value (as
    // this used to) raced two canvases sharing a radar: SetControlAt is
    // async, so neither canvas's check would see the other's just-sent value
    // yet, and both kept re-sending their own answer every tick -- the range
    // never settled. Tracking our own last ask, per canvas, breaks that: the
    // last canvas to actually change scale wins, and nothing repeats after.
    auto it = m_chart_range_last_want.find(kv.first);
    if (it != m_chart_range_last_want.end() && it->second == want) continue;
    m_chart_range_last_want[kv.first] = want;
    m_client->SetControlAt(idx, "range",
                           "{\"value\":" + std::to_string(want) + "}");
  }
}

void mayara_pi::ShowRadarMenu(int canvas) {
  const int was = m_chart_menu ? m_chart_menu_canvas : -1;
  DestroyChartMenu();
  if (was == canvas) return;  // second click on the same canvas: toggle off
  if (!m_client || m_client->RadarCount() == 0) return;

  wxWindow* cw = GetCanvasByIndex(canvas);
  if (!cw) cw = GetOCPNCanvasWindow();
  if (!cw) return;

  // The menu is for the radar this canvas overlays. With both nested, the
  // inner one is held at a quarter of the outer's range by SyncAutoRange, so
  // the outer (longest range) is the one the operator is actually driving.
  // Menu order is the outer first, the same contract SyncAutoRange uses;
  // spoke range decides only once every overlay radar has reported one,
  // since OverlayItems leaves out those that have not and a lone inner
  // radar with spokes would otherwise pass for the outer.
  int radar = m_client->ActiveIndex();
  const std::vector<int> radars = OverlayRadars(canvas);
  if (!radars.empty()) {
    radar = radars.front();
    const std::vector<OverlayItem> items = OverlayItems(canvas);
    if (items.size() == radars.size()) radar = items.front().idx;
  }
  auto* p = new ControlsPanel(cw, m_client.get(), radar, _("Radar"));
  m_chart_menu = p;
  m_chart_menu_canvas = canvas;
  // Where this canvas's menu was last left, if anywhere -- otherwise the
  // auto-fit corner/size, same as a canvas opening it for the first time.
  const auto saved = m_chart_menu_rect.find(canvas);
  if (saved != m_chart_menu_rect.end()) {
    p->SetSize(saved->second);
    m_chart_menu_user_moved = true;
    m_chart_menu_user_sized = true;
  } else {
    m_chart_menu_user_moved = false;
    m_chart_menu_user_sized = false;
  }

  std::vector<int> all;
  for (int i = 0; i < m_client->RadarCount(); ++i) all.push_back(i);
  p->SetRadarList(all);
  p->ApplyTheme(ThemeFor(m_color_scheme, m_menu_font_pt));

  // Destroying a panel from inside its own button handler would unwind the
  // handler's own window, so let the event finish first.
  p->SetCloseCallback([this]() {
    if (m_parent_window)
      m_parent_window->CallAfter([this]() { DestroyChartMenu(); });
  });
  p->SetSettingsCallback([this]() { ShowSettings(m_parent_window); });
  p->SetViewControls([this]() { return OverlayOnAny(); },
                     [this](bool on) {
                       SetOverlayAll(on);
                       GetOCPNCanvasWindow()->Refresh(false);
                     },
                     [this]() { return AnyWindowShown(); },
                     [this](bool show) {
                       if (show) {
                         RaisePpiWindows();
                       } else {
                         m_windows_visible = false;
                         for (MayaraPpiWindow* w : m_windows)
                           if (w) w->ShowWindow(false);
                         SetToolbarItemState(m_tool_id, false);
                       }
                     });
  p->SetOrientationControl(
      [this, p]() { return OrientationFor(m_client->RadarId(p->RadarIndex())); },
      [this, p](int o) {
        SetOrientationFor(m_client->RadarId(p->RadarIndex()), o);
      });
  p->SetThresholdControl(
      [this, p]() { return ThresholdFor(m_client->RadarId(p->RadarIndex())); },
      [this, p](int l) {
        SetThresholdFor(m_client->RadarId(p->RadarIndex()), l);
      });
  p->SetRangeAutoControl(
      [this, p]() { return RadarInOverlay(p->RadarIndex()); },
      [this, p]() {
        return m_client && RangeAutoFor(m_client->RadarId(p->RadarIndex()));
      },
      [this, p](bool on) {
        if (m_client) SetRangeAutoFor(m_client->RadarId(p->RadarIndex()), on);
      });
#ifndef __ANDROID__  // no docking there (see LoadConfig)
  p->SetDockControl([this]() { return m_docked; },
                    [this](bool on) {
                      if (on == m_docked) return;
                      m_docked = on;
                      SaveConfig();
                      if (m_parent_window)
                        m_parent_window->CallAfter([this]() { RebuildWindows(); });
                    });
#endif
  p->SetPrefsControl([this]() { return m_prefs; },
                     [this](const PpiPrefs& q) {
                       m_prefs = q;
                       SaveConfig();
                       for (MayaraPpiWindow* w : m_windows)
                         if (w) w->ApplyPrefs();
                       GetOCPNCanvasWindow()->Refresh(false);
                     });
  // Guard zones can still be edited from here; there is no picture to drag
  // handles on, so this edit is the panel's own and is drawn on the chart.
  p->SetZoneEditHandlers(
      [this]() { return m_chart_zone; },
      [this](const ZoneEdit& z, bool commit) {
        m_chart_zone = z;
        if (commit && z.active && m_client) {
          char buf[256];
          std::snprintf(buf, sizeof(buf),
                        "{\"value\":%s,\"endValue\":%s,\"startDistance\":%s,"
                        "\"endDistance\":%s,\"enabled\":true}",
                        JsonNum(z.start_rad).c_str(), JsonNum(z.end_rad).c_str(),
                        JsonNum(z.start_m).c_str(), JsonNum(z.end_m).c_str());
          m_client->SetControlAt(z.radar_index, z.id, buf);
        }
        if (m_chart_menu) m_chart_menu->SyncNow();
        GetOCPNCanvasWindow()->Refresh(false);
      });

  // Draggable by its title bar, resizable via the corner grip -- otherwise
  // this is a fixed-size, fixed-position child of the chart canvas, not a
  // real window, so it has no title bar or resize border of its own.
  p->SetFreeFloatHandlers(
      [this](int dx, int dy) {
        if (!m_chart_menu) return;
        wxWindow* cw = m_chart_menu->GetParent();
        if (!cw) return;
        const wxSize cs = cw->GetClientSize();
        const wxSize sz = m_chart_menu->GetSize();
        wxPoint pos = m_chart_menu->GetPosition();
        pos.x = std::clamp(pos.x + dx, 0, std::max(0, cs.x - sz.x));
        pos.y = std::clamp(pos.y + dy, 0, std::max(0, cs.y - sz.y));
        m_chart_menu->SetPosition(pos);
        m_chart_menu_user_moved = true;
        m_chart_menu_rect[m_chart_menu_canvas] =
            wxRect(pos, m_chart_menu->GetSize());
      },
      [this](int dw, int dh) {
        if (!m_chart_menu) return;
        wxWindow* cw = m_chart_menu->GetParent();
        if (!cw) return;
        const wxSize cs = cw->GetClientSize();
        const wxPoint pos = m_chart_menu->GetPosition();
        wxSize sz = m_chart_menu->GetSize();
        sz.x = std::clamp(sz.x + dw, 240, std::max(240, cs.x - pos.x));
        sz.y = std::clamp(sz.y + dh, 200, std::max(200, cs.y - pos.y));
        m_chart_menu->SetSize(sz);
        m_chart_menu->Layout();
        m_chart_menu->FitInside();
        m_chart_menu_user_sized = true;
        m_chart_menu_rect[m_chart_menu_canvas] = wxRect(pos, sz);
      });

  // Top-left, clear of the chart bar along the bottom. Height is capped to the
  // canvas so a long control list scrolls rather than running off the chart --
  // and the scrollbar is kept permanently, both because a panel that can be
  // scrolled should say so, and because a bar that comes and goes reflows the
  // controls under the pointer.
  // The canvas owns its children, so a canvas that goes away (a layout change,
  // shutdown) takes the panel with it. Notice, rather than keep a dead pointer.
  p->Bind(wxEVT_DESTROY, [this](wxWindowDestroyEvent& e) {
    if (e.GetWindow() == m_chart_menu) {
      // The canvas taking the panel with it bypasses DestroyChartMenu(), so
      // its own save (below) never runs -- do it here too, or a moved/sized
      // menu whose canvas disappears (layout change, shutdown) loses that.
      if (m_chart_menu_user_moved || m_chart_menu_user_sized) SaveConfig();
      m_chart_menu = nullptr;
      m_chart_menu_canvas = -1;
    }
    e.Skip();
  });
  FitChartMenu();
#ifdef __WXMSW__
  // wxMSW never sets WS_CLIPSIBLINGS -- see wxWidgets src/msw/window.cpp, which
  // states overlapping windows are officially unsupported. This panel is a
  // sibling of glChartCanvas (a child of ChartCanvas, like us), and the GL
  // canvas repaints the whole chart continuously, so without the style it paints
  // straight over the panel: it draws once, is erased, and only the widgets that
  // refresh themselves reappear. Give every sibling the style, this panel too.
  for (wxWindow* sib : cw->GetChildren()) {
    if (!sib || !sib->GetHandle()) continue;
    HWND h = static_cast<HWND>(sib->GetHandle());
    ::SetWindowLong(h, GWL_STYLE,
                    ::GetWindowLong(h, GWL_STYLE) | WS_CLIPSIBLINGS);
  }
#endif
  p->Show();
  p->Raise();
}

// The panel builds itself from the schema on its own timer, so at this point
// it holds a "waiting for radar" placeholder and knows nothing about how wide
// it wants to be. Size it to the canvas now and keep following it: full height,
// because a control list is always longer than the room for it, and the wider
// of its own idea and a readable minimum. Once the user has dragged or resized
// it by hand (SetFreeFloatHandlers), that axis is theirs until the menu is
// next reopened -- this only re-clamps it back onto a canvas that shrank.
void mayara_pi::FitChartMenu() {
  if (!m_chart_menu) return;
  wxWindow* cw = m_chart_menu->GetParent();
  if (!cw) return;
  const wxSize cs = cw->GetClientSize();

  int w, h;
  if (m_chart_menu_user_sized) {
    const wxSize cur = m_chart_menu->GetSize();
    w = cur.x;
    h = cur.y;
  } else {
    const wxSize best = m_chart_menu->GetEffectiveMinSize();  // gutter included
    int want_w = std::max(320, best.x);
#ifdef __WXMSW__
    // Room for the native vertical scrollbar, outside the client area.
    want_w += wxSystemSettings::GetMetric(wxSYS_VSCROLL_X, m_chart_menu);
#endif
    w = want_w;
    // As tall as it needs, never taller than the chart: a panel sized to the
    // canvas is mostly empty, and one sized to a placeholder scrolls
    // everything real off the bottom.
    h = std::max(240, best.y);
  }
  w = std::min(w, std::max(240, cs.x - 2 * kChartMenuMargin));
  h = std::min(h, std::max(200, cs.y - 2 * kChartMenuMargin));

  int x, y;
  if (m_chart_menu_user_moved) {
    const wxPoint cur = m_chart_menu->GetPosition();
    x = cur.x;
    y = cur.y;
  } else {
    x = kChartMenuMargin;
    y = kChartMenuMargin;
  }
  x = std::clamp(x, 0, std::max(0, cs.x - w));
  y = std::clamp(y, 0, std::max(0, cs.y - h));

  if (m_chart_menu->GetSize() == wxSize(w, h) &&
      m_chart_menu->GetPosition() == wxPoint(x, y))
    return;
  m_chart_menu->SetSize(x, y, w, h);
  m_chart_menu->Layout();
  m_chart_menu->FitInside();  // virtual size from the content: the bar's range
}

void mayara_pi::DestroyChartMenu() {
  if (!m_chart_menu) return;
  ControlsPanel* p = m_chart_menu;  // clear first: Destroy() is deferred
  m_chart_menu = nullptr;
  m_chart_menu_canvas = -1;
  p->Destroy();
  // m_chart_menu_rect is already current -- every drag/resize wrote straight
  // into it -- so closing is exactly when there is something new to persist.
  if (m_chart_menu_user_moved || m_chart_menu_user_sized) SaveConfig();
}

void mayara_pi::RaisePpiWindows() {
  if (m_windows.empty()) RebuildWindows();
  m_windows_visible = true;
  // Each window's own last shown/hidden state, when available -- a blanket
  // show would bring back a window the user closed on its own along with
  // the rest of the group. But this is an explicit "show the PPI" action:
  // if every window individually saved as hidden, honouring that literally
  // would show nothing at all and leave the very button that asked for this
  // with nothing left to do next time either -- fall back to showing
  // everything rather than restore into a dead end.
  if (!RestoreWindowShown() || !AnyWindowShown())
    for (MayaraPpiWindow* win : m_windows)
      if (win) win->ShowWindow(true);
  for (MayaraPpiWindow* win : m_windows)
    if (win && win->IsWindowShown()) {
      if (wxFrame* f = win->HostFrame()) f->Raise();
    }
  SetToolbarItemState(m_tool_id, true);
}

#if MAYARA_LOCAL_SERVER
void mayara_pi::SyncLocalServerUrl() {
  if (!m_client) return;
  const bool use_local = m_server && m_server->Enabled() &&
                         m_server->Installed();
  m_client->SetLocalUrl(use_local ? MayaraServer::LocalUrl() : std::string());
}

// "Run it here" can be switched off from more than one place -- the Settings
// dialog, and the search dialog's embedded MayaraServerPanel -- so both call
// this rather than one of them repeating the cleanup. Without it, the
// address remembered for a fast reconnect stays the loopback one of a server
// we just stopped: every future session tries -- and fails against -- a
// server that was deliberately turned off, before it falls through to real
// discovery.
void mayara_pi::ForgetLocalServerIfDisabled() {
  if (!m_server || m_server->Enabled()) return;
  if (m_saved_server_url != MayaraServer::LocalUrl()) return;
  m_saved_server_url.clear();
  if (m_client) m_client->SetRememberedUrl("");
  SaveConfig();
}
#endif

// The Signal K server OpenCPN is itself set up to talk to, if any. mayara is
// commonly installed as a Signal K plugin on the same box, so an existing
// connection is a good guess at where to find it -- and it works on networks
// where mDNS does not.
//
// Read straight from OpenCPN's config: connections are a '|'-separated list of
// ';'-separated ConnectionParams, and there is no plugin API for them. Only the
// leading fields are needed, so extra trailing fields in future versions are
// harmless. Field 23 is OpenCPN's own Signal K auth token; deliberately not
// touched, since another component's credential is not ours to reuse.
// The server detects guard-zone breaches and publishes them; this turns a new
// one into an OpenCPN notification, which is where the operator already looks
// for alerts -- rather than a dialog of our own that has to be dismissed.
void mayara_pi::PollGuardAlarms() {
  if (!m_client) return;
  if (!m_client->Connected()) {
    // Stop() clears the radar list but not the last-seen alarm snapshot, so
    // Alarms() would otherwise keep reporting whatever was active when the
    // connection dropped. Drop it and re-seed silently on reconnect, rather
    // than risk a stale or reshuffled alarm reading as freshly raised.
    m_alarms_raised.clear();
    m_alarms_seeded = false;
    return;
  }
  if (!m_alarms_seeded) {
    for (const auto& a : m_client->Alarms())
      if (a.active)
        m_alarms_raised[a.radar_id + "/" + std::to_string(a.zone)] = a.message;
    m_alarms_seeded = true;
    return;
  }
  for (const auto& a : m_client->Alarms()) {
    const std::string key = a.radar_id + "/" + std::to_string(a.zone);
    auto it = m_alarms_raised.find(key);
    if (a.active) {
      // The server sends a fresh delta per target, not just on the zone's
      // first bogey, so a second vessel entering an already-alarming zone
      // is still announced -- its message names the new target. Notify
      // again whenever that message changes, not only on the inactive ->
      // active edge, or every target after the first goes unannounced.
      if (it == m_alarms_raised.end() || it->second != a.message) {
        const std::string msg =
            a.message.empty()
                ? "Radar guard zone " + std::to_string(a.zone) + ": target"
                : a.message;
        RaiseNotification(PI_NotificationSeverity::PI_kWarning, msg);
        PlayGuardAlarmSound();
        m_alarms_raised[key] = a.message;
      }
    } else if (it != m_alarms_raised.end()) {
      // Let it be raised again next time the zone trips.
      m_alarms_raised.erase(it);
    }
  }
}

// OpenCPN's own notification icon proved too easy to miss in practice: it
// carries no sound of its own, and nothing else in a chartplotter's usual
// layout draws the eye to it. Play data/alarm.wav -- radar_pi's own guard-
// zone alarm, carried over as-is since users already know that voice --
// once per newly-raised alarm. Installed by the FE2 template's own "data/"
// convention (PluginInstall.cmake), found the same way at runtime via
// GetPluginDataDir. Silently does nothing if the file cannot be found (e.g.
// a dev build run straight from the build directory, never installed).
void mayara_pi::PlayGuardAlarmSound() {
  if (!m_guard_alarm_sound) return;
  const wxString dir = GetPluginDataDir(PLUGIN_PACKAGE_NAME);
  if (dir.IsEmpty()) return;
  wxString path = dir + wxFileName::GetPathSeparator() + "data" +
                 wxFileName::GetPathSeparator() + "alarm.wav";
  if (!wxFileExists(path)) return;
  PlugInPlaySoundEx(path);
}

// data/CHANGELOG.md ships and is found the same way as alarm.wav above, kept
// in sync with the repo root's own CHANGELOG.md by the release/changelog CI
// workflows -- so what a build shows is exactly what that build contains,
// unlike a live fetch from GitHub, which would leak in changes the user
// does not have yet. Rendered fresh on every click rather than once at
// install time: cheap, and it means an edited CHANGELOG.md (a dev build)
// shows up without a separate build step.
void mayara_pi::OpenChangelog(wxWindow* parent) {
  const wxString dir = GetPluginDataDir(PLUGIN_PACKAGE_NAME);
  const wxString src = dir.IsEmpty() ? wxString()
                                     : dir + wxFileName::GetPathSeparator() +
                                           "data" +
                                           wxFileName::GetPathSeparator() +
                                           "CHANGELOG.md";
  if (src.IsEmpty() || !wxFileExists(src)) {
    wxMessageBox(_("No changelog is available in this build."), _("Mayara"),
                wxOK | wxICON_INFORMATION, parent);
    return;
  }
  wxString markdown;
  wxFFile in(src, "rb");
  if (!in.IsOpened() || !in.ReadAll(&markdown, wxConvUTF8)) {
    wxMessageBox(wxString::Format(_("Cannot read %s."), src), _("Mayara"),
                wxOK | wxICON_WARNING, parent);
    return;
  }

#if MAYARA_LOCAL_SERVER
  const wxString out_dir = m_server ? m_server->InstallDir() : wxString();
#else
  const wxString out_dir;  // no server install folder to put it in
#endif
  if (out_dir.IsEmpty()) {
    wxMessageBox(_("Nowhere writable was found for the changelog page."),
                _("Mayara"), wxOK | wxICON_WARNING, parent);
    return;
  }
  // The per-user fallback InstallDir() can name (mayara-server never
  // downloaded here yet) may not exist on disk yet -- wxFFile does not
  // create missing parent directories.
  wxFileName::Mkdir(out_dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
  const wxString out_path =
      out_dir + wxFileName::GetPathSeparator() + "changelog.html";
  wxFFile out(out_path, "wb");
  if (!out.IsOpened() ||
      !out.Write(ChangelogPage(ChangelogMarkdownToHtml(markdown)),
                wxConvUTF8)) {
    wxMessageBox(wxString::Format(_("Cannot write %s."), out_path),
                _("Mayara"), wxOK | wxICON_WARNING, parent);
    return;
  }
  out.Close();
  if (!wxLaunchDefaultApplication(out_path))
    wxMessageBox(
        wxString::Format(_("Cannot open the changelog. It is here:\n\n%s"),
                        out_path),
        _("Mayara"), wxOK | wxICON_INFORMATION, parent);
}

std::string mayara_pi::OpenCpnSignalKUrl() const {
  wxFileConfig* cfg = GetOCPNConfigObject();
  if (!cfg) return "";
  cfg->SetPath("/Settings/NMEADataSource");
  wxString all;
  if (!cfg->Read("DataConnections", &all) || all.IsEmpty()) return "";

  wxStringTokenizer conns(all, "|");
  while (conns.HasMoreTokens()) {
    const wxArrayString f = wxStringTokenize(conns.GetNextToken(), ";",
                                             wxTOKEN_RET_EMPTY_ALL);
    if (f.GetCount() < 18) continue;
    const long type = wxAtoi(f[0]);      // ConnectionType: 1 = NETWORK
    const long proto = wxAtoi(f[1]);     // NetworkProtocol: 3 = SIGNALK
    const bool enabled = wxAtoi(f[17]) != 0;
    if (type != 1 || proto != 3 || !enabled) continue;
    wxString host = f[2];
    host.Trim().Trim(false);
    if (host.IsEmpty()) continue;
    const long port = wxAtoi(f[3]);
    wxString url = host;
    if (!url.StartsWith("http://") && !url.StartsWith("https://"))
      url = "http://" + url;
    if (port > 0) url += wxString::Format(":%ld", port);
    return std::string(url.mb_str());
  }
  return "";
}

#if MAYARA_LOCAL_SERVER
// A newer mayara-server than the one we installed: ask once per release, then
// leave it to the Settings dialog. Never asked when offline (there is no
// release to compare against), not before OpenCPN has finished starting, and
// never while one of our own dialogs is already up.
void mayara_pi::MaybeOfferServerUpdate() {
  if (!m_ocpn_started || m_search_dialog || m_no_radar_notice_open) return;
  if (!m_server || !m_server->UpdateAvailable()) return;
  const std::string tag = m_server->Latest().tag;
  if (tag.empty() || tag == m_update_declined) return;
  m_update_declined = tag;  // asked; don't ask again for this release
  SaveConfig();
  const wxString msg = wxString::Format(
      _("A newer mayara-server is available.\n\n"
        "Installed: %s\nAvailable: %s\n\nDownload and install it now?"),
      m_server->InstalledVersion(), wxString::FromUTF8(tag.c_str()));
  if (wxMessageBox(msg, _("Mayara"), wxYES_NO | wxICON_QUESTION,
                   m_parent_window) != wxYES)
    return;
  wxString error;
  if (!m_server->DownloadAndInstall(m_parent_window, &error) &&
      !error.IsEmpty())
    wxMessageBox(error, _("Mayara"), wxOK | wxICON_WARNING, m_parent_window);
  SyncLocalServerUrl();
}
#endif

#if MAYARA_LOCAL_SERVER
// OpenCPN calls SetPositionFixEx once a second whether or not it has a fix, so
// this is the clock for both own ship and AIS. Only to a server of our own:
// one on the network has its own sources, and sending there would make this
// OpenCPN a navigation source for every chart plotter on board.
void mayara_pi::ForwardNavToServer(const PlugIn_Position_Fix_Ex& pfix) {
  const bool on = m_client && m_server && m_server->Running() &&
                  m_client->ConnectedUrl() == MayaraServer::LocalUrl() &&
                  mayara::ServerTakesParentNav(m_client->ServerVersion());
  if (on != m_nav_fwd_on) {
    m_nav_fwd_on = on;
    Log(1, on ? "passing OpenCPN's navigation and AIS on to the local server"
              : "not passing OpenCPN's navigation on");
    // A server we start talking to again has to be told everything afresh.
    m_own_ship_fwd = mayara::OwnShipForwarder();
    m_ais_fwd = mayara::AisForwarder();
  }
  if (!on) return;

  const mayara::OwnShipFix fix{pfix.Lat, pfix.Lon, pfix.Cog,
                               pfix.Sog, pfix.Var, pfix.Hdt,
                               static_cast<int64_t>(pfix.FixTime)};
  // With "Send heading to OpenCPN" on, OpenCPN's heading is the radar's own.
  const int64_t now_ms = DiagNowMs();
  // Built even while the stream is closed, so the forwarder knows when
  // OpenCPN last had each value.
  const std::string own = m_own_ship_fwd.Delta(fix, !m_feed_heading, now_ms);
  // While the stream reconnects (by itself) nothing is sent and nothing
  // forgotten. The server may have restarted meanwhile, so after every
  // reconnect it is told about every vessel again; own ship is sent every
  // second anyway.
  if (!m_client->ControlOpen()) return;
  const unsigned openings = m_client->ControlOpenings();
  if (openings != m_nav_stream_openings) {
    m_nav_stream_openings = openings;
    m_ais_fwd = mayara::AisForwarder();
  }
  if (own.empty() || m_client->SendDelta(own)) m_own_ship_fwd.Commit();

  std::vector<mayara::AisReport> reports;
  if (ArrayOfPlugIn_AIS_Targets* arr = GetAISTargetArray()) {
    for (size_t i = 0; i < arr->GetCount(); ++i) {
      PlugIn_AIS_Target* t = arr->Item(i);
      if (!t) continue;
      reports.push_back({t->MMSI, t->Class, t->Lat, t->Lon, t->COG, t->SOG,
                         t->HDG, std::string(t->ShipName)});
      delete t;  // core allocates fresh copies per call
    }
    delete arr;
  }
  bool sent = true;
  for (const std::string& d : m_ais_fwd.Deltas(reports, now_ms))
    sent = sent && m_client->SendDelta(d);
  if (sent) m_ais_fwd.Commit();
}
#endif

// Shown when no radar is found (first boot or after ~10 s): explain the search,
// let the user point us at a Signal K (:3000) or Mayara (:6502) server, and --
// when github.com is reachable and publishes a binary for this platform --
// offer to run a mayara-server here instead.
void mayara_pi::ShowSearchDialog() {
  if (m_search_dialog) return;
  auto* dlg = new wxDialog(m_parent_window, wxID_ANY, _("Looking for Mayara"),
                           wxDefaultPosition, wxDefaultSize,
                           wxDEFAULT_DIALOG_STYLE);
  m_search_dialog = dlg;
  auto* top = new wxBoxSizer(wxVERTICAL);
  // First what the plugin needs at all: without it, a box asking for an
  // address is the first anyone hears of a server, and it reads as if the
  // plugin is broken rather than missing its other half.
  auto* intro = new wxStaticText(
      dlg, wxID_ANY,
#if MAYARA_LOCAL_SERVER
      _("This plugin does not talk to the radar itself. It shows the radar "
        "from mayara-server, or from a Signal K server with mayara-server, "
        "running on a computer on the boat's network: a Raspberry Pi or a "
        "laptop wired to the radar, for example, or this computer (see "
        "below).\n\n"
        "Looking for one on the network now. If it isn't found, enter its "
        "address below."));
#else
      _("This plugin does not talk to the radar itself. It shows the radar "
        "from mayara-server, or from a Signal K server with mayara-server, "
        "running on another computer on the boat's network: a Raspberry Pi "
        "or a laptop wired to the radar, for example. It cannot run on this "
        "device.\n\n"
        "Looking for one on the network now. If it isn't found, enter its "
        "address below."));
#endif
  WrapLabel(intro, 400);
  top->Add(intro, 0, wxALL, 12);

  auto* row = new wxBoxSizer(wxHORIZONTAL);
  row->Add(new wxStaticText(dlg, wxID_ANY, _("Host / IP:")), 0,
           wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  auto* host = new wxTextCtrl(dlg, wxID_ANY, wxEmptyString, wxDefaultPosition,
                              DipOf(dlg, wxSize(220, -1)));
  row->Add(host, 1, wxALIGN_CENTER_VERTICAL);
  top->Add(row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

  wxString types[2] = {_("Signal K server (port 3000)"),
                       _("Mayara server (port 6502)")};
  auto* type = new wxRadioBox(dlg, wxID_ANY, _("Server type"),
                              wxDefaultPosition, wxDefaultSize, 2, types, 1,
                              wxRA_SPECIFY_COLS);
  top->Add(type, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);

  auto* status = new wxStaticText(dlg, wxID_ANY, _("Still searching..."));
  top->Add(status, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);

#if MAYARA_LOCAL_SERVER
  // The local-server offer, with the "prefer Signal K" advice above the button
  // so there is no need for a second "are you sure?" dialog.
  auto* local = new MayaraServerPanel(dlg, m_server.get(), [this]() {
    if (m_search_dialog) {
      m_search_dialog->Layout();
      m_search_dialog->Fit();
    }
    SyncLocalServerUrl();
    ForgetLocalServerIfDisabled();
  });
  top->Add(local, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
#endif

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  auto* connect = new wxButton(dlg, wxID_ANY, _("Connect"));
  auto* keep = new wxButton(dlg, wxID_ANY, _("Keep searching"));
  btns->AddStretchSpacer();
  btns->Add(keep, 0, wxRIGHT, 8);
  btns->Add(connect, 0);
  top->Add(btns, 0, wxEXPAND | wxALL, 12);
  dlg->SetSizerAndFit(top);

  connect->Bind(wxEVT_BUTTON, [this, host, type, status](wxCommandEvent&) {
    wxString h = host->GetValue().Trim().Trim(false);
    if (h.IsEmpty()) {
      status->SetLabel(_("Please enter a host name or IP address."));
      return;
    }
    const int port = type->GetSelection() == 1 ? 6502 : 3000;
    const wxString url = wxString::Format("http://%s:%d", h, port);
    if (m_client) m_client->SetServerUrl(std::string(url.mb_str()));
    status->SetLabel(wxString::Format(_("Connecting to %s..."), url));
  });
  auto close = [this](wxEvent&) {
    m_search_dismissed = true;
    if (m_search_dialog) {
      m_search_dialog->Destroy();
      m_search_dialog = nullptr;
    }
  };
  keep->Bind(wxEVT_BUTTON, close);
  dlg->Bind(wxEVT_CLOSE_WINDOW, close);
  dlg->Show();
}

// Shown when mayara-server answered but listed no radars, for ~10 s straight.
// mayara-server's own GUI already has the brand-specific "why can't it find
// my radar" guidance (Furuno/Garmin IP ranges, Raymarine needing an MFD for
// DHCP, ...); this just points at it rather than duplicating any of that here.
//
// Only when there is a GUI to point at, though. The radar API can answer from
// a Signal K server on :3000 while mayara-server's GUI (:6502) is not up at
// all, and the client has already been out to check -- an unreachable link is
// worse than none, so without one this is just the bad news and a Dismiss.
void mayara_pi::ShowNoRadarNotice(const std::string& server_url,
                                  const std::string& help_url) {
  if (m_no_radar_notice_open) return;
  m_no_radar_notice_open = true;
  const wxString url = wxString::FromUTF8(help_url.c_str());
  auto* dlg = new wxDialog(m_parent_window, wxID_ANY, _("No Radar Found"),
                           wxDefaultPosition, wxDefaultSize,
                           wxDEFAULT_DIALOG_STYLE);
  auto* top = new wxBoxSizer(wxVERTICAL);
  auto* msg = new wxStaticText(
      dlg, wxID_ANY,
      url.IsEmpty()
          ? wxString::Format(
                _("No radar found by mayara.\n\nThe server at %s is not "
                  "reporting a radar."),
                wxString::FromUTF8(server_url.c_str()))
          : wxString(_("No radar found by mayara -- I recommend you open the "
                       "following link to investigate why:")));
  WrapLabel(msg, 400);
  top->Add(msg, 0, wxALL, 12);
  if (!url.IsEmpty()) {
    auto* link = new wxHyperlinkCtrl(dlg, wxID_ANY, url, url);
    // The stock hyperlink blue is unreadable against OpenCPN's dark dialogs;
    // same colour visited or not, so it does not fade to something worse
    // after the first click.
    link->SetNormalColour(wxColour(120, 180, 255));
    link->SetVisitedColour(wxColour(120, 180, 255));
    top->Add(link, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  auto* close_btn = new wxButton(dlg, wxID_OK, _("Dismiss"));
  btns->AddStretchSpacer();
  if (!url.IsEmpty()) {
    auto* open = new wxButton(dlg, wxID_ANY, _("Open Link"));
    open->Bind(wxEVT_BUTTON,
               [url](wxCommandEvent&) { wxLaunchDefaultBrowser(url); });
    btns->Add(open, 0, wxRIGHT, 8);
  }
  btns->Add(close_btn, 0);
  top->Add(btns, 0, wxEXPAND | wxALL, 12);
  dlg->SetSizerAndFit(top);
  dlg->SetEscapeId(wxID_OK);

  dlg->ShowModal();
  dlg->Destroy();
  m_no_radar_notice_open = false;
  m_no_radar_notice_dismissed = true;
}

// OpenCPN's "Preferences" button in the plugin manager routes here; our own
// gear button routes here too. Both hand us a parent to centre on.
void mayara_pi::ShowPreferencesDialog(wxWindow* parent) { ShowSettings(parent); }

void mayara_pi::ShowSettings(wxWindow* parent) {
  // Once the dialog closes, waiting for the release check or a download lets
  // events run; a second Settings opened meanwhile could rebuild the radar
  // windows, the parent of this one among them, while it is still in use.
  if (m_in_settings) return;
  m_in_settings = true;
  struct Leave {
    bool& flag;
    ~Leave() { flag = false; }
  } leave{m_in_settings};

  const int radar_count = m_client ? m_client->RadarCount() : 0;
  const std::string help_url = m_client ? m_client->HelpUrl() : "";
  // With N radars you can spread them across 1..N windows; the per-window count
  // is N / windows (rounded up). Cap the spinner sensibly when nothing is found.
  const int max_windows = radar_count > 0 ? radar_count : 4;
#if MAYARA_LOCAL_SERVER
  const bool have_server = m_server != nullptr;
#endif

  wxDialog dlg(parent, wxID_ANY, _("Mayara Radar Settings"), wxDefaultPosition,
               wxDefaultSize, wxDEFAULT_DIALOG_STYLE);
  auto* top = new wxBoxSizer(wxVERTICAL);
  auto* book = new wxNotebook(&dlg, wxID_ANY);

  // --- Server page ---------------------------------------------------------
  // Where the radar data comes from: a copy we run here, or one on the network.
  // The two are mutually exclusive as far as the user is concerned, so the
  // irrelevant half is disabled rather than hidden -- hiding it makes the
  // dialog jump around, and the greyed fields still say what the choice means.
  // Without a local server (Android) the page is the network half alone.
  auto* spage = new wxPanel(book);
  auto* sbox = new wxBoxSizer(wxVERTICAL);

#if MAYARA_LOCAL_SERVER
  auto* r_local = new wxRadioButton(spage, wxID_ANY,
                                    _("Run mayara-server on this computer"),
                                    wxDefaultPosition, wxDefaultSize,
                                    wxRB_GROUP);
  auto* r_net = new wxRadioButton(spage, wxID_ANY,
                                  _("Use a server on the network"));
  sbox->Add(r_local, 0, wxALL, 8);

  // Local sub-options, indented under the radio button.
  auto* lbox = new wxBoxSizer(wxVERTICAL);
  auto* lstatus = new wxStaticText(spage, wxID_ANY, wxEmptyString);
  lbox->Add(lstatus, 0, wxBOTTOM, 6);
  auto* dl = new wxButton(spage, wxID_ANY, _("Download mayara-server"));
  lbox->Add(dl, 0, wxBOTTOM, 6);
  auto* cb_wifi = new wxCheckBox(spage, wxID_ANY, _("Allow WiFi interfaces"));
  lbox->Add(cb_wifi, 0, wxBOTTOM, 6);
  // mayara-server would otherwise ask this itself, in a GUI most users of the
  // plugin never open; answering it here through MAYARA_TELEMETRY means they
  // are never asked twice, or not at all.
  auto* cb_telemetry = new wxCheckBox(
      spage, wxID_ANY,
      _("Report anonymous usage stats to the mayara developers"));
  cb_telemetry->SetValue(true);
  lbox->Add(cb_telemetry, 0, wxBOTTOM, 6);
  auto* brow = new wxBoxSizer(wxHORIZONTAL);
  brow->Add(new wxStaticText(spage, wxID_ANY, _("Radar:")), 0,
            wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  // The emulator sits in this list as if it were a brand: from here it is just
  // another thing to look for, and keeping it out of a checkbox of its own says
  // (correctly) that it is an alternative to a real radar, not a modifier.
  auto* brand = new wxChoice(spage, wxID_ANY);
  brand->Append(_("Any brand"));
  for (const std::string& b : MayaraServer::Brands()) {
    wxString label = wxString::FromUTF8(b.c_str());
    if (!label.IsEmpty()) label[0] = wxToupper(label[0]);
    brand->Append(label);
  }
  brow->Add(brand, 0, wxALIGN_CENTER_VERTICAL);
  lbox->Add(brow, 0);
  // The server's own log. Everything it knows about why it will not start, or
  // what it did and did not find on the network, is in there and nowhere else
  // -- so say where it is (the path is worth reading even with no way to open
  // it from here) and offer to open it.
  auto* vrow = new wxBoxSizer(wxHORIZONTAL);
  vrow->Add(new wxStaticText(spage, wxID_ANY, _("Log verbosity:")), 0,
            wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  wxArrayString vlev;
  vlev.Add(_("Default"));
  vlev.Add(_("Debug"));
  vlev.Add(_("Trace"));
  auto* vchoice = new wxChoice(spage, wxID_ANY, wxDefaultPosition,
                               wxDefaultSize, vlev);
  vchoice->SetSelection(m_server->Options().log_verbosity);
  vrow->Add(vchoice, 0, wxALIGN_CENTER_VERTICAL);
  lbox->Add(vrow, 0, wxTOP, 6);
  auto* logpath = new wxStaticText(spage, wxID_ANY, wxEmptyString);
  lbox->Add(logpath, 0, wxTOP, 8);
  auto* logbtn = new wxButton(spage, wxID_ANY, _("Open server log"));
  lbox->Add(logbtn, 0, wxTOP, 4);
  auto* erow = new wxBoxSizer(wxHORIZONTAL);
  erow->Add(new wxStaticText(spage, wxID_ANY, _("Extra arguments:")), 0,
            wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  auto* extra_args = new wxTextCtrl(
      spage, wxID_ANY,
      wxString::FromUTF8(m_server->Options().extra_args.c_str()),
      wxDefaultPosition, DipOf(spage, wxSize(240, -1)));
  erow->Add(extra_args, 1, wxALIGN_CENTER_VERTICAL);
  // What can go in that field is whatever the installed server accepts, and
  // only it knows: show its own --help rather than a copy that would drift.
  auto* ehelp = new wxButton(spage, wxID_ANY, "?", wxDefaultPosition,
                             wxDefaultSize, wxBU_EXACTFIT);
  ehelp->SetToolTip(_("Show what mayara-server --help says"));
  erow->Add(ehelp, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 4);
  lbox->Add(erow, 0, wxEXPAND | wxTOP, 8);
  auto* ehint = new wxStaticText(
      spage, wxID_ANY,
      _("Extra command-line arguments passed to mayara-server, e.g. for a "
        "radar or feature not yet exposed above. Run through a shell, so "
        "anyone able to change this setting can run arbitrary commands as "
        "you -- only set it yourself, on a computer you trust."));
  WrapLabel(ehint, 330);
  lbox->Add(ehint, 0, wxTOP, 2);
  sbox->Add(lbox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 24);

  sbox->Add(r_net, 0, wxALL, 8);
#endif
  auto* nbox = new wxBoxSizer(wxVERTICAL);
  auto* nrow = new wxBoxSizer(wxHORIZONTAL);
  nrow->Add(new wxStaticText(spage, wxID_ANY, _("Address:")), 0,
            wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  auto* server = new wxTextCtrl(
      spage, wxID_ANY, wxString::FromUTF8(m_explicit_server_url.c_str()),
      wxDefaultPosition, DipOf(spage, wxSize(240, -1)));
  nrow->Add(server, 1, wxALIGN_CENTER_VERTICAL);
  nbox->Add(nrow, 0, wxEXPAND | wxBOTTOM, 4);
  auto* shint = new wxStaticText(
      spage, wxID_ANY,
      _("Blank = find it automatically (mDNS, or the Signal K server OpenCPN "
        "is set up for). Otherwise a host or host:port - :3000 for Signal K, "
        ":6502 for mayara."));
  WrapLabel(shint, 330);
  nbox->Add(shint, 0);
  // Indented under its radio button, when there is one.
  sbox->Add(nbox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM,
            MAYARA_LOCAL_SERVER ? 24 : 8);
  spage->SetSizer(sbox);
  book->AddPage(spage, _("Server"));

  // --- Display page --------------------------------------------------------
  auto* dpage = new wxPanel(book);
  auto* dbox = new wxBoxSizer(wxVERTICAL);
  dbox->Add(new wxStaticText(
                dpage, wxID_ANY,
                radar_count > 0
                    ? wxString::Format(_("%d radar(s) discovered."),
                                       radar_count)
                    : wxString(_("No radars discovered yet."))),
            0, wxALL, 8);
  // Only shown once we know where mayara-server's own GUI is and that it
  // answers -- not while still searching, not for a stale/never-reached
  // address, and not for a Signal K server that merely hosts the radar API
  // (its :3000 is not the page this link promises).
  if (!help_url.empty()) {
    const wxString url = wxString::FromUTF8(help_url.c_str());
    auto* server_link =
        new wxHyperlinkCtrl(dpage, wxID_ANY, _("Open mayara-server"), url);
    // The stock hyperlink blue is unreadable against OpenCPN's dark dialogs.
    server_link->SetNormalColour(wxColour(120, 180, 255));
    server_link->SetVisitedColour(wxColour(120, 180, 255));
    dbox->Add(server_link, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
  }
  auto* wrow = new wxBoxSizer(wxHORIZONTAL);
  wrow->Add(new wxStaticText(dpage, wxID_ANY, _("Number of PPI windows:")), 0,
            wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  auto* spin = new wxSpinCtrl(dpage, wxID_ANY, wxEmptyString, wxDefaultPosition,
                              wxDefaultSize, wxSP_ARROW_KEYS, 1, max_windows,
                              m_windows_count);
  wrow->Add(spin, 0, wxALIGN_CENTER_VERTICAL);
  dbox->Add(wrow, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
  auto* whint = new wxStaticText(
      dpage, wxID_ANY,
      _("Radars are spread evenly across the windows. One window shows all "
        "radars; more windows split them (e.g. 8 radars across 2 windows = 4 "
        "per window)."));
  WrapLabel(whint, 330);
  dbox->Add(whint, 0, wxALL, 8);

  auto* cb_top =
      new wxCheckBox(dpage, wxID_ANY, _("Keep radar windows on top of the chart"));
  cb_top->SetValue(m_ppi_stay_on_top);
  dbox->Add(cb_top, 0, wxLEFT | wxRIGHT | wxTOP, 8);
  auto* thint = new wxStaticText(
      dpage, wxID_ANY,
      _("Floating windows only -- a docked one already sits inside OpenCPN's "
        "own window, on top of nothing else."));
  WrapLabel(thint, 330);
  dbox->Add(thint, 0, wxALL, 8);

  // 7pt as the floor: anything below reads as unreadably small, so rather
  // than let the spinner reach it, an override that's off (unchecked) is how
  // the user gets back to OpenCPN's own default size.
  const int kMinMenuFontPt = 7;
  const int default_pt =
      PointSizeOf(wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT));
  auto* cb_font =
      new wxCheckBox(dpage, wxID_ANY, _("Override menu font size"));
  cb_font->SetValue(m_menu_font_pt > 0);
  dbox->Add(cb_font, 0, wxLEFT | wxRIGHT | wxTOP, 8);
  auto* fontrow = new wxBoxSizer(wxHORIZONTAL);
  fontrow->Add(new wxStaticText(dpage, wxID_ANY, _("Size (points):")), 0,
              wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  auto* fspin = new wxSpinCtrl(
      dpage, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
      wxSP_ARROW_KEYS, kMinMenuFontPt, 32,
      m_menu_font_pt > 0 ? m_menu_font_pt : default_pt);
  fspin->Enable(cb_font->GetValue());
  cb_font->Bind(wxEVT_CHECKBOX, [fspin](wxCommandEvent& e) {
    fspin->Enable(e.IsChecked());
  });
  fontrow->Add(fspin, 0, wxALIGN_CENTER_VERTICAL);
  dbox->Add(fontrow, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
  auto* fhint = new wxStaticText(
      dpage, wxID_ANY,
      _("Applies to the radar controls (PPI window and chart menu)."));
  WrapLabel(fhint, 330);
  dbox->Add(fhint, 0, wxALL, 8);

  dbox->Add(new wxStaticLine(dpage), 0, wxEXPAND | wxALL, 8);
  dbox->Add(new wxStaticText(dpage, wxID_ANY, _("Guard-zone alarm")), 0,
           wxLEFT | wxRIGHT, 8);
  auto* cb_alarm_sound =
      new wxCheckBox(dpage, wxID_ANY, _("Play a sound"));
  cb_alarm_sound->SetValue(m_guard_alarm_sound);
  dbox->Add(cb_alarm_sound, 0, wxLEFT | wxRIGHT | wxTOP, 8);
  auto* ahint = new wxStaticText(
      dpage, wxID_ANY,
      _("OpenCPN's own notification icon still marks a guard-zone alarm "
        "either way; this only controls the audible chime."));
  WrapLabel(ahint, 330);
  dbox->Add(ahint, 0, wxALL, 8);

  dpage->SetSizer(dbox);
  book->AddPage(dpage, _("Display"));

  // --- Feed OpenCPN page -----------------------------------------------------
  auto* fdpage = new wxPanel(book);
  auto* fdbox = new wxBoxSizer(wxVERTICAL);
  auto* cb_head =
      new wxCheckBox(fdpage, wxID_ANY, _("Radar heading as NMEA HDT"));
  auto* cb_targ =
      new wxCheckBox(fdpage, wxID_ANY, _("Radar targets as NMEA TTM"));
  cb_head->SetValue(m_feed_heading);
  cb_targ->SetValue(m_feed_targets);
  fdbox->Add(cb_head, 0, wxLEFT | wxRIGHT | wxTOP, 8);
  fdbox->Add(cb_targ, 0, wxLEFT | wxRIGHT | wxTOP, 8);
  auto* fdhint = new wxStaticText(
      fdpage, wxID_ANY,
      _("Sent into OpenCPN's own data stream once a second, so the radar can "
        "drive the chart's heading and its targets appear in OpenCPN's target "
        "list alongside AIS. Leave both off if another source already "
        "provides them."));
  WrapLabel(fdhint, 330);
  fdbox->Add(fdhint, 0, wxALL, 8);
  fdpage->SetSizer(fdbox);
  book->AddPage(fdpage, _("Feed OpenCPN"));

  // --- Colours page --------------------------------------------------------
  // A palette is eight colours over the server's legend, so the page is a
  // picker per role plus a strip showing what the echo ramp and the trails
  // will actually look like. Built-ins cannot be edited in place: touching a
  // colour copies the profile first, which is the only way to keep "Navico
  // red" meaning the same thing on every boat.
  auto* cpage = new wxPanel(book);
  auto* cbox = new wxBoxSizer(wxVERTICAL);

  auto* prow = new wxBoxSizer(wxHORIZONTAL);
  prow->Add(new wxStaticText(cpage, wxID_ANY, _("Profile:")), 0,
            wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  auto* pchoice = new wxChoice(cpage, wxID_ANY);
  prow->Add(pchoice, 1, wxALIGN_CENTER_VERTICAL);
  auto* pren = new wxButton(cpage, wxID_ANY, _("Rename"));
  prow->Add(pren, 0, wxLEFT, 8);
  auto* pdel = new wxButton(cpage, wxID_ANY, _("Delete"));
  prow->Add(pdel, 0, wxLEFT, 8);
  cbox->Add(prow, 0, wxEXPAND | wxALL, 8);

  // Working copy: edits land here and are written back on OK.
  auto palettes = std::make_shared<std::vector<RadarPalette>>(m_palettes);
  auto active = std::make_shared<int>(0);
  for (size_t i = 0; i < palettes->size(); ++i)
    if ((*palettes)[i].name == m_palette_active) *active = static_cast<int>(i);

  auto* preview = new wxPanel(cpage, wxID_ANY, wxDefaultPosition, wxSize(-1, 46));
  cbox->Add(preview, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);

  struct Field {
    const char* label;
    Rgba RadarPalette::*member;
  };
  static const Field kFields[] = {
      {"Weak echo", &RadarPalette::weak},
      {"Medium echo", &RadarPalette::medium},
      {"Strong echo", &RadarPalette::strong},
      {"Doppler approaching", &RadarPalette::doppler_approaching},
      {"Doppler receding", &RadarPalette::doppler_receding},
      {"Newest trail", &RadarPalette::trail_start},
      {"Oldest trail", &RadarPalette::trail_end},
      {"Static background", &RadarPalette::background},
  };
  auto* grid = new wxFlexGridSizer(2, 4, 4);
  grid->AddGrowableCol(1);
  std::vector<wxColourPickerCtrl*> pickers;
  for (const Field& f : kFields) {
    grid->Add(new wxStaticText(cpage, wxID_ANY, wxGetTranslation(f.label)), 0,
              wxALIGN_CENTER_VERTICAL);
    auto* pick = new wxColourPickerCtrl(cpage, wxID_ANY);
    grid->Add(pick, 0, wxEXPAND);
    pickers.push_back(pick);
  }
  cbox->Add(grid, 0, wxEXPAND | wxALL, 8);

  auto* chint = new wxStaticText(
      cpage, wxID_ANY,
      _("\"Standard Mayara\" is the legend the server computes; the four hues "
        "show echo strength as brightness of one colour. Doppler stays "
        "magenta and green throughout, so a moving target can never be read "
        "as an echo. Changing a colour on a built-in copies it to a profile "
        "of your own first."));
  WrapLabel(chint, 330);
  cbox->Add(chint, 0, wxALL, 8);
  cpage->SetSizer(cbox);
  book->AddPage(cpage, _("Colours"));

  // Paint the strip: the echo ramp on top, the trail ramp below it, exactly as
  // RadarState will build them.
  preview->Bind(wxEVT_PAINT, [preview, palettes, active](wxPaintEvent&) {
    wxPaintDC dc(preview);
    const wxSize sz = preview->GetClientSize();
    const RadarPalette& p = (*palettes)[*active];
    auto mix = [](const Rgba& a, const Rgba& b, double t) {
      return wxColour(static_cast<uint8_t>(a.r + (b.r - a.r) * t),
                      static_cast<uint8_t>(a.g + (b.g - a.g) * t),
                      static_cast<uint8_t>(a.b + (b.b - a.b) * t));
    };
    dc.SetPen(*wxTRANSPARENT_PEN);
    for (int x = 0; x < sz.x; ++x) {
      const double t = sz.x > 1 ? static_cast<double>(x) / (sz.x - 1) : 0.0;
      dc.SetBrush(wxBrush(t < 0.5 ? mix(p.weak, p.medium, t * 2)
                                  : mix(p.medium, p.strong, t * 2 - 1)));
      dc.DrawRectangle(x, 0, 1, sz.y / 2);
      dc.SetBrush(wxBrush(mix(p.trail_start, p.trail_end, t)));
      dc.DrawRectangle(x, sz.y / 2, 1, sz.y - sz.y / 2);
    }
  });

  // Fill the list and the pickers from the working copy.
  auto refresh_palette_ui = [pchoice, pren, pdel, preview, pickers, palettes,
                             active]() {
    pchoice->Clear();
    for (const RadarPalette& p : *palettes)
      pchoice->Append(wxString::FromUTF8(p.name.c_str()));
    pchoice->SetSelection(*active);
    const RadarPalette& p = (*palettes)[*active];
    for (size_t i = 0; i < pickers.size(); ++i)
      pickers[i]->SetColour(
          wxColour((p.*kFields[i].member).r, (p.*kFields[i].member).g,
                   (p.*kFields[i].member).b));
    // The server's own legend has no colours of ours to show, so the pickers
    // stand for what a copy would start from rather than what is on screen.
    pdel->Enable(!p.builtin);
    pren->Enable(!p.builtin);
    preview->Refresh(false);
  };
  refresh_palette_ui();

  pchoice->Bind(wxEVT_CHOICE, [pchoice, active, refresh_palette_ui](wxCommandEvent&) {
    *active = pchoice->GetSelection();
    refresh_palette_ui();
  });
  pren->Bind(wxEVT_BUTTON, [palettes, active, refresh_palette_ui,
                            &dlg](wxCommandEvent&) {
    RadarPalette& p = (*palettes)[*active];
    if (p.builtin) return;
    const wxString name = wxGetTextFromUser(
        _("Name for this colour profile:"), _("Rename profile"),
        wxString::FromUTF8(p.name.c_str()), &dlg);
    std::string want(name.utf8_str());
    // '|' separates the fields this is stored in, and an empty name would
    // leave a blank row in the list.
    want.erase(std::remove(want.begin(), want.end(), '|'), want.end());
    while (!want.empty() && want.front() == ' ') want.erase(want.begin());
    while (!want.empty() && want.back() == ' ') want.pop_back();
    if (want.empty() || want == p.name) return;
    for (const RadarPalette& q : *palettes)
      if (q.name == want) {
        wxMessageBox(_("There is already a profile with that name."),
                     _("Mayara"), wxOK | wxICON_INFORMATION, &dlg);
        return;
      }
    p.name = want;
    refresh_palette_ui();
  });
  pdel->Bind(wxEVT_BUTTON, [palettes, active, refresh_palette_ui](wxCommandEvent&) {
    if ((*palettes)[*active].builtin) return;
    palettes->erase(palettes->begin() + *active);
    *active = 0;
    refresh_palette_ui();
  });
  for (size_t i = 0; i < pickers.size(); ++i) {
    wxColourPickerCtrl* pick = pickers[i];
    pickers[i]->Bind(wxEVT_COLOURPICKER_CHANGED,
                     [i, pick, palettes, active, refresh_palette_ui](
                         wxColourPickerEvent&) {
      if ((*palettes)[*active].builtin) {
        // Copy first, then edit the copy: a built-in must mean the same thing
        // on every boat, and an edit that silently redefined it would not.
        RadarPalette copy = (*palettes)[*active];
        copy.builtin = false;
        copy.from_server = false;
        const std::string base = copy.name + " (custom)";
        copy.name = base;
        for (int n = 2; ; ++n) {
          bool taken = false;
          for (const RadarPalette& q : *palettes)
            if (q.name == copy.name) taken = true;
          if (!taken) break;
          copy.name = base + " " + std::to_string(n);
        }
        palettes->push_back(copy);
        *active = static_cast<int>(palettes->size()) - 1;
      }
      const wxColour c = pick->GetColour();
      Rgba& target = (*palettes)[*active].*kFields[i].member;
      target.r = c.Red();
      target.g = c.Green();
      target.b = c.Blue();
      target.a = 255;
      refresh_palette_ui();
    });
  }

  // --- Diagnostics page ----------------------------------------------------
  // "Why is the picture in the wrong place" is nearly always heading or
  // position, so the page says what is being used right now, live, above the
  // switches that override it.
  auto* gpage = new wxPanel(book);
  auto* gbox = new wxBoxSizer(wxVERTICAL);

  auto* live = new wxStaticText(gpage, wxID_ANY, wxEmptyString);
  gbox->Add(live, 0, wxALL, 8);
  gbox->Add(new wxStaticLine(gpage), 0, wxEXPAND | wxLEFT | wxRIGHT, 8);

  gbox->Add(new wxStaticText(gpage, wxID_ANY, _("Heading source")), 0,
            wxLEFT | wxTOP, 8);
  wxArrayString hsrc;
  hsrc.Add(_("Automatic: OpenCPN, else the radar"));
  hsrc.Add(_("OpenCPN only"));
  hsrc.Add(_("Radar only"));
  auto* hchoice = new wxChoice(gpage, wxID_ANY, wxDefaultPosition,
                               wxDefaultSize, hsrc);
  hchoice->SetSelection(m_diag.heading_source);
  gbox->Add(hchoice, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

  auto* cb_cog = new wxCheckBox(
      gpage, wxID_ANY, _("Use COG as heading when nothing reports one"));
  cb_cog->SetValue(m_diag.cog_as_heading);
  gbox->Add(cb_cog, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

  auto* trow = new wxBoxSizer(wxHORIZONTAL);
  trow->Add(new wxStaticText(gpage, wxID_ANY, _("Heading timeout (s, 0 = never):")),
            0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  auto* tspin = new wxSpinCtrl(gpage, wxID_ANY, wxEmptyString, wxDefaultPosition,
                               wxDefaultSize, wxSP_ARROW_KEYS, 0, 120,
                               m_diag.heading_timeout_s);
  trow->Add(tspin, 0, wxALIGN_CENTER_VERTICAL);
  gbox->Add(trow, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

  // Deliberately its own row, not folded into the box above: this is about
  // OpenCPN's log, independent of the selected heading and position sources.
  auto* lrow = new wxBoxSizer(wxHORIZONTAL);
  lrow->Add(new wxStaticText(gpage, wxID_ANY, _("Log to the OpenCPN log:")), 0,
            wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  wxArrayString llev;
  llev.Add(_("Off"));
  llev.Add(_("Problems"));
  llev.Add(_("Verbose"));
  auto* lchoice = new wxChoice(gpage, wxID_ANY, wxDefaultPosition,
                               wxDefaultSize, llev);
  lchoice->SetSelection(m_diag.log_level);
  lrow->Add(lchoice, 0, wxALIGN_CENTER_VERTICAL);
  gbox->Add(lrow, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

  gpage->SetSizer(gbox);
  book->AddPage(gpage, _("Diagnostics"));

  // The readout is what the drawing code would use if it drew this instant.
  auto update_live = [this, live]() {
    double h = 0.0, la = 0.0, lo = 0.0;
    wxString hs, ps;
    const bool have_h = ResolveHeading(-1, &h, &hs);
    const bool have_p = ResolvePosition(-1, &la, &lo, &ps);
    live->SetLabel(
        wxString::Format(
            _("Heading: %s\nPosition: %s"),
            have_h ? wxString::Format(_("%.1f deg T from %s"), h, hs)
                   : wxString(_("none - the overlay cannot be drawn")),
            have_p ? wxString::Format("%.5f, %.5f (%s)", la, lo, ps)
                   : wxString(_("none - the overlay cannot be drawn"))));
  };
  update_live();
  // On the stack, after dlg: it is destroyed first, so it stops before the
  // handler it posts to dies. Heap-allocated it leaked, and on Cancel (which
  // returns early) it kept ticking into a destroyed dialog.
  wxTimer live_timer(&dlg);
  dlg.Bind(wxEVT_TIMER, [update_live](wxTimerEvent&) { update_live(); });
  live_timer.Start(1000);

  top->Add(book, 1, wxEXPAND | wxALL, 8);
  auto* bottom = new wxBoxSizer(wxHORIZONTAL);
#ifndef __ANDROID__
  // Not on Android: there is no browser a plugin can hand the page to.
  auto* changelog_btn = new wxButton(&dlg, wxID_ANY, _("Changelog"));
  changelog_btn->Bind(wxEVT_BUTTON, [this, &dlg](wxCommandEvent&) {
    OpenChangelog(&dlg);
  });
  bottom->Add(changelog_btn, 0, wxALIGN_CENTER_VERTICAL);
#endif
  bottom->AddStretchSpacer(1);
  bottom->Add(dlg.CreateButtonSizer(wxOK | wxCANCEL), 0);
  top->Add(bottom, 0, wxEXPAND | wxALL, 8);

#if MAYARA_LOCAL_SERVER
  // Initial state from what is configured now.
  const bool run_local = have_server && m_server->Enabled();
  (run_local ? r_local : r_net)->SetValue(true);
  if (have_server) {
    const MayaraServer::LocalOptions& o = m_server->Options();
    cb_wifi->SetValue(o.allow_wifi);
    cb_telemetry->SetValue(o.telemetry);
    vchoice->SetSelection(o.log_verbosity);
    int sel = 0;
    for (size_t i = 0; i < MayaraServer::Brands().size(); ++i)
      if (MayaraServer::Brands()[i] == o.brand) sel = static_cast<int>(i) + 1;
    brand->SetSelection(sel);
  }
#endif

#if MAYARA_LOCAL_SERVER
  // Enable/disable each half, and reflect what the local server can do now.
  auto sync = [&]() {
    const bool local = r_local->GetValue();
    const bool installed = have_server && m_server->Installed();
    const bool supported = MayaraServer::PlatformSupported();
    lstatus->SetLabel(
        !supported ? _("There is no mayara-server download for this platform.")
        : !installed
            ? _("mayara-server is not installed here yet.")
            : wxString::Format(m_server->Running()
                                   ? _("mayara-server %s, running.")
                                   : _("mayara-server %s, installed."),
                               m_server->InstalledVersion()));
    WrapLabel(lstatus, 330);
    lstatus->Enable(local);
    // Offer the download when it is missing or a newer release exists.
    const bool can_get =
        local && supported && have_server &&
        (!installed || m_server->UpdateAvailable());
    dl->Show(can_get);
    if (can_get && installed)
      dl->SetLabel(wxString::Format(
          _("Update to %s"), wxString::FromUTF8(m_server->Latest().tag.c_str())));
    cb_wifi->Enable(local && installed);
    cb_telemetry->Enable(local && installed);
    brand->Enable(local && installed);
    extra_args->Enable(local && installed);
    ehelp->Enable(local && installed);
    // Name the file whether or not it is there yet -- knowing where to look is
    // half the point -- but only offer to open one that exists.
    const wxString logfile = have_server ? m_server->LogPath() : wxString();
    const bool have_log = !logfile.IsEmpty() && wxFileExists(logfile);
    logpath->SetLabel(
        !installed ? wxString()
                   : wxString::Format(have_log
                                          ? _("Server log: %s")
                                          : _("Server log: %s (not written "
                                              "yet)"),
                                      logfile));
    WrapLabel(logpath, 330);
    logpath->Enable(local);
    logbtn->Show(installed);
    logbtn->Enable(local && have_log);
    server->Enable(!local);
    shint->Enable(!local);
    // The page first: when the notebook keeps its size (another page is the
    // taller one), dlg.Layout() never reaches the page's own sizer, and the
    // Download button just shown would stay where it was laid out hidden.
    spage->Layout();
    dlg.Layout();
    dlg.Fit();
  };
  r_local->Bind(wxEVT_RADIOBUTTON, [&](wxCommandEvent&) { sync(); });
  r_net->Bind(wxEVT_RADIOBUTTON, [&](wxCommandEvent&) { sync(); });
  dl->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
    wxString error;
    if (!m_server->DownloadAndInstall(&dlg, &error) && !error.IsEmpty())
      wxMessageBox(error, _("Mayara"), wxOK | wxICON_WARNING, &dlg);
    sync();
  });
  // Whatever this desktop opens a .log with -- Notepad, TextEdit, an editor
  // the user has associated with it. Nothing to fall back to if there is no
  // association, so say where the file is rather than fail silently.
  logbtn->Bind(wxEVT_BUTTON, [this, &dlg](wxCommandEvent&) {
    const wxString logfile = m_server ? m_server->LogPath() : wxString();
    if (logfile.IsEmpty() || wxLaunchDefaultApplication(logfile)) return;
    wxMessageBox(
        wxString::Format(_("Cannot open the server log. It is here:\n\n%s"),
                         logfile),
        _("Mayara"), wxOK | wxICON_INFORMATION, &dlg);
  });
  // The server's own --help, verbatim, in a read-only monospace box: clap
  // lines its options up in columns, which a proportional font would undo.
  // Nothing waits for the server: the dialog opens at once, and a timer on
  // its own event loop notices when the child has gone and reads what it
  // wrote. A binary that never returns just leaves the placeholder text in
  // place until the dialog is closed, which kills it.
  ehelp->Bind(wxEVT_BUTTON, [this, &dlg](wxCommandEvent&) {
    wxString file;
    const long pid = m_server ? m_server->StartHelp(&file) : 0;
    if (!pid) {
      wxMessageBox(_("Cannot run mayara-server --help."), _("Mayara"),
                   wxOK | wxICON_WARNING, &dlg);
      return;
    }
    wxDialog hd(&dlg, wxID_ANY, _("mayara-server --help"), wxDefaultPosition,
                wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* hbox = new wxBoxSizer(wxVERTICAL);
    auto* help = new wxTextCtrl(
        &hd, wxID_ANY, _("Asking mayara-server..."), wxDefaultPosition,
        DipOf(&hd, wxSize(640, 440)),
        wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP | wxHSCROLL);
    help->SetFont(wxFont(wxFontInfo().Family(wxFONTFAMILY_TELETYPE)));
    hbox->Add(help, 1, wxEXPAND | wxALL, 8);
    hbox->Add(hd.CreateStdDialogButtonSizer(wxOK), 0,
              wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    hd.SetSizerAndFit(hbox);
    wxTimer poll(&hd);
    hd.Bind(wxEVT_TIMER, [&](wxTimerEvent&) {
      if (wxProcess::Exists(pid)) return;
      poll.Stop();
      wxString text;
      wxFFile f(file);
      if (f.IsOpened()) f.ReadAll(&text);
      help->SetValue(text.IsEmpty()
                         ? wxString(_("mayara-server did not answer --help."))
                         : text);
    });
    poll.Start(100);
    hd.ShowModal();
    poll.Stop();
    if (wxProcess::Exists(pid)) wxKill(pid, wxSIGKILL, nullptr, wxKILL_CHILDREN);
    wxRemoveFile(file);
  });
  sync();
#endif

  dlg.SetSizerAndFit(top);
  if (dlg.ShowModal() != wxID_OK) return;

  {
    Diagnostics d = m_diag;
    d.heading_source = hchoice->GetSelection();
    d.cog_as_heading = cb_cog->GetValue();
    d.heading_timeout_s = tspin->GetValue();
    d.log_level = lchoice->GetSelection();
    const bool louder = d.log_level > m_diag.log_level;
    m_diag = d;
    SaveConfig();
    if (louder) LogSettings();
    for (MayaraPpiWindow* w : m_windows)
      if (w) {
        if (m_diag.log_level >= 2)
          w->SetPerfLog([this](const wxString& t) { Log(2, t); });
        else
          w->SetPerfLog(nullptr);
      }
    if (wxWindow* c = GetOCPNCanvasWindow()) c->Refresh(false);
  }

  m_palettes = *palettes;
  m_palette_active = (*palettes)[*active].name;
  SaveConfig();
  ApplyPalette();

  if (cb_head->GetValue() != m_feed_heading ||
      cb_targ->GetValue() != m_feed_targets) {
    m_feed_heading = cb_head->GetValue();
    m_feed_targets = cb_targ->GetValue();
    if (!m_feed_targets) m_ttm_number.clear();
    SaveConfig();
  }
  if (cb_alarm_sound->GetValue() != m_guard_alarm_sound) {
    m_guard_alarm_sound = cb_alarm_sound->GetValue();
    SaveConfig();
  }

  // A rebuild destroys the radar windows, and this dialog's parent may be one
  // of them: rebuild only once nothing below touches the dialog any more.
  bool rebuild_windows = false;
  const int chosen = spin->GetValue();
  if (chosen != m_windows_count) {
    m_windows_count = chosen;
    SaveConfig();
    // Re-lay-out the radars across the new number of windows, keeping the
    // current show/hide intent.
    rebuild_windows = true;
  }

  if (cb_top->GetValue() != m_ppi_stay_on_top) {
    m_ppi_stay_on_top = cb_top->GetValue();
    SaveConfig();
    // A frame's style bits are fixed at creation, so this needs a rebuild
    // like windows_count above.
    rebuild_windows = true;
  }

  if (const int new_pt = cb_font->GetValue() ? fspin->GetValue() : 0;
      new_pt != m_menu_font_pt) {
    m_menu_font_pt = new_pt;
    SaveConfig();
    // The owner-drawn controls size themselves against the theme's font at
    // construction, so a size change needs each panel rebuilt, not just
    // repainted -- ApplyTheme() does that itself when already built.
    ApplyThemeToWindows();
    if (m_chart_menu) m_chart_menu->ApplyTheme(ThemeFor(m_color_scheme, m_menu_font_pt));
  }

#if MAYARA_LOCAL_SERVER
  if (have_server) {
    MayaraServer::LocalOptions o;
    o.allow_wifi = cb_wifi->GetValue();
    o.telemetry = cb_telemetry->GetValue();
    o.log_verbosity = vchoice->GetSelection();
    const int sel = brand->GetSelection();
    if (sel > 0 && sel <= static_cast<int>(MayaraServer::Brands().size()))
      o.brand = MayaraServer::Brands()[sel - 1];
    wxString extra = extra_args->GetValue();
    extra.Trim().Trim(false);
    o.extra_args = std::string(extra.utf8_str());
    // "Run it here" with nothing installed yet: fetch it now rather than
    // save a choice that cannot start until the dialog is opened again.
    if (r_local->GetValue() && !m_server->Installed() &&
        MayaraServer::PlatformSupported()) {
      // The new options first: DownloadAndInstall() starts the server, and
      // it should start once, with them, not be restarted by SetOptions().
      m_server->SetOptions(o);
      // Pressed just after OpenCPN started, the release check may still be
      // under way; it ends within its watchdog either way.
      if (m_server->State() == MayaraServer::CheckState::kChecking) {
        wxBusyInfo busy(_("Looking for a mayara-server download..."), parent);
        while (m_server->State() == MayaraServer::CheckState::kChecking) {
          wxMilliSleep(50);
          wxYield();
        }
      }
      // The wait let other events run, another Settings dialog among them,
      // which may have installed it meanwhile.
      wxString error;
      if (!m_server->Installed() &&
          !m_server->DownloadAndInstall(parent, &error) && !error.IsEmpty())
        wxMessageBox(error, _("Mayara"), wxOK | wxICON_WARNING, parent);
    }
    // Disable first: SetOptions() restarts the server (with the new options)
    // when it is currently enabled, and switching to network mode in the
    // same click should stop it, not launch it once more on the way out.
    m_server->SetEnabled(r_local->GetValue());
    m_server->SetOptions(o);  // restarts the server if it is (still) running
    SyncLocalServerUrl();
  }

  ForgetLocalServerIfDisabled();
#endif

  // Normalise the address (add scheme, drop trailing slash). Running locally
  // means no manual address: the local server is reached at a fixed loopback
  // URL, and leaving a stale override set would quietly win over it.
#if MAYARA_LOCAL_SERVER
  wxString raw = r_local->GetValue() ? wxString() : server->GetValue();
#else
  wxString raw = server->GetValue();
#endif
  raw.Trim().Trim(false);
  std::string url(raw.mb_str());
  if (!url.empty() && url.rfind("http://", 0) != 0 &&
      url.rfind("https://", 0) != 0)
    url = "http://" + url;
  while (!url.empty() && url.back() == '/') url.pop_back();
  if (url != m_explicit_server_url) {
    m_explicit_server_url = url;
    SaveConfig();
    // Empty clears the override (back to discovery); a value wins immediately.
    if (m_client) m_client->SetServerUrl(url);
  }

  if (rebuild_windows && (!m_windows.empty() || m_windows_visible))
    RebuildWindows();

  // Act on all of the above. The discovery thread exits once it has connected,
  // so without this the new choice sat in the config doing nothing until the
  // next OpenCPN start -- which looked like "discovery is broken".
  if (m_client) m_client->Rescan();
}

int mayara_pi::GetAPIVersionMajor() { return OCPN_API_VERSION_MAJOR; }
int mayara_pi::GetAPIVersionMinor() { return OCPN_API_VERSION_MINOR; }
int mayara_pi::GetPlugInVersionMajor() { return PLUGIN_VERSION_MAJOR; }
int mayara_pi::GetPlugInVersionMinor() { return PLUGIN_VERSION_MINOR; }
int mayara_pi::GetPlugInVersionPatch() { return PLUGIN_VERSION_PATCH; }
const char* mayara_pi::GetPlugInVersionBuild() { return PLUGIN_VERSION_COMMIT; }

wxBitmap* mayara_pi::GetPlugInBitmap() { return &m_panel_bitmap; }

wxString mayara_pi::GetCommonName() { return _T("Mayara"); }

wxString mayara_pi::GetShortDescription() {
  return _("Marine radar overlay and PPI, served by mayara-server");
}

wxString mayara_pi::GetLongDescription() {
  // OpenCPN calls this live for the Preferences -> Plugins page, so the
  // server version -- which is not otherwise visible outside a radar
  // picture's own Info section -- is worth appending here too, where a
  // report of "which mayara_pi" almost always also needs "which
  // mayara-server".
  const std::string sv = m_client ? m_client->ServerVersion() : std::string();
  return wxString::Format(
      "%s\n\n%s: %d.%d.%d (%s)\n%s: %s",
      _("mayara_pi displays marine radar as a chart overlay and in a PPI "
        "window. Unlike radar_pi it does not talk to radar hardware "
        "directly; it consumes the mayara-server REST and WebSocket API."),
      _("Plugin version"), PLUGIN_VERSION_MAJOR, PLUGIN_VERSION_MINOR,
      PLUGIN_VERSION_PATCH, PLUGIN_VERSION_COMMIT, _("mayara-server version"),
      sv.empty() ? _("not connected") : wxString::FromUTF8(sv.c_str()));
}

int mayara_pi::GetToolbarToolCount() { return 1; }

void mayara_pi::OnToolbarToolCallback(int id) {
  if (id == m_tool_id) TogglePpiWindow();
}

void mayara_pi::OnContextMenuItemCallback(int id) {
  // The canvas is whatever the pointer was over when the menu opened; hold it,
  // because the pointer moves onto the menu itself from here on.
  const int canvas = m_menu_canvas;
  if (id == m_mi_overlay) {
    // Not from inside the host menu's own event handler: let it close first.
    if (m_parent_window)
      m_parent_window->CallAfter([this, canvas]() { ShowOverlayMenu(canvas); });
  } else if (id == m_mi_menu) {
    ShowRadarMenu(canvas);
  } else if (id == m_mi_acquire) {
    AcquireTargetAtRightClick(canvas);
  } else if (id == m_mi_delete) {
    DeleteTargetAtRightClick(canvas);
  } else if (id == m_mi_delete_all) {
    DeleteAllTargets(canvas);
  } else if (id == m_mi_ppi) {
    // Right-clicking the canvas to get here always makes the OpenCPN main
    // frame the active window first, so a floating PPI window could never be
    // "active" at this point -- basing the decision on window focus (as this
    // used to) meant it could never detect "already showing" and always fell
    // through to raise a window that needed no raising. Shown is shown,
    // focused or not; RaisePpiWindows still raises it when it was hidden.
    if (AnyWindowShown())
      TogglePpiWindow();
    else
      RaisePpiWindows();
  }
}

// Called just before the canvas context menu is shown; sync the check marks
// to the live state.
void mayara_pi::PrepareContextMenu(int canvasIndex) {
  // The menu item acts on the canvas whose menu this is, so remember it: the
  // callback that follows is not told which canvas it came from.
  m_menu_canvas = canvasIndex;
  RefreshContextMenu(canvasIndex);
}

// OpenCPN copies our items' labels and check marks when it builds the popup,
// so everything shown here has to be right before the menu opens. It calls
// PrepareContextMenu for that, but only for API versions it knows about, so
// the heartbeat runs this as well against the canvas under the pointer.
void mayara_pi::RefreshContextMenu(int canvas) {
  if (m_mi_overlay_item) {
    // Name the canvas only when there is more than one, so the single-canvas
    // case does not carry a number that means nothing.
    const wxString what = OverlayLabel(canvas);
    m_mi_overlay_item->SetItemLabel(
        GetCanvasCount() > 1
            ? wxString::Format(_("Mayara radar overlay (chart %d): %s"),
                               canvas + 1, what)
            : wxString::Format(_("Mayara radar overlay: %s"), what));
  }
  if (m_mi_ppi_item)
    m_mi_ppi_item->SetItemLabel(AnyWindowShown() ? _("Hide Mayara PPI")
                                                 : _("Show Mayara PPI"));
  // The target entries only while they could do something: a radar on this
  // canvas and a pointer position to acquire at; targets to delete. Hidden
  // rather than greyed, so a canvas with no radar does not carry three dead
  // lines about one.
  const std::vector<int> overlaid = OverlayRadars(canvas);
  bool transmitting = false;
  for (int i : overlaid)
    if (RadarTransmitting(i)) transmitting = true;
  const bool pointed = !std::isnan(m_cursor_lat) && !std::isnan(m_cursor_lon);
  const bool targets = !overlaid.empty() && CanvasHasTargets(canvas);
  if (m_mi_acquire != -1)
    SetCanvasContextMenuItemViz(m_mi_acquire, transmitting && pointed);
  if (m_mi_delete != -1)
    SetCanvasContextMenuItemViz(m_mi_delete, targets && pointed);
  if (m_mi_delete_all != -1) SetCanvasContextMenuItemViz(m_mi_delete_all, targets);
}

// What this canvas is currently set to, for the menu entry.
wxString mayara_pi::OverlayLabel(int canvas) const {
  const int sel = OverlaySel(canvas);
  if (sel == kOverlayNone) return _("none");
  if (sel == kOverlayAll) return _("all radars");
  const std::vector<std::string> names =
      m_client ? m_client->RadarNames() : std::vector<std::string>();
  if (sel >= 0 && sel < static_cast<int>(names.size()))
    return wxString::FromUTF8(names[sel].c_str());
  return wxString::Format(_("radar %d"), sel + 1);
}

// Our own popup, on the canvas that was right-clicked. Ours to build and ours
// to read, so it works whatever the host does with plugin submenus.
void mayara_pi::ShowOverlayMenu(int canvas) {
  if (!m_client) return;
  const std::vector<std::string> names = m_client->RadarNames();
  wxWindow* cw = GetCanvasByIndex(canvas);
  if (!cw) cw = GetOCPNCanvasWindow();
  if (!cw) return;

  wxMenu menu;
  menu.AppendRadioItem(m_mi_ov_none, _("None"));
  const int shown = std::min(static_cast<int>(names.size()), kMaxMenuRadars);
  for (int i = 0; i < shown; ++i)
    menu.AppendRadioItem(m_mi_ov_radar[i], wxString::FromUTF8(names[i].c_str()));
  if (shown > 1) menu.AppendRadioItem(m_mi_ov_all, _("All radars"));

  const int sel = OverlaySel(canvas);
  int on = m_mi_ov_none;
  if (sel == kOverlayAll && shown > 1)
    on = m_mi_ov_all;
  else if (sel >= 0 && sel < shown)
    on = m_mi_ov_radar[sel];
  if (wxMenuItem* it = menu.FindItem(on)) it->Check(true);

  const int got =
      cw->GetPopupMenuSelectionFromUser(menu, cw->ScreenToClient(wxGetMousePosition()));
  if (got == wxID_NONE) return;  // dismissed

  int now = kOverlayNone;
  if (got == m_mi_ov_all) {
    now = kOverlayAll;
  } else {
    for (int i = 0; i < kMaxMenuRadars; ++i)
      if (got == m_mi_ov_radar[i]) now = i;
  }
  m_overlay_sel[canvas] = now;
  // Nesting only makes sense with both on one canvas, and picking "All" is
  // the ask for it: turn it on here rather than leave the operator to find
  // the preference by hand. Turning it back off stays theirs, as does the
  // preference when a single radar is picked instead.
  if (now == kOverlayAll && !m_prefs.nest_range) {
    m_prefs.nest_range = true;
    for (MayaraPpiWindow* w : m_windows)
      if (w) w->ApplyPrefs();
  }
  // The radar just put on this canvas has never had Range Auto act on it --
  // forget what the previous one last asked for, or a coincidentally equal
  // value would wrongly look like "already done".
  m_chart_range_last_want.erase(canvas);
  SaveConfig();
  // Asking to see a radar on the chart means asking it to run: a radar in
  // standby would draw nothing. One-shot, on the selection itself -- putting
  // it back in standby afterwards is the operator's call and is left alone.
  for (int i : OverlayRadars(canvas)) {
    RadarControls* c = m_client->ControlsAt(i);
    if (!c) continue;
    const ControlValue pw = c->Value("power");
    if (pw.has_value && pw.value < 2.0)
      m_client->SetControlAt(i, "power", "{\"value\":2}");
  }
  SyncAutoRange();
  RefreshContextMenu(canvas);
  GetOCPNCanvasWindow()->Refresh(false);
}

// Right-clicking pops the menu where the pointer is, so the canvas under the
// pointer is the canvas the menu belongs to.
int mayara_pi::CanvasUnderMouse() const {
  const wxPoint p = wxGetMousePosition();
  const int n = GetCanvasCount();
  for (int i = 0; i < n; ++i) {
    wxWindow* w = GetCanvasByIndex(i);
    if (!w) continue;
    if (wxRect(w->GetScreenPosition(), w->GetSize()).Contains(p)) return i;
  }
  return -1;
}

// Split the discovered radars into m_windows_count near-even groups. Window w
// gets radars [w*base + min(w,rem) ..], distributing the remainder to the first
// windows. Never more windows than radars.
std::vector<std::vector<int>> mayara_pi::RadarGroups() const {
  std::vector<std::vector<int>> groups;
  const int n = m_client ? m_client->RadarCount() : 0;
  if (n <= 0) return groups;
  const int w = std::max(1, std::min(m_windows_count, n));
  const int base = n / w, rem = n % w;
  int idx = 0;
  for (int g = 0; g < w; ++g) {
    const int count = base + (g < rem ? 1 : 0);
    std::vector<int> grp;
    for (int k = 0; k < count; ++k) grp.push_back(idx++);
    groups.push_back(std::move(grp));
  }
  return groups;
}

void mayara_pi::DestroyWindows(bool sync) {
  bool touched_aui = false;
  for (MayaraPpiWindow* win : m_windows) {
    if (!win) continue;
    win->ShowWindow(false);
    if (win->IsDocked()) {
      if (m_aui) {
        m_aui->DetachPane(win);
        touched_aui = true;
      }
      // sync: delete now so panel timers can't call a freed client during
      // teardown. async: defer (we may be inside a window's own handler).
      if (sync)
        delete win;
      else
        win->Destroy();
    } else if (wxFrame* f = win->HostFrame()) {
      if (sync)
        delete f;  // deletes its child content panel too
      else
        f->Destroy();
    }
  }
  if (touched_aui && m_aui) m_aui->Update();
  m_windows.clear();
}

bool mayara_pi::AnyWindowShown() const {
  for (MayaraPpiWindow* win : m_windows)
    if (win && win->IsWindowShown()) return true;
  return false;
}

void mayara_pi::ApplyThemeToWindows() {
  for (MayaraPpiWindow* win : m_windows)
    if (win) win->ApplyTheme(ThemeFor(m_color_scheme, m_menu_font_pt));
}

// (Re)create the radar windows from the current radar count and window count,
// preserving the user's show/hide intent.
void mayara_pi::RebuildWindows() {
  // Snapshot and persist current geometry before tearing down: the new
  // windows restore position from disk (RestoreWindowGeometry), which
  // otherwise only gets written at unload, so a move made earlier this
  // session -- not just in the last heartbeat tick -- would be lost.
  if (AnyWindowShown() && !m_ocpn_fullscreen) {
    CaptureWindowState();
    SaveWindowState();
  }
  DestroyWindows(/*sync=*/false);
  m_windows_radar_count = m_client ? m_client->RadarCount() : 0;
  std::vector<std::vector<int>> groups = RadarGroups();
  // No radars yet: still open one window bound to index 0 so the user sees the
  // "waiting for radar" UI; it starts showing radar 0 as soon as it connects.
  if (groups.empty()) groups.push_back({0});
  const bool docked = m_docked && m_aui;
  int pane_no = 0;
  for (const std::vector<int>& grp : groups) {
    MayaraPpiWindow* win = nullptr;
    if (docked) {
      win = new MayaraPpiWindow(m_aui->GetManagedWindow(), m_client.get(), grp);
      win->SetDockedHost(m_aui);
      const wxString pane_name = wxString::Format("mayara-%d", pane_no);
      // In DIPs: raw pixels made the column about a third as wide as the
      // controls on a tablet, and the power buttons ran off the screen. The
      // preferred width is capped so the chart keeps most of a small display.
      const wxWindow* host = m_aui->GetManagedWindow();
      const wxSize min_size = DipOf(host, wxSize(300, 240));
      wxSize best_size = DipOf(host, wxSize(420, 900));
      const wxRect area = wxDisplay(DisplayIndexOf(host)).GetClientArea();
      if (!area.IsEmpty())
        best_size.x = std::max(min_size.x, std::min(best_size.x,
                                                    area.width * 2 / 5));
      wxAuiPaneInfo pane;
      pane.Name(pane_name)
          .Caption(win->Title())
          .CaptionVisible(true)
          .DestroyOnClose(false)
          .Right()
          .Layer(1)  // outer layer: a full-height column right of the charts
          .Dockable(true)
          .Floatable(true)
          .CloseButton(true)
          .MinSize(min_size)
          .BestSize(best_size);
      // Restore this pane's saved AUI layout, then re-assert identity/caption.
      const wxString saved = SavedPaneInfo(pane_no);
      if (!saved.IsEmpty()) {
        m_aui->LoadPaneInfo(saved, pane);
        pane.Name(pane_name).Caption(win->Title()).MinSize(min_size);
      }
      // Shown/hidden is decided once, after every window in this rebuild
      // exists (see RestoreWindowShown()); AddPane just needs a starting
      // value so it has something to lay out from.
      pane.Hide();
      m_aui->AddPane(win, pane);
      // A dock resized by its sash is snapshotted right away instead of at
      // the next heartbeat tick, which a quit within that second would miss.
      // Deferred to the window's own queue: a size event can arrive in the
      // middle of a rebuild, when m_windows is not the final set yet, and a
      // window deleted before it runs (DeInit) takes the call with it.
      // OpenCPN calls DeInit before it lays out or tears down its panes at
      // exit, so no shutdown size gets captured this way. Full screen is read
      // live as well: m_ocpn_fullscreen only catches up on the heartbeat, and
      // going full screen is itself one of the resizes that lands here.
      win->Bind(wxEVT_SIZE, [this, win](wxSizeEvent& e) {
        e.Skip();
        win->CallAfter([this]() {
          if (!m_ocpn_fullscreen && !GetFullScreen() && m_windows_visible &&
              !m_windows.empty())
            CaptureWindowState();
        });
      });
      ++pane_no;
    } else {
      // wxFRAME_FLOAT_ON_PARENT, not wxSTAY_ON_TOP: the latter floats above
      // every application on macOS, not just OpenCPN, which is why this was
      // off by default for a long time (see m_ppi_stay_on_top). This style
      // ties it to the specific parent it was created with; a frame's style
      // cannot be changed later, so toggling it rebuilds the window.
      // No minimize box: this is a transient of the OpenCPN window, and a
      // window manager that groups transients with their parent (GNOME's
      // mutter does) iconifies all of OpenCPN when it is minimized. Seen on
      // Debian trixie with the PPI unticked, leaving just the controls.
      const long style = (wxDEFAULT_FRAME_STYLE & ~wxMINIMIZE_BOX) |
                         (m_ppi_stay_on_top ? wxFRAME_FLOAT_ON_PARENT : 0);
      // No larger than the screen: on a tablet 880 x 560 DIPs is wider and
      // taller than the display, and the icon bar at the right edge, with the
      // controls' menu button, was off it.
      wxSize initial = DipOf(m_parent_window, wxSize(880, 560));
      const wxRect area =
          wxDisplay(DisplayIndexOf(m_parent_window)).GetClientArea();
      if (!area.IsEmpty()) initial.DecTo(area.GetSize());
      auto* frame = new wxFrame(m_parent_window, wxID_ANY, wxEmptyString,
                                wxDefaultPosition, initial, style);
      win = new MayaraPpiWindow(frame, m_client.get(), grp);
      frame->SetTitle(win->Title());
      frame->SetMinSize(DipOf(frame, wxSize(480, 320)));
      auto* fs = new wxBoxSizer(wxVERTICAL);
      fs->Add(win, 1, wxEXPAND);
      frame->SetSizer(fs);
      win->SetFloatingHost(frame);
      // The plugin owns the window; hide instead of destroying on close.
      // Captured and saved right away rather than left to the next heartbeat
      // tick: AnyWindowShown() goes false the instant the last window closes,
      // which would otherwise skip the periodic capture for this exact change.
      frame->Bind(wxEVT_CLOSE_WINDOW, [this, win](wxCloseEvent& e) {
        win->ShowWindow(false);
        e.Veto();
        CaptureWindowState();
        SaveWindowState();
      });
    }
    win->ApplyTheme(ThemeFor(m_color_scheme, m_menu_font_pt));
    win->SetOverlayControl([this]() { return OverlayOnAny(); },
                           [this](bool on) {
                             SetOverlayAll(on);
                             SaveConfig();
                             GetOCPNCanvasWindow()->Refresh(false);
                           });
    win->SetSettingsControl([this, win]() { ShowSettings(win); });
    win->SetAutoLayoutControl([this]() { AutoLayoutWindows(/*reflow=*/true); });
#ifndef __ANDROID__  // no docking there (see LoadConfig)
    win->SetDockControl([this]() { return m_docked; },
                        [this](bool on) {
                          if (on == m_docked) return;
                          m_docked = on;
                          SaveConfig();
                          // Recreate in the new host mode, but not from inside a
                          // window's own control handler.
                          if (m_parent_window)
                            m_parent_window->CallAfter(
                                [this]() { RebuildWindows(); });
                        });
#endif
    win->SetNavProvider([this]() { return m_nav; });
    win->SetChartCursorProvider(
        [this](int radar) { return ChartCursorFor(radar); });
    win->SetAlarmSoundControl(
        [this]() { return m_guard_alarm_sound; },
        [this]() {
          m_guard_alarm_sound = !m_guard_alarm_sound;
          SaveConfig();
          // Every window shows this lozenge, not just the one clicked.
          for (MayaraPpiWindow* w : m_windows)
            if (w) w->Refresh();
        });
    win->SetHeadingProvider([this](int radar, double& deg) {
      return ResolveHeading(radar, &deg, nullptr);
    });
    // Costs nothing when logging is off: the panel only calls this when it is
    // set, and it is only set while the operator is asking.
    if (m_diag.log_level >= 2)
      win->SetPerfLog([this](const wxString& s) { Log(2, s); });
    win->SetOrientationHandlers(
        [this](const std::string& id) { return OrientationFor(id); },
        [this](const std::string& id, int o) { SetOrientationFor(id, o); });
    win->SetThresholdHandlers(
        [this](const std::string& id) { return ThresholdFor(id); },
        [this](const std::string& id, int l) { SetThresholdFor(id, l); });
    win->SetRangeAutoHandlers(
        [this](int idx) { return RadarInOverlay(idx); },
        [this](const std::string& id) { return RangeAutoFor(id); },
        [this](const std::string& id, bool on) { SetRangeAutoFor(id, on); });
    win->SetPrefsHandlers([this]() { return m_prefs; },
                          [this](const PpiPrefs& p) {
                            m_prefs = p;
                            SaveConfig();
                            // Every window shares these, not just this one.
                            for (MayaraPpiWindow* w : m_windows)
                              if (w) w->ApplyPrefs();
                          });
    const int win_no = static_cast<int>(m_windows.size());
    win->SetRadarChoiceHandlers(
        [this, win_no]() { return m_ppi_all_radars.count(win_no) > 0; },
        [this, win_no](bool on) {
          if (on)
            m_ppi_all_radars.insert(win_no);
          else
            m_ppi_all_radars.erase(win_no);
          SaveConfig();
        },
        [this, win_no]() {
          auto it = m_ppi_radar.find(win_no);
          return it == m_ppi_radar.end() ? std::string() : it->second;
        },
        [this, win_no](const std::string& id) {
          m_ppi_radar[win_no] = id;
          SaveConfig();
        });
    m_windows.push_back(win);
  }
  // Each window's own shown/hidden state, when it matches this rebuild;
  // otherwise every window just follows the master toggle.
  if (!RestoreWindowShown())
    for (MayaraPpiWindow* w : m_windows)
      if (w) w->ShowWindow(m_windows_visible);
  if (docked) {
    m_aui->Update();
  } else if (!RestoreWindowGeometry() && m_windows.size() > 1) {
    // Floating: restore saved positions or tile so they don't stack.
    AutoLayoutWindows(/*reflow=*/false);
  }
}

// Tile the radar windows to fill `area`. Landscape: a row-major grid
// (left-right, then next row). Portrait: a single column, top-to-bottom.
static void TileInArea(const std::vector<MayaraPpiWindow*>& wins,
                       const wxRect& area) {
  const int n = static_cast<int>(wins.size());
  if (n == 0) return;
  const bool portrait = area.height > area.width;
  const int cols =
      portrait ? 1 : std::max(1, static_cast<int>(std::ceil(std::sqrt((double)n))));
  const int rows = (n + cols - 1) / cols;
  for (int i = 0; i < n; ++i) {
    const int c = i % cols, r = i / cols;
    const int x0 = area.x + area.width * c / cols;
    const int x1 = area.x + area.width * (c + 1) / cols;
    const int y0 = area.y + area.height * r / rows;
    const int y1 = area.y + area.height * (r + 1) / rows;
    if (wins[i]) wins[i]->SetWindowRect(wxRect(x0, y0, x1 - x0, y1 - y0));
  }
}

void mayara_pi::AutoLayoutWindows(bool reflow_ocpn) {
  if (m_windows.empty() || m_docked) return;  // AUI manages docked panes
  wxWindow* frame =
      m_parent_window ? wxGetTopLevelParent(m_parent_window) : nullptr;
  int main_disp = frame ? wxDisplay::GetFromWindow(frame) : wxNOT_FOUND;
  if (main_disp == wxNOT_FOUND) main_disp = 0;
  const unsigned n_disp = wxDisplay::GetCount();

  if (n_disp > 1) {
    // Put the radars on a display the main window is NOT on and let them share
    // that whole screen; the main window can then fill its own screen.
    unsigned target = (static_cast<unsigned>(main_disp) + 1) % n_disp;
    if (target == static_cast<unsigned>(main_disp)) target = 0;
    TileInArea(m_windows, wxDisplay(target).GetClientArea());
    if (reflow_ocpn && frame) {
      const wxRect ma =
          wxDisplay(static_cast<unsigned>(main_disp)).GetClientArea();
      frame->SetSize(ma.x, ma.y, ma.width, ma.height);
    }
    return;
  }

  // Single display: OpenCPN fills the left, radars stack down the right.
  const wxRect area =
      wxDisplay(static_cast<unsigned>(main_disp)).GetClientArea();
  const int radar_w = std::max(360, area.width * 38 / 100);
  if (reflow_ocpn && frame)
    frame->SetSize(area.x, area.y, area.width - radar_w, area.height);
  TileInArea(m_windows,
             wxRect(area.x + area.width - radar_w, area.y, radar_w,
                    area.height));
}

void mayara_pi::SyncRadarFullScreen(bool on) {
  if (m_docked) return;  // docked panes ride OpenCPN's own full screen
  if (!on) {
    // A window the operator put in full screen themselves stays there.
    for (MayaraPpiWindow* w : m_windows)
      if (w && !w->IsUserFullScreen()) w->LeaveFullScreen();
    return;
  }
  wxWindow* frame =
      m_parent_window ? wxGetTopLevelParent(m_parent_window) : nullptr;
  const int ocpn_disp = frame ? wxDisplay::GetFromWindow(frame) : wxNOT_FOUND;
  const unsigned nd = wxDisplay::GetCount();
  for (unsigned d = 0; d < nd; ++d) {
    if (static_cast<int>(d) == ocpn_disp) continue;  // leave OpenCPN's screen
    // Which shown radar windows currently live on display d. A display one
    // of them already fills at the operator's request is theirs; leave it.
    std::vector<MayaraPpiWindow*> on_d;
    bool taken = false;
    for (MayaraPpiWindow* w : m_windows) {
      if (!w || !w->IsWindowShown()) continue;
      const wxRect r = w->WindowRect();
      const wxPoint mid(r.x + r.width / 2, r.y + r.height / 2);
      if (static_cast<unsigned>(wxDisplay::GetFromPoint(mid)) != d) continue;
      if (w->IsUserFullScreen())
        taken = true;
      else
        on_d.push_back(w);
    }
    if (taken || on_d.empty()) continue;
    const wxRect area = wxDisplay(d).GetGeometry();  // whole screen
    const int k = static_cast<int>(on_d.size());
    if (k == 1) {
      on_d[0]->EnterFullScreen(area, /*solo=*/true);
      continue;
    }
    // Two or more share the screen: split it (aspect decides the direction).
    const bool portrait = area.height > area.width;
    const int cols =
        portrait ? 1 : std::max(1, static_cast<int>(std::ceil(std::sqrt((double)k))));
    const int rows = (k + cols - 1) / cols;
    for (int i = 0; i < k; ++i) {
      const int c = i % cols, r = i / cols;
      const wxRect t(area.x + area.width * c / cols,
                     area.y + area.height * r / rows, area.width / cols,
                     area.height / rows);
      on_d[i]->EnterFullScreen(t, /*solo=*/false);
    }
  }
}

void mayara_pi::TogglePpiWindow() {
  const bool turning_on = !AnyWindowShown();
  // Capture each window's own state before they all go uniformly hidden
  // below -- once that happens every window reads the same, and the next
  // heartbeat tick has nothing left to tell them apart by (it skips the
  // capture entirely while the group is off; see the heartbeat above).
  if (!turning_on) CaptureWindowState();
  m_windows_visible = turning_on;
  const int radar_count = m_client ? m_client->RadarCount() : 0;
  if (m_windows_visible &&
      (m_windows.empty() || m_windows_radar_count != radar_count))
    RebuildWindows();  // build, or rebuild for a changed radar set
  if (m_windows_visible) {
    // Each window's own last shown/hidden state, when available -- a
    // blanket show would bring back a window closed on its own along with
    // the rest of the group. But this is an explicit "show" action: if
    // every window individually saved as hidden, restoring that literally
    // would show nothing and leave this same toggle unable to do anything
    // different next time -- fall back to showing everything instead.
    if (!RestoreWindowShown() || !AnyWindowShown())
      for (MayaraPpiWindow* win : m_windows)
        if (win) win->ShowWindow(true);
  } else {
    for (MayaraPpiWindow* win : m_windows)
      if (win) win->ShowWindow(false);
  }
  SetToolbarItemState(m_tool_id, m_windows_visible);
  if (m_windows_visible) CaptureWindowState();
}

// What this chart is showing, in real metres, for "chart scale sets range".
// Same Mercator correction as the overlay itself: view_scale_ppm is pixels per
// Mercator metre. The radius is half the shorter side, i.e. the largest circle
// the canvas holds -- a radar covering that covers the chart.
void mayara_pi::RecordCanvasRadius(PlugIn_ViewPort* vp, int canvasIndex) {
  const double coslat = std::max(0.02, std::cos(vp->clat * M_PI / 180.0));
  const double ppm = vp->view_scale_ppm / coslat;
  if (ppm > 0) {
    m_canvas_radius_m[canvasIndex] =
        0.5 * std::min(vp->pix_width, vp->pix_height) / ppm;
    m_canvas_ppm[canvasIndex] = ppm;
  }
}

// The radars this canvas draws, longest range first, so each is drawn as an
// annulus out to its own range and the shortest owns the middle.
std::vector<mayara_pi::OverlayItem> mayara_pi::OverlayItems(int canvasIndex) {
  std::vector<OverlayItem> items;
  for (int i : OverlayRadars(canvasIndex)) {
    RadarState* st = m_client->StateAt(i);
    if (st && st->RangeMeters() > 0) items.push_back({i, st->RangeMeters()});
  }
  std::sort(items.begin(), items.end(),
            [](const OverlayItem& a, const OverlayItem& b) {
              return a.range > b.range;
            });
  return items;
}

// The chart without OpenGL. OpenCPN calls this instead of the GL callback when
// hardware acceleration is off, and until now the plugin inherited the base
// class no-op -- so the overlay simply vanished, while the PPI (which never
// used GL: it is a wxPanel blitting a CPU-rendered bitmap) carried on. Same
// geometry as the GL path, same cached disc, drawn through wxGraphicsContext
// because a plain wxDC has no alpha.
#if wxUSE_GRAPHICS_CONTEXT
bool mayara_pi::RenderOverlayMultiCanvas(wxDC& dc, PlugIn_ViewPort* vp,
                                         int canvasIndex, int priority) {
  if (!OverlayOn(canvasIndex) || !m_client || !vp || !vp->bValid) return false;
  if (priority != OVERLAY_LEGACY) return false;
  RecordCanvasRadius(vp, canvasIndex);
  const int n = m_client->RadarCount();
  if (n == 0) return false;
  if (static_cast<int>(m_overlay_bmp.size()) != n) m_overlay_bmp.assign(n, OverlayBmp{});

  std::vector<OverlayItem> items = OverlayItems(canvasIndex);
  if (items.empty()) return false;

  std::unique_ptr<wxGraphicsContext> gc(
      wxGraphicsContext::CreateFromUnknownDC(dc));
  if (!gc) return false;

  // The viewport is in physical pixels; a wxDC on a HiDPI screen draws in
  // logical points. GL never had to care -- its viewport is physical too -- so
  // on a Retina display every coordinate here was twice what it should be and
  // the picture ended up in the bottom-right corner. Measure the ratio from
  // the canvas rather than trusting GetContentScaleFactor(), which reports 1
  // for this DC.
  double scale = 1.0;
  if (wxWindow* cw = GetCanvasByIndex(canvasIndex)) {
    const wxSize cs = cw->GetClientSize();
    if (cs.x > 0 && vp->pix_width > 0)
      scale = static_cast<double>(cs.x) / vp->pix_width;
  }
  if (std::fabs(scale - 1.0) > 0.01) gc->Scale(scale, scale);

  // Once per canvas geometry, not once per frame: this says how the plugin is
  // mapping to the screen, and that only changes when the window does.
  if (m_diag.log_level >= 2) {
    const wxString shape = wxString::Format("%dx%d@%.3f", vp->pix_width,
                                            vp->pix_height, scale);
    if (m_last_dc_shape[canvasIndex] != shape) {
      m_last_dc_shape[canvasIndex] = shape;
      Log(2, wxString::Format("DC overlay: canvas %d, vp %dx%d, coordinate "
                              "scale %.3f",
                              canvasIndex, vp->pix_width, vp->pix_height,
                              scale));
    }
  }
  gc->BeginLayer(m_prefs.overlay_alpha / 100.0);
  bool drew = false;
  for (size_t k = 0; k < items.size(); ++k) {
    const double inner =
        (k + 1 < items.size())
            ? static_cast<double>(items[k + 1].range) / items[k].range
            : 0.0;
    if (DrawRadarOverlayDC(gc.get(), items[k].idx, vp, inner)) drew = true;
  }
  if (m_prefs.overlay_zones)
    for (const OverlayItem& it : items) DrawZonesOverlayDC(gc.get(), it.idx, vp);
  gc->EndLayer();
  return drew;
}

bool mayara_pi::DrawRadarOverlayDC(wxGraphicsContext* gc, int index,
                                   PlugIn_ViewPort* vp, double inner_frac) {
  RadarState* state = m_client->StateAt(index);
  if (!state) return false;
  const uint32_t range_m = state->RangeMeters();
  if (range_m == 0) return false;

  double lat = 0.0, lon = 0.0, heading = 0.0;
  if (!ResolvePosition(index, &lat, &lon, nullptr)) return false;
  if (!ResolveHeading(index, &heading, nullptr)) return false;

  wxPoint centre;
  GetCanvasPixLL(vp, &centre, lat, lon);
  if (std::abs(centre.x) > 1000000 || std::abs(centre.y) > 1000000) return false;
  const double coslat = std::max(0.02, std::cos(lat * M_PI / 180.0));
  const double radius_px = range_m * vp->view_scale_ppm / coslat;
  if (radius_px < 1.0) return false;
  const double rot_deg = heading + vp->rotation * 180.0 / M_PI;

  // Rasterising is per pixel on the CPU here, so the disc is capped and scaled
  // up by the blit when the chart is zoomed in past it. GL had no such worry.
  const int size = std::max(4, std::min(1536, static_cast<int>(radius_px * 2)));
  const int rot10 = static_cast<int>(rot_deg * 10) % 3600;

  OverlayBmp& cache = m_overlay_bmp[index];
  if (!cache.bmp.IsOk() || cache.gen != state->Generation() ||
      cache.size != size || cache.rot10 != rot10 ||
      std::fabs(cache.inner - inner_frac) > 0.001) {
    std::vector<uint8_t> rgba(static_cast<size_t>(size) * size * 4);
    uint64_t drawn_gen = 0;
    if (!state->RenderOverlayRGBA(rgba.data(), size, rot_deg, inner_frac,
                                  &drawn_gen))
      return false;
    // wxImage wants the colour and the alpha in separate buffers, and takes
    // ownership of both.
    unsigned char* rgb = static_cast<unsigned char*>(malloc(static_cast<size_t>(size) * size * 3));
    unsigned char* alpha = static_cast<unsigned char*>(malloc(static_cast<size_t>(size) * size));
    if (!rgb || !alpha) {
      free(rgb);
      free(alpha);
      return false;
    }
    for (size_t i = 0; i < static_cast<size_t>(size) * size; ++i) {
      rgb[i * 3 + 0] = rgba[i * 4 + 0];
      rgb[i * 3 + 1] = rgba[i * 4 + 1];
      rgb[i * 3 + 2] = rgba[i * 4 + 2];
      alpha[i] = rgba[i * 4 + 3];
    }
    cache.bmp = wxBitmap(wxImage(size, size, rgb, alpha));
    cache.gen = drawn_gen;  // what was drawn, not what has arrived since
    cache.size = size;
    cache.rot10 = rot10;
    cache.inner = inner_frac;
  }
  if (!cache.bmp.IsOk()) return false;
  gc->DrawBitmap(cache.bmp, centre.x - radius_px, centre.y - radius_px,
                 radius_px * 2, radius_px * 2);
  if (m_diag.log_level >= 2 && ++m_dc_frames % 100 == 0)
    Log(2, wxString::Format(
               "DC overlay: radar %d centre %d,%d radius %.0f raster %d "
               "rot %.1f",
               index, centre.x, centre.y, radius_px, size, rot_deg));
  return true;
}

void mayara_pi::DrawZonesOverlayDC(wxGraphicsContext* gc, int index,
                                   PlugIn_ViewPort* vp) {
  RadarControls* ctrl = m_client ? m_client->ControlsAt(index) : nullptr;
  if (!ctrl) return;
  double lat = 0.0, lon = 0.0, heading = 0.0;
  if (!ResolvePosition(index, &lat, &lon, nullptr)) return;
  if (!ResolveHeading(index, &heading, nullptr)) return;

  wxPoint centre;
  GetCanvasPixLL(vp, &centre, lat, lon);
  const double coslat = std::max(0.02, std::cos(lat * M_PI / 180.0));
  const double ppm = vp->view_scale_ppm / coslat;
  const double base = (heading + vp->rotation * 180.0 / M_PI) * M_PI / 180.0 -
                      M_PI / 2.0;

  for (int z = 0; z < 2; ++z) {
    ZoneRing ring;
    if (!GuardZoneRing(ctrl->Value(kGuardZoneIds[z]), base, ppm, &ring))
      continue;
    const double r_in = ring.r_in, r_out = ring.r_out;
    const double a0 = ring.a0, a1 = ring.a1;
    const bool whole = ring.whole;
    const Rgba& f = kGuardZoneStyles[z].fill;
    const Rgba& l = kGuardZoneStyles[z].stroke;

    wxGraphicsPath path = gc->CreatePath();
    if (whole) {
      // Two full circles in one path: the odd-even rule leaves the hole.
      path.AddCircle(centre.x, centre.y, r_out);
      path.AddCircle(centre.x, centre.y, r_in);
    } else {
      path.MoveToPoint(centre.x + r_in * std::cos(a0),
                       centre.y + r_in * std::sin(a0));
      path.AddLineToPoint(centre.x + r_out * std::cos(a0),
                          centre.y + r_out * std::sin(a0));
      path.AddArc(centre.x, centre.y, r_out, a0, a1, true);
      path.AddLineToPoint(centre.x + r_in * std::cos(a1),
                          centre.y + r_in * std::sin(a1));
      path.AddArc(centre.x, centre.y, r_in, a1, a0, false);
      path.CloseSubpath();
    }
    gc->SetBrush(wxBrush(wxColour(f.r, f.g, f.b, f.a)));
    gc->SetPen(wxPen(wxColour(l.r, l.g, l.b, l.a), 1));
    gc->FillPath(path, wxODDEVEN_RULE);
    gc->StrokePath(path);
  }
}

#else
// A wx without graphics contexts (OpenCPN on Android, wxQt) has no alpha on
// a plain wxDC. Such builds always draw the chart through OpenGL anyway.
bool mayara_pi::RenderOverlayMultiCanvas(wxDC&, PlugIn_ViewPort*, int, int) {
  return false;
}
#endif  // wxUSE_GRAPHICS_CONTEXT

bool mayara_pi::RenderGLOverlayMultiCanvas(wxGLContext* pcontext,
                                           PlugIn_ViewPort* vp, int canvasIndex,
                                           int priority) {
  if (!OverlayOn(canvasIndex) || !m_client || !vp || !vp->bValid)
    return false;
  // OpenCPN calls this once per priority level per frame. Draw only at the
  // legacy chart-overlay layer; the higher passes (OVER_EMBOSS/OVER_UI) render
  // on top of the toolbar and chart bar, so drawing there paints over them.
  if (priority != OVERLAY_LEGACY) return false;
  RecordCanvasRadius(vp, canvasIndex);
  const int n = m_client->RadarCount();
  if (n == 0) return false;
  if (static_cast<int>(m_overlay_tex.size()) != n)
    m_overlay_tex.assign(n, OverlayTex{});

  // Collect radars that have data, sorted by range descending so the longest
  // range is drawn first and the shortest composites on top (short-range inner
  // disc, longer-range annulus beyond it).
  std::vector<OverlayItem> items = OverlayItems(canvasIndex);
  if (items.empty()) return false;

  if (!m_gl) m_gl.reset(new GlOverlay);
  if (!m_gl->Begin(vp->pix_width, vp->pix_height)) return false;

  // Each radar is drawn as an annulus from the next-shorter shown radar's range
  // out to its own range; the shortest is a full disc. So the shorter radar
  // occludes the longer one within its radius.
  bool drew = false;
  for (size_t k = 0; k < items.size(); ++k) {
    const double inner =
        (k + 1 < items.size())
            ? static_cast<double>(items[k + 1].range) / items[k].range
            : 0.0;
    if (DrawRadarOverlay(items[k].idx, vp, inner)) drew = true;
  }

  // Guard zones over the chart, in the same colours as the PPI so a zone reads
  // as the same thing in both places.
  if (m_prefs.overlay_zones)
    for (const OverlayItem& it : items) DrawZonesOverlay(it.idx, vp);
  m_gl->End();
  return drew;
}

bool mayara_pi::DrawRadarOverlay(int index, PlugIn_ViewPort* vp,
                                 double inner_frac) {
  RadarState* state = m_client->StateAt(index);
  if (!state) return false;
  const uint32_t range_m = state->RangeMeters();
  if (range_m == 0) return false;

  double lat = 0.0, lon = 0.0;
  if (!ResolvePosition(index, &lat, &lon, nullptr)) return false;

  OverlayTex& t = m_overlay_tex[index];
  // A context OpenCPN replaced took the texture with it: make a new one and
  // upload again. Only a name that was uploaded to is checked -- a name is
  // a texture once bound, and one still waiting for its first picture is not.
  if (t.tex != 0 && t.gen != ~0ull && !glIsTexture(t.tex)) t.tex = 0;
  if (t.tex == 0) {
    glGenTextures(1, &t.tex);
    t.gen = ~0ull;
  }
  const uint64_t gen = state->Generation();
  if (gen != t.gen) {
    const int size = state->CopyDisc(m_overlay_disc);
    if (size <= 0) return false;
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size, size, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, m_overlay_disc.data());
    t.gen = gen;
  }

  wxPoint center;
  GetCanvasPixLL(vp, &center, lat, lon);
  if (std::abs(center.x) > 1000000 || std::abs(center.y) > 1000000)
    return false;
  // view_scale_ppm is pixels per *Mercator* metre, not per real metre:
  // OpenCPN's toSM() maps easting as dlon*R, leaving out the cos(lat) that
  // turns it into ground distance. The true local scale at latitude phi is
  // therefore view_scale_ppm / cos(phi) -- using the raw value draws the
  // overlay cos(lat) too small (40% short at 53N). radar_pi sidesteps this by
  // measuring pix_height against the great-circle height of the viewport; the
  // closed form is equivalent and exact at the radar's own latitude.
  const double coslat =
      std::max(0.02, std::cos(lat * M_PI / 180.0));  // clamped near the poles
  const double radius_px = range_m * vp->view_scale_ppm / coslat;
  if (radius_px < 1.0) return false;

  double heading = 0.0;
  if (!ResolveHeading(index, &heading, nullptr)) return false;
  const double rot_deg = heading + vp->rotation * 180.0 / M_PI;

  // Annulus from inner_frac out (the inner circle is left to a shorter-range
  // radar), or the whole disc when inner_frac is 0.
  const float alpha = m_prefs.overlay_alpha / 100.0f;
  m_gl->TexturedStrip(
      t.tex, EchoDiscStrip(center.x, center.y, radius_px, rot_deg, inner_frac),
      m_radar_intensity, m_radar_intensity, m_radar_intensity, alpha);
  return true;
}

// The guard zones of one radar, drawn on the chart. Geometry matches
// DrawGuardZones on the PPI: bow-relative radians, metres, and the same
// 1/cos(lat) correction the echo disc uses -- without it a zone would sit at a
// different distance from the echoes it is watching.
void mayara_pi::DrawZonesOverlay(int index, PlugIn_ViewPort* vp) {
  RadarControls* ctrl = m_client ? m_client->ControlsAt(index) : nullptr;
  RadarState* state = m_client ? m_client->StateAt(index) : nullptr;
  if (!ctrl || !state) return;

  double lat = 0.0, lon = 0.0;
  if (!ResolvePosition(index, &lat, &lon, nullptr)) return;
  wxPoint centre;
  GetCanvasPixLL(vp, &centre, lat, lon);
  const double coslat = std::max(0.02, std::cos(lat * M_PI / 180.0));
  const double ppm = vp->view_scale_ppm / coslat;

  double heading = 0.0;
  if (!ResolveHeading(index, &heading, nullptr)) return;
  // Screen angle trails the bearing by 90 degrees, and the chart may be
  // rotated under us.
  const double base = (heading + vp->rotation * 180.0 / M_PI) * M_PI / 180.0 -
                      M_PI / 2.0;

  for (int z = 0; z < 2; ++z) {
    ZoneRing ring;
    if (!GuardZoneRing(ctrl->Value(kGuardZoneIds[z]), base, ppm, &ring))
      continue;
    const ZoneShape shape = GuardZoneShape(ring, centre.x, centre.y);
    m_gl->FillStrip(shape.fill, kGuardZoneStyles[z].fill);
    m_gl->LineStrip(shape.inner_edge, kGuardZoneStyles[z].stroke);
    m_gl->LineStrip(shape.outer_edge, kGuardZoneStyles[z].stroke);
  }
}

void mayara_pi::SetPositionFixEx(PlugIn_Position_Fix_Ex& pfix) {
#if MAYARA_LOCAL_SERVER
  m_ocpn_started = true;
  ForwardNavToServer(pfix);
#endif
  m_ownship_lat = pfix.Lat;
  m_ownship_lon = pfix.Lon;
  m_ownship_cog = pfix.Cog;
  m_heading_true = pfix.Hdt;

  // NaN-tolerant fill of the shared nav state for the PPI overlays.
  m_nav.lat = pfix.Lat;
  m_nav.lon = pfix.Lon;
  m_nav.valid = !std::isnan(pfix.Lat) && !std::isnan(pfix.Lon) &&
                (pfix.Lat != 0.0 || pfix.Lon != 0.0);
  m_nav.has_cog = !std::isnan(pfix.Cog) && pfix.Cog >= 0.0;
  m_nav.cog = m_nav.has_cog ? pfix.Cog : 0.0;
  m_nav.sog = std::isnan(pfix.Sog) ? 0.0 : pfix.Sog;
  m_nav.has_hdt = !std::isnan(pfix.Hdt) && pfix.Hdt >= 0.0 && pfix.Hdt < 360.0;
  m_nav.hdt = m_nav.has_hdt ? pfix.Hdt : 0.0;
  if (m_nav.has_hdt) m_hdt_ms = DiagNowMs();

  // Which of these OpenCPN actually supplies is the first question when the
  // picture is in the wrong place, so log the transitions.
  const int now_flags = (m_nav.valid ? 1 : 0) | (m_nav.has_cog ? 2 : 0) |
                        (m_nav.has_hdt ? 4 : 0);
  if (now_flags != m_fix_flags) {
    m_fix_flags = now_flags;
    Log(2, wxString::Format(
               "OpenCPN fix: position %s, COG %s, heading %s (lat %.5f lon "
               "%.5f cog %.1f sog %.1f hdt %.1f)",
               m_nav.valid ? "yes" : "no", m_nav.has_cog ? "yes" : "no",
               m_nav.has_hdt ? "yes" : "no", m_nav.lat, m_nav.lon, m_nav.cog,
               m_nav.sog, m_nav.hdt));
  }
}

// --- Chart cursor ----------------------------------------------------------

void mayara_pi::SetCursorLatLon(double lat, double lon) {
  m_cursor_lat = lat;
  m_cursor_lon = lon;
}

// Never claims the event: the chart keeps doing what it does with the click,
// this only remembers where it was. Left drops the PPI marker, right is where
// the context menu's target entries act -- taken here rather than when the
// menu opens, since the pointer has moved onto the menu by then.
bool mayara_pi::MouseEventHook(wxMouseEvent& event) {
  if (std::isnan(m_cursor_lat) || std::isnan(m_cursor_lon)) return false;
  if (event.LeftDown()) {
    m_mark_lat = m_cursor_lat;
    m_mark_lon = m_cursor_lon;
  } else if (event.RightDown()) {
    m_rclick_lat = m_cursor_lat;
    m_rclick_lon = m_cursor_lon;
  }
  return false;
}

bool mayara_pi::PolarFrom(int radar, double lat, double lon, double* brg_deg,
                          double* dist_m) const {
  if (std::isnan(lat) || std::isnan(lon)) return false;
  double rlat = 0, rlon = 0;
  if (!ResolvePosition(radar, &rlat, &rlon, nullptr)) return false;
  double brg = 0, dist_nm = 0;
  // Destination first: the API header documents the first pair as the start,
  // but georef.cpp computes the bearing from the second pair to the first,
  // and every plugin in the OpenCPN tree calls it that way round.
  DistanceBearingMercator_Plugin(lat, lon, rlat, rlon, &brg, &dist_nm);
  if (std::isnan(brg) || std::isnan(dist_nm)) return false;
  *brg_deg = brg;
  *dist_m = dist_nm * 1852.0;
  return true;
}

ChartCursor mayara_pi::ChartCursorFor(int radar) const {
  ChartCursor cc;
  cc.live = PolarFrom(radar, m_cursor_lat, m_cursor_lon, &cc.live_brg,
                      &cc.live_m);
  cc.mark = PolarFrom(radar, m_mark_lat, m_mark_lon, &cc.mark_brg, &cc.mark_m);
  return cc;
}

bool mayara_pi::CanvasHasTargets(int canvas) const {
  if (!m_client) return false;
  for (int i : OverlayRadars(canvas))
    for (const RadarTarget& t : m_client->TargetsAt(i))
      if (t.status != RadarTarget::kLost) return true;
  return false;
}

bool mayara_pi::RadarTransmitting(int radar) const {
  RadarControls* c = m_client ? m_client->ControlsAt(radar) : nullptr;
  const ControlValue pw = c ? c->Value("power") : ControlValue();
  return !(pw.has_value && pw.value < 2.0);
}

// With two radars nested, the inner one has the finer picture of anything it
// reaches, so prefer it; a point beyond every radar's range goes to the
// longest, which is the one that might still see it once ranged out. Each
// radar measures the point from its own position: without an OpenCPN fix
// they run on what their own spokes say, which need not agree.
int mayara_pi::RadarForTarget(int canvas, double lat, double lon,
                              double* brg_deg, double* dist_m) const {
  int best = -1, longest = -1;
  double best_range = 0, longest_range = -1;
  double best_brg = 0, best_dist = 0, longest_brg = 0, longest_dist = 0;
  for (int i : OverlayRadars(canvas)) {
    if (!RadarTransmitting(i)) continue;
    double brg = 0, dist = 0;
    if (!PolarFrom(i, lat, lon, &brg, &dist)) continue;
    RadarState* st = m_client->StateAt(i);
    const double range = st ? st->RangeMeters() : 0;
    if (range > longest_range) {
      longest_range = range;
      longest = i;
      longest_brg = brg;
      longest_dist = dist;
    }
    if (range >= dist && (best < 0 || range < best_range)) {
      best = i;
      best_range = range;
      best_brg = brg;
      best_dist = dist;
    }
  }
  if (best >= 0) {
    *brg_deg = best_brg;
    *dist_m = best_dist;
    return best;
  }
  *brg_deg = longest_brg;
  *dist_m = longest_dist;
  return longest;
}

void mayara_pi::AcquireTargetAtRightClick(int canvas) {
  if (!m_client) return;
  // A right click that reached the menu always set this; the pointer
  // position is the fallback for a host that never called the mouse hook.
  const double lat = std::isnan(m_rclick_lat) ? m_cursor_lat : m_rclick_lat;
  const double lon = std::isnan(m_rclick_lon) ? m_cursor_lon : m_rclick_lon;
  double brg = 0, dist = 0;
  const int radar = RadarForTarget(canvas, lat, lon, &brg, &dist);
  if (radar < 0) {
    // A radar in standby tracks nothing, and the server would only refuse.
    Log(1, "Acquire target: no transmitting radar on this chart");
    return;
  }
  Log(2, wxString::Format("Acquire target on radar %d at %.1f deg, %.0f m",
                          radar, brg, dist));
  m_client->AcquireTargetAt(radar, brg, dist);
}

// The target nearest the right click, across every radar the canvas shows,
// within the same on-screen reach the PPI uses for a double click on one.
void mayara_pi::DeleteTargetAtRightClick(int canvas) {
  if (!m_client) return;
  const double lat = std::isnan(m_rclick_lat) ? m_cursor_lat : m_rclick_lat;
  const double lon = std::isnan(m_rclick_lon) ? m_cursor_lon : m_rclick_lon;
  const auto ppm = m_canvas_ppm.find(canvas);
  const double reach_m = ppm != m_canvas_ppm.end() && ppm->second > 0
                             ? 12.0 / ppm->second
                             : 0.0;
  if (reach_m <= 0) return;

  int best_radar = -1;
  uint64_t best_id = 0;
  double best_d = reach_m;
  for (int i : OverlayRadars(canvas)) {
    double brg = 0, dist = 0;
    if (!PolarFrom(i, lat, lon, &brg, &dist)) continue;
    const double cx = dist * std::sin(brg * M_PI / 180.0);
    const double cy = dist * std::cos(brg * M_PI / 180.0);
    for (const RadarTarget& t : m_client->TargetsAt(i)) {
      if (t.status == RadarTarget::kLost || t.distance_m <= 0) continue;
      const double tx = t.distance_m * std::sin(t.bearing_deg * M_PI / 180.0);
      const double ty = t.distance_m * std::cos(t.bearing_deg * M_PI / 180.0);
      const double d = std::hypot(tx - cx, ty - cy);
      if (d <= best_d) {
        best_d = d;
        best_radar = i;
        best_id = t.id;
      }
    }
  }
  if (best_radar < 0) {
    Log(2, "Delete target: nothing within reach of the click");
    return;
  }
  m_client->CancelTargetAt(best_radar, best_id);
}

void mayara_pi::DeleteAllTargets(int canvas) {
  if (!m_client) return;
  for (int i : OverlayRadars(canvas))
    for (const RadarTarget& t : m_client->TargetsAt(i))
      if (t.status != RadarTarget::kLost) m_client->CancelTargetAt(i, t.id);
}

void mayara_pi::SetColorScheme(PI_ColorScheme cs) {
  m_color_scheme = cs;
  const MayaraTheme t = ThemeFor(cs, m_menu_font_pt);
  m_radar_intensity = t.radar_intensity;
  if (m_client) m_client->SetAllIntensity(t.radar_intensity);
  ApplyThemeToWindows();
}
