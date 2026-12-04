// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <fstream>
#include <map>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <string>
#include <vector>

#include "helper_protocol.hpp"
#include "screen_checks.hpp"
#include "screen_region.hpp"
#include "screen_signature.hpp"
#include "screen_state.hpp"

// The plugin singleton NSC_WRAP_DLL() would provide; the filter's logging
// goes through it.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

using namespace check_screen;
namespace fs = boost::filesystem;

namespace {

// ---------------------------------------------------------------------------
// Synthetic screens
// ---------------------------------------------------------------------------

struct bitmap {
  int width;
  int height;
  std::vector<std::uint8_t> px;  // BGRA
  bitmap(const int w, const int h, const std::uint8_t r, const std::uint8_t g, const std::uint8_t b)
      : width(w), height(h), px(static_cast<std::size_t>(w) * h * 4) {
    fill(0, 0, w, h, r, g, b);
  }
  void fill(const int x0, const int y0, const int x1, const int y1, const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) {
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x) {
        std::uint8_t *p = &px[(static_cast<std::size_t>(y) * width + x) * 4];
        p[0] = b;
        p[1] = g;
        p[2] = r;
        p[3] = 255;
      }
  }
  signature sig() const { return downscale_bgra(px.data(), width, height, width * 4); }
};

// A "page": white background with dark text-like bars in a layout chosen by
// `seed`, so two seeds are two different pages of the same style.
signature page(const int seed) {
  bitmap b(640, 480, 255, 255, 255);
  b.fill(0, 0, 640, 60, 20, 60, 160);  // the same blue header on every page
  for (int line = 0; line < 12; ++line) {
    const int y = 90 + line * 30;
    const int len = 100 + ((seed * 7919 + line * 104729) % 480);
    const int indent = ((seed * 31 + line * 17) % 5) * 20;
    b.fill(20 + indent, y, 20 + indent + len, y + 12, 30, 30, 30);
  }
  return b.sig();
}

// A dashboard: header, then four coloured chart tiles on a light page.
signature dashboard(const int variant) {
  bitmap b(640, 480, 245, 245, 245);
  b.fill(0, 0, 640, 60, 20, 60, 160);
  b.fill(20, 80, 310, 270, 40, 150, 90);
  b.fill(330, 80, 620, 270, 230, 140, 30);
  b.fill(20, 290, 310, 460, 60, 110, 200);
  b.fill(330, 290, 620, 460, 200, 60, 60);
  // The figures in the tiles change from one refresh to the next.
  b.fill(40 + variant * 7, 100, 120 + variant * 5, 120, 255, 255, 255);
  b.fill(350, 100 + variant * 3, 430, 120 + variant * 3, 255, 255, 255);
  return b.sig();
}

// A browser's "can't reach this page": white, an icon and two lines of grey
// text.
signature error_page() {
  bitmap b(640, 480, 255, 255, 255);
  b.fill(100, 120, 140, 160, 120, 120, 120);
  b.fill(100, 180, 460, 200, 60, 60, 60);
  b.fill(100, 215, 380, 227, 130, 130, 130);
  return b.sig();
}

signature flat(const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) { return bitmap(64, 64, r, g, b).sig(); }

const cell_mask kNoMask;

}  // namespace

// ===========================================================================
// Signatures
// ===========================================================================

TEST(ScreenSignature, FlatColourSurvivesTheAverageExactly) {
  const signature s = flat(12, 200, 99);
  for (const rgb &c : s.cells) {
    EXPECT_EQ(c.r, 12);
    EXPECT_EQ(c.g, 200);
    EXPECT_EQ(c.b, 99);
  }
}

TEST(ScreenSignature, AveragesAreaIntoCells) {
  // Left half black, right half white: cells split cleanly at column 16.
  bitmap b(64, 32, 0, 0, 0);
  b.fill(32, 0, 64, 32, 255, 255, 255);
  const signature s = b.sig();
  EXPECT_EQ(s.cells[0].r, 0);
  EXPECT_EQ(s.cells[15].r, 0);
  EXPECT_EQ(s.cells[16].r, 255);
  EXPECT_EQ(s.cells[kCells - 1].r, 255);
}

TEST(ScreenSignature, BitmapSmallerThanTheGridRepeatsPixels) {
  bitmap b(2, 2, 0, 0, 0);
  b.fill(1, 0, 2, 2, 255, 0, 0);
  const signature s = b.sig();
  EXPECT_EQ(s.cells[0].r, 0);
  EXPECT_EQ(s.cells[kGrid - 1].r, 255);
}

TEST(ScreenSignature, RejectsBadBitmaps) {
  std::vector<std::uint8_t> px(16, 0);
  EXPECT_THROW(downscale_bgra(px.data(), 0, 2, 8), std::invalid_argument);
  EXPECT_THROW(downscale_bgra(px.data(), 2, 2, 4), std::invalid_argument);
  EXPECT_THROW(downscale_bgra(nullptr, 2, 2, 8), std::invalid_argument);
}

TEST(ScreenSignature, BrightnessAndUniformity) {
  EXPECT_EQ(brightness(flat(0, 0, 0), kNoMask), 0);
  EXPECT_EQ(brightness(flat(255, 255, 255), kNoMask), 100);
  EXPECT_EQ(uniformity(flat(40, 90, 200), kNoMask), 100);
  bitmap half(64, 64, 0, 0, 0);
  half.fill(0, 32, 64, 64, 255, 255, 255);
  EXPECT_EQ(uniformity(half.sig(), kNoMask), 0);
  EXPECT_EQ(brightness(half.sig(), kNoMask), 50);
  const int text = uniformity(page(1), kNoMask);
  EXPECT_GT(text, 20);
  EXPECT_LT(text, 95);
}

TEST(ScreenSignature, ColourBuckets) {
  EXPECT_EQ(color_bucket(rgb{0, 0, 0}), "black");
  EXPECT_EQ(color_bucket(rgb{250, 250, 250}), "white");
  EXPECT_EQ(color_bucket(rgb{128, 128, 128}), "grey");
  EXPECT_EQ(color_bucket(rgb{220, 20, 20}), "red");
  EXPECT_EQ(color_bucket(rgb{240, 140, 20}), "orange");
  EXPECT_EQ(color_bucket(rgb{230, 220, 30}), "yellow");
  EXPECT_EQ(color_bucket(rgb{30, 200, 40}), "green");
  EXPECT_EQ(color_bucket(rgb{30, 200, 210}), "cyan");
  EXPECT_EQ(color_bucket(rgb{0, 120, 215}), "blue");  // the Windows error-screen blue
  EXPECT_EQ(color_bucket(rgb{130, 40, 200}), "purple");
  EXPECT_EQ(color_bucket(rgb{220, 30, 160}), "magenta");
  EXPECT_EQ(dominant_color(page(3), kNoMask), "white");
  EXPECT_EQ(dominant_color(flat(0, 120, 215), kNoMask), "blue");
}

TEST(ScreenSignature, SimilarityOfTheSamePageIsFull) {
  EXPECT_EQ(similarity(page(4), page(4), kNoMask), 100);
}

TEST(ScreenSignature, SimilarityToleratesRenderingNoise) {
  signature noisy = page(4);
  for (std::size_t i = 0; i < noisy.cells.size(); ++i) {
    const int d = static_cast<int>(i % 9) - 4;  // -4..+4 levels
    noisy.cells[i].g = static_cast<std::uint8_t>(std::max(0, std::min(255, noisy.cells[i].g + d)));
  }
  EXPECT_EQ(similarity(noisy, page(4), kNoMask), 100);
}

TEST(ScreenSignature, ARefreshedDashboardStillMatches) {
  for (int variant = 1; variant < 5; ++variant) EXPECT_GE(similarity(dashboard(variant), dashboard(0), kNoMask), 95) << variant;
}

TEST(ScreenSignature, AWrongPageScoresWellBelowSeventy) {
  EXPECT_LT(similarity(error_page(), dashboard(0), kNoMask), 70);
  EXPECT_LT(similarity(flat(255, 255, 255), dashboard(0), kNoMask), 70);
  EXPECT_LT(similarity(flat(0, 120, 215), dashboard(0), kNoMask), 30);
  EXPECT_LT(similarity(flat(0, 0, 0), dashboard(0), kNoMask), 5);
}

TEST(ScreenSignature, SameTemplateWithOtherTextIsCloseButNotEqual) {
  // The score is the share of the region that still looks like the
  // reference. Two pages of one template differ only where their text does,
  // so they score high: similarity tells a wrong page from the right one,
  // not one paragraph from another.
  for (int seed = 5; seed < 10; ++seed) {
    const int s = similarity(page(seed), page(4), kNoMask);
    EXPECT_LT(s, 100) << seed;
    EXPECT_GT(s, 50) << seed;
  }
}

TEST(ScreenSignature, OneChangedCellIsNotAFullMatch) {
  signature changed = page(4);
  changed.cells[500].r = 0;
  changed.cells[500].g = 0;
  changed.cells[500].b = 0;
  EXPECT_EQ(similarity(changed, page(4), kNoMask), 99);
  EXPECT_TRUE(differs(changed, page(4), kNoMask));
}

TEST(ScreenSignature, MaskedCellsCountForNothing) {
  signature changed = page(4);
  for (int i = 0; i < kGrid; ++i) changed.cells[static_cast<std::size_t>(i)] = rgb{255, 0, 0};
  cell_mask top_row;
  for (int i = 0; i < kGrid; ++i) top_row.set(static_cast<std::size_t>(i));
  EXPECT_LT(similarity(changed, page(4), kNoMask), 100);
  EXPECT_EQ(similarity(changed, page(4), top_row), 100);
  EXPECT_FALSE(differs(changed, page(4), top_row));
  cell_mask all;
  all.set();
  EXPECT_EQ(similarity(flat(0, 0, 0), flat(255, 255, 255), all), 100);
  EXPECT_EQ(dominant_color(page(1), all), "none");
}

TEST(ScreenSignature, HexRoundTrip) {
  const signature s = page(7);
  const std::string hex = to_hex(s);
  EXPECT_EQ(hex.size(), static_cast<std::size_t>(kCells) * 6);
  signature back;
  ASSERT_TRUE(from_hex(hex, back));
  EXPECT_EQ(similarity(back, s, kNoMask), 100);
  EXPECT_EQ(to_hex(back), hex);
  EXPECT_FALSE(from_hex(hex.substr(1), back));
  std::string bad = hex;
  bad[10] = 'g';
  EXPECT_FALSE(from_hex(bad, back));
}

// ===========================================================================
// Region geometry
// ===========================================================================

TEST(ScreenRegion, ParsesRectangles) {
  rect_pct r;
  std::string error;
  ASSERT_TRUE(parse_rect("0%,12%,100%,88%", r, error)) << error;
  EXPECT_DOUBLE_EQ(r.y, 12);
  EXPECT_DOUBLE_EQ(r.h, 88);
  ASSERT_TRUE(parse_rect(" 2 , 2.5 ,12, 8 ", r, error)) << error;
  EXPECT_DOUBLE_EQ(r.y, 2.5);
  ASSERT_TRUE(parse_rect("33.3,0,66.7,100", r, error)) << error;
  EXPECT_FALSE(parse_rect("0,0,100", r, error));
  EXPECT_FALSE(parse_rect("0,0,0,10", r, error));
  EXPECT_FALSE(parse_rect("50,0,60,10", r, error));
  EXPECT_NE(error.find("past the edge"), std::string::npos) << error;
  EXPECT_FALSE(parse_rect("-1,0,10,10", r, error));
  EXPECT_FALSE(parse_rect("0x10,0,10,10", r, error));
  EXPECT_FALSE(parse_rect("nan,0,10,10", r, error));
  EXPECT_FALSE(parse_rect("0,0,101,10", r, error));
}

TEST(ScreenRegion, ParsesMaskLists) {
  std::vector<rect_pct> rects;
  std::string error;
  ASSERT_TRUE(parse_rects("", rects, error));
  EXPECT_TRUE(rects.empty());
  ASSERT_TRUE(parse_rects("90%,0%,10%,6%; 0,94,100,6", rects, error)) << error;
  EXPECT_EQ(rects.size(), 2u);
  EXPECT_FALSE(parse_rects("90,0,10,6;bad", rects, error));
}

TEST(ScreenRegion, MaskIsConservative) {
  rect_pct r;
  r.x = 90;
  r.y = 0;
  r.w = 10;
  r.h = 6;
  const cell_mask m = mask_cells({r});
  // 90% starts inside column 28 (87.5%-90.6%), 6% ends inside row 1.
  EXPECT_TRUE(m.test(28));
  EXPECT_TRUE(m.test(31));
  EXPECT_TRUE(m.test(kGrid + 31));
  EXPECT_FALSE(m.test(27));
  EXPECT_FALSE(m.test(2 * kGrid + 31));
  EXPECT_EQ(m.count(), 8u);
}

TEST(ScreenRegion, PlacesOnAMonitor) {
  pixel_rect mon;
  mon.left = -1920;
  mon.top = 0;
  mon.width = 1920;
  mon.height = 1080;
  rect_pct area;
  area.x = 0;
  area.y = 12;
  area.w = 100;
  area.h = 88;
  const pixel_rect p = place(area, mon);
  EXPECT_EQ(p.left, -1920);
  EXPECT_EQ(p.top, 129);
  EXPECT_EQ(p.width, 1920);
  EXPECT_EQ(p.height, 951);
  rect_pct tiny;
  tiny.x = 99.99;
  tiny.y = 99.99;
  tiny.w = 0.01;
  tiny.h = 0.01;
  const pixel_rect t = place(tiny, mon);
  EXPECT_GE(t.width, 1);
  EXPECT_LE(t.left + t.width, mon.left + mon.width);
}

// ===========================================================================
// Helper protocol
// ===========================================================================

TEST(ScreenProtocol, CaptureArgsRoundTrip) {
  protocol::capture_request req;
  req.windows = true;
  protocol::region_request r;
  r.name = "content area";
  r.monitor = 1;
  ASSERT_TRUE(([&] {
    std::string e;
    return parse_rect("0,12,100,88", r.area, e);
  }()));
  req.regions.push_back(r);
  protocol::capture_request back;
  protocol::snapshot_request snap;
  bool is_snapshot = true;
  std::string error;
  ASSERT_TRUE(protocol::parse_args(protocol::build_capture_args(req), back, snap, is_snapshot, error)) << error;
  EXPECT_FALSE(is_snapshot);
  EXPECT_TRUE(back.windows);
  ASSERT_EQ(back.regions.size(), 1u);
  EXPECT_EQ(back.regions[0].name, "content area");
  EXPECT_EQ(back.regions[0].monitor, 1);
  EXPECT_DOUBLE_EQ(back.regions[0].area.h, 88);
}

TEST(ScreenProtocol, SnapshotArgsRoundTrip) {
  protocol::snapshot_request req;
  req.path = "C:\\temp\\screen.bmp";
  req.monitor = 2;
  protocol::capture_request cap;
  protocol::snapshot_request back;
  bool is_snapshot = false;
  std::string error;
  ASSERT_TRUE(protocol::parse_args(protocol::build_snapshot_args(req), cap, back, is_snapshot, error)) << error;
  EXPECT_TRUE(is_snapshot);
  EXPECT_EQ(back.path, req.path);
  EXPECT_EQ(back.monitor, 2);
  EXPECT_FALSE(back.has_area);
  EXPECT_FALSE(protocol::parse_args({"capture", "--region", "x", "0"}, cap, back, is_snapshot, error));
  EXPECT_FALSE(protocol::parse_args({"capture", "--click"}, cap, back, is_snapshot, error));
  EXPECT_FALSE(protocol::parse_args({"format", "c:"}, cap, back, is_snapshot, error));
}

TEST(ScreenProtocol, OutputRoundTripWithHostileTitles) {
  protocol::helper_output out;
  out.session = 1;
  out.desktop = "Default";
  protocol::monitor_info m;
  m.rect.left = -1920;
  m.rect.width = 1920;
  m.rect.height = 1080;
  m.primary = true;
  out.monitors.push_back(m);
  protocol::region_result r;
  r.name = "content";
  r.ok = true;
  r.width = 1920;
  r.height = 950;
  r.sig = page(2);
  out.regions.push_back(r);
  protocol::region_result bad;
  bad.name = "logo";
  bad.error = "monitor 3 does not exist";
  out.regions.push_back(bad);
  protocol::window_info w;
  w.title = "Report\tQ3\nend\\window\x01";
  w.process = "msedge.exe";
  w.window_class = "Chrome_WidgetWin_1";
  w.pid = 4242;
  w.foreground = true;
  w.fullscreen = true;
  w.monitor = 0;
  out.windows.push_back(w);

  protocol::helper_output back;
  std::string error;
  ASSERT_TRUE(protocol::parse_output(protocol::render_output(out), back, error)) << error;
  EXPECT_EQ(back.session, 1u);
  EXPECT_EQ(back.desktop, "Default");
  ASSERT_EQ(back.monitors.size(), 1u);
  EXPECT_EQ(back.monitors[0].rect.left, -1920);
  ASSERT_EQ(back.regions.size(), 2u);
  EXPECT_TRUE(back.regions[0].ok);
  EXPECT_EQ(to_hex(back.regions[0].sig), to_hex(r.sig));
  EXPECT_FALSE(back.regions[1].ok);
  EXPECT_EQ(back.regions[1].error, "monitor 3 does not exist");
  ASSERT_EQ(back.windows.size(), 1u);
  // Tabs and newlines survive; other control characters are dropped.
  EXPECT_EQ(back.windows[0].title, "Report\tQ3\nend\\window");
  EXPECT_TRUE(back.windows[0].foreground);
  EXPECT_FALSE(back.windows[0].dialog);
  EXPECT_TRUE(back.windows[0].fullscreen);
  EXPECT_EQ(back.windows[0].pid, 4242u);
}

TEST(ScreenProtocol, RefusesWhatIsNotACompleteAnswer) {
  protocol::helper_output out;
  std::string error;
  const std::string good = protocol::render_output(out);
  EXPECT_TRUE(protocol::parse_output(good, out, error)) << error;
  EXPECT_FALSE(protocol::parse_output("", out, error));
  EXPECT_FALSE(protocol::parse_output("Failed to execute screen capture helper: Access is denied.", out, error));
  EXPECT_NE(error.find("Access is denied"), std::string::npos) << error;
  EXPECT_FALSE(protocol::parse_output(good.substr(0, good.size() - 4), out, error));
  EXPECT_NE(error.find("truncated"), std::string::npos) << error;
  EXPECT_FALSE(protocol::parse_output(good + "window\tx\n", out, error));
  EXPECT_FALSE(protocol::parse_output("NSCP-SCREEN\t1\nregion\tx\tok\t10\t10\tabc\nend\n", out, error));
  EXPECT_FALSE(protocol::parse_output("NSCP-SCREEN\t1\nmonitor\t0\t0\t0\t0\t10\t1\nend\n", out, error));
  EXPECT_FALSE(protocol::parse_output("NSCP-SCREEN\t1\nwindow\tt\tp\tc\t1\t2\t0\t0\t0\t0\t0\nend\n", out, error));
  EXPECT_FALSE(protocol::parse_output("NSCP-SCREEN\t1\nbogus\nend\n", out, error));
  EXPECT_FALSE(protocol::parse_output("NSCP-SCREEN\t2\nend\n", out, error));
  EXPECT_FALSE(protocol::parse_output("NSCP-SCREEN\t1\ndesktop\t" + std::string(protocol::kMaxField + 1, 'a') + "\nend\n", out, error));
  EXPECT_FALSE(protocol::parse_output("NSCP-SCREEN\t1\ndesktop\tbad\\q\nend\n", out, error));
  EXPECT_FALSE(protocol::parse_output(protocol::render_failure("monitor 1 does not exist"), out, error));
  EXPECT_EQ(error, "monitor 1 does not exist");
}

// ===========================================================================
// State: references and change history
// ===========================================================================

namespace {
struct scratch {
  fs::path dir;
  scratch() {
    dir = fs::temp_directory_path() / fs::unique_path("nscp-screen-%%%%-%%%%");
    fs::create_directories(dir);
  }
  ~scratch() {
    boost::system::error_code ec;
    fs::remove_all(dir, ec);
  }
  std::string file(const std::string &name) const { return (dir / name).string(); }
};
}  // namespace

TEST(ScreenState, ReferencesRoundTripAndRememberTheirGeometry) {
  const scratch tmp;
  reference_store store;
  std::string error;
  ASSERT_TRUE(store.load(tmp.file("missing.txt"), error)) << error;
  EXPECT_EQ(store.size(), 0u);
  reference ref;
  ref.monitor = 0;
  ref.area = "0%,12%,100%,88%";
  ref.sig = page(1);
  store.set("content\tarea", ref);
  ASSERT_TRUE(store.save(tmp.file("refs.txt"), error)) << error;

  reference_store back;
  ASSERT_TRUE(back.load(tmp.file("refs.txt"), error)) << error;
  ASSERT_NE(back.find("content\tarea", 0, "0%,12%,100%,88%"), nullptr);
  EXPECT_EQ(to_hex(back.find_any("content\tarea")->sig), to_hex(ref.sig));
  EXPECT_EQ(back.find("content\tarea", 1, "0%,12%,100%,88%"), nullptr);
  EXPECT_EQ(back.find("content\tarea", 0, "0%,0%,100%,100%"), nullptr);
  EXPECT_FALSE(fs::exists(tmp.file("refs.txt.tmp")));
}

TEST(ScreenState, MalformedReferenceFileIsAnError) {
  const scratch tmp;
  {
    std::ofstream out(tmp.file("refs.txt").c_str());
    out << "# comment\ncontent\t0\t0,0,100,100\tnothex\n";
  }
  reference_store store;
  std::string error;
  EXPECT_FALSE(store.load(tmp.file("refs.txt"), error));
  EXPECT_NE(error.find("line 2"), std::string::npos) << error;
}

TEST(ScreenState, UnchangedForCountsFromTheLastChange) {
  change_tracker t;
  EXPECT_EQ(t.observe("r", "g", page(1), kNoMask, 1000), 0);
  EXPECT_EQ(t.observe("r", "g", page(1), kNoMask, 1060), 60);
  EXPECT_EQ(t.observe("r", "g", page(1), kNoMask, 1300), 300);
  EXPECT_EQ(t.observe("r", "g", page(2), kNoMask, 1360), 0);
  EXPECT_EQ(t.observe("r", "g", page(2), kNoMask, 1420), 60);
  // A new area restarts the history.
  EXPECT_EQ(t.observe("r", "other", page(2), kNoMask, 1480), 0);
}

TEST(ScreenState, SlowFadeAddsUpToAChange) {
  change_tracker t;
  signature s = flat(100, 100, 100);
  EXPECT_EQ(t.observe("r", "g", s, kNoMask, 0), 0);
  long long last = 0;
  for (int step = 1; step <= 4; ++step) {
    s = flat(static_cast<std::uint8_t>(100 + step * 5), 100, 100);  // 5 levels a step, under the floor
    last = t.observe("r", "g", s, kNoMask, step * 60);
  }
  // 20 levels from where it last changed: counted as a change by now.
  EXPECT_LT(last, 240);
}

// ===========================================================================
// The checks, through a fake capture helper
// ===========================================================================

namespace {

struct fake_screen {
  std::map<std::string, signature> regions;  // what each region shows
  std::vector<protocol::window_info> windows;
  std::string desktop = "Default";
  helper_run::status_type status = helper_run::ok;
  std::string message;
  std::vector<std::vector<std::string>> calls;

  helper_runner runner() {
    return [this](const std::vector<std::string> &args) {
      calls.push_back(args);
      helper_run run;
      run.status = status;
      run.message = message;
      if (status != helper_run::ok) return run;
      protocol::capture_request cap;
      protocol::snapshot_request snap;
      bool is_snapshot = false;
      std::string error;
      if (!protocol::parse_args(args, cap, snap, is_snapshot, error)) {
        run.output = protocol::render_failure(error);
        return run;
      }
      protocol::helper_output out;
      out.session = 1;
      out.desktop = desktop;
      protocol::monitor_info m;
      m.rect.width = 1920;
      m.rect.height = 1080;
      m.primary = true;
      out.monitors.push_back(m);
      for (const protocol::region_request &r : cap.regions) {
        protocol::region_result res;
        res.name = r.name;
        if (r.monitor != 0) {
          res.error = "monitor 1 does not exist (1 connected, the first is 0)";
        } else {
          res.ok = true;
          res.width = 1920;
          res.height = 950;
          const auto it = regions.find(r.name);
          res.sig = it == regions.end() ? flat(0, 0, 0) : it->second;
        }
        out.regions.push_back(res);
      }
      if (cap.windows) out.windows = windows;
      run.output = protocol::render_output(out);
      return run;
    };
  }
};

struct check_fixture : public ::testing::Test {
  scratch tmp;
  fake_screen screen;
  change_tracker history;
  long long clock = 1000000;

  screen_context ctx() {
    screen_context c;
    c.regions.push_back(make_region("content", 0, "0%,12%,100%,88%", "90%,0%,10%,6%"));
    c.regions.push_back(make_region("header", 0, "0,0,100,12", ""));
    c.run = screen.runner();
    c.references_path = tmp.file("refs.txt");
    c.history = &history;
    c.now = [this]() { return clock; };
    return c;
  }

  void learn(const std::string &name) {
    std::string out;
    ASSERT_EQ(command_line(ctx(), {"--learn", name}, out), 0) << out;
  }

  PB::Commands::QueryResponseMessage::Response run(void (*check)(const PB::Commands::QueryRequestMessage::Request &,
                                                                 PB::Commands::QueryResponseMessage::Response *, const screen_context &),
                                                   const std::string &command, const std::vector<std::string> &args, const screen_context &c) {
    PB::Commands::QueryRequestMessage::Request request;
    PB::Commands::QueryResponseMessage::Response response;
    request.set_command(command);
    for (const std::string &a : args) request.add_arguments(a);
    check(request, &response, c);
    return response;
  }
  PB::Commands::QueryResponseMessage::Response screen_check(const std::vector<std::string> &args) {
    return run(&check_screen::check_screen, "check_screen", args, ctx());
  }
  PB::Commands::QueryResponseMessage::Response window_check(const std::vector<std::string> &args) {
    return run(&check_screen::check_window, "check_window", args, ctx());
  }
};

std::string message(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) out += r.lines(i).message();
  return out;
}

std::string perf_keys(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i)
    for (int j = 0; j < r.lines(i).perf_size(); ++j) out += r.lines(i).perf(j).alias() + ";";
  return out;
}

}  // namespace

TEST_F(check_fixture, ScreenShowingItsReferenceIsOk) {
  screen.regions["content"] = page(1);
  screen.regions["header"] = flat(20, 60, 160);
  learn("content");
  learn("header");
  const auto r = screen_check({});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << message(r);
  EXPECT_NE(message(r).find("content: similarity 100%"), std::string::npos) << message(r);
  EXPECT_NE(message(r).find("header: similarity 100%, brightness"), std::string::npos) << message(r);
  EXPECT_NE(perf_keys(r).find("content_similarity"), std::string::npos) << perf_keys(r);
}

TEST_F(check_fixture, WrongPageIsCritical) {
  screen.regions["content"] = dashboard(0);
  learn("content");
  screen.regions["content"] = error_page();
  const auto r = screen_check({"region=content"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::CRITICAL) << message(r);
  EXPECT_NE(message(r).find("content"), std::string::npos) << message(r);
}

TEST_F(check_fixture, BlackScreenIsCriticalEvenWithoutReference) {
  screen.regions["content"] = flat(0, 0, 0);
  const auto r = screen_check({"region=content"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::CRITICAL) << message(r);
}

TEST_F(check_fixture, RegionWithoutReferenceWarns) {
  screen.regions["content"] = page(1);
  const auto r = screen_check({"region=content"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::WARNING) << message(r);
}

TEST_F(check_fixture, ThresholdsOnEveryKeyword) {
  screen.regions["content"] = flat(255, 255, 255);
  const auto r = screen_check({"region=content", "warning=none", "critical=uniformity > 90 and dominant_color = 'white' and brightness > 95"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::CRITICAL) << message(r);
  const auto ok = screen_check({"region=content", "warning=none", "critical=dominant_color = 'blue'"});
  EXPECT_EQ(ok.result(), PB::Common::ResultCode::OK) << message(ok);
}

TEST_F(check_fixture, FrozenScreenIsFlaggedByUnchangedFor) {
  screen.regions["content"] = page(1);
  const std::vector<std::string> args = {"region=content", "warning=none", "critical=unchanged_for > 300"};
  EXPECT_EQ(screen_check(args).result(), PB::Common::ResultCode::OK);
  clock += 200;
  EXPECT_EQ(screen_check(args).result(), PB::Common::ResultCode::OK);
  clock += 200;
  const auto frozen = screen_check(args);
  EXPECT_EQ(frozen.result(), PB::Common::ResultCode::CRITICAL) << message(frozen);
  screen.regions["content"] = page(2);
  clock += 60;
  EXPECT_EQ(screen_check(args).result(), PB::Common::ResultCode::OK);
}

TEST_F(check_fixture, MaskedClockDoesNotCountAsAChange) {
  // The content region masks its top-right 10%x6% (a clock).
  screen.regions["content"] = page(1);
  learn("content");
  const std::vector<std::string> args = {"region=content", "warning=none", "critical=unchanged_for > 100 or similarity < 100"};
  screen_check(args);
  signature ticking = page(1);
  ticking.cells[31] = rgb{255, 0, 0};
  screen.regions["content"] = ticking;
  clock += 200;
  const auto r = screen_check(args);
  EXPECT_EQ(r.result(), PB::Common::ResultCode::CRITICAL) << message(r);  // unchanged_for 200: the tick was masked
  EXPECT_NE(message(r).find("similarity 100%"), std::string::npos) << message(r);
}

TEST_F(check_fixture, NoSessionIsUnknownUnlessRaised) {
  screen.status = helper_run::no_session;
  screen.message = std::string(kNoSession) + ": nobody is logged in at the console";
  const auto r = screen_check({});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(message(r), "No interactive console session: nobody is logged in at the console");
  EXPECT_EQ(screen_check({"no-session=critical"}).result(), PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(window_check({"no-session=ok"}).result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(screen_check({"no-session=bogus"}).result(), PB::Common::ResultCode::UNKNOWN);
}

TEST_F(check_fixture, LockedConsoleIsANoSessionForScreenButNotForWindows) {
  screen.desktop = "Winlogon";
  const auto r = screen_check({});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(message(r).find("locked"), std::string::npos) << message(r);
  EXPECT_EQ(window_check({}).result(), PB::Common::ResultCode::OK);
}

TEST_F(check_fixture, HelperFailureIsReported) {
  screen.status = helper_run::failed;
  screen.message = "The capture helper is missing: C:\\nscp\\nscp-screen-helper.exe";
  const auto r = screen_check({});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(message(r).find("helper is missing"), std::string::npos) << message(r);
}

TEST_F(check_fixture, BadRegionsAreReportedNotCaptured) {
  EXPECT_NE(message(screen_check({"region=nope"})).find("Unknown region: nope"), std::string::npos);
  screen_context c = ctx();
  c.regions.push_back(make_region("broken", 0, "50,0,60,10", ""));
  const auto r = run(&check_screen::check_screen, "check_screen", {"region=broken"}, c);
  EXPECT_EQ(r.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(message(r).find("Region 'broken': invalid area"), std::string::npos) << message(r);
  c.regions.push_back(make_region("second", 1, "0,0,100,100", ""));
  const auto m = run(&check_screen::check_screen, "check_screen", {"region=second"}, c);
  EXPECT_NE(message(m).find("monitor 1 does not exist"), std::string::npos) << message(m);
  c.regions.clear();
  const auto none = run(&check_screen::check_screen, "check_screen", {}, c);
  EXPECT_NE(message(none).find("No screen regions are configured"), std::string::npos) << message(none);
  EXPECT_EQ(screen.calls.size(), 1u);  // only `second` reached the helper
}

TEST_F(check_fixture, MaskCoveringEverythingIsRefused) {
  const region_config r = make_region("x", 0, "0,0,100,100", "0,0,100,100");
  EXPECT_NE(r.error.find("covers the whole region"), std::string::npos) << r.error;
}

TEST_F(check_fixture, StaleReferenceAfterTheAreaMoved) {
  screen.regions["header"] = flat(20, 60, 160);
  learn("header");
  screen_context c = ctx();
  c.regions[1] = make_region("header", 0, "0,0,100,10", "");
  const auto r = run(&check_screen::check_screen, "check_screen", {"region=header", "warning=has_reference = 0", "critical=none"}, c);
  EXPECT_EQ(r.result(), PB::Common::ResultCode::WARNING) << message(r);
}

namespace {
protocol::window_info window(const std::string &title, const std::string &process, const std::string &cls) {
  protocol::window_info w;
  w.title = title;
  w.process = process;
  w.window_class = cls;
  w.pid = 100;
  w.monitor = 0;
  return w;
}
}  // namespace

TEST_F(check_fixture, WindowsAreOkByDefault) {
  protocol::window_info kiosk = window("Sales Dashboard - Microsoft Edge", "msedge.exe", "Chrome_WidgetWin_1");
  kiosk.foreground = true;
  kiosk.fullscreen = true;
  screen.windows.push_back(kiosk);
  screen.windows.push_back(window("Program Manager", "explorer.exe", "Progman"));
  const auto r = window_check({});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << message(r);
  EXPECT_EQ(message(r), "OK: 2 window(s) ok");
}

TEST_F(check_fixture, ForegroundTitleExample) {
  protocol::window_info kiosk = window("Sales Dashboard - Microsoft Edge", "msedge.exe", "Chrome_WidgetWin_1");
  kiosk.foreground = true;
  screen.windows.push_back(kiosk);
  screen.windows.push_back(window("Untitled - Notepad", "notepad.exe", "Notepad"));
  const auto ok = window_check({"filter=is_foreground = 1", "warning=none", "critical=title not like 'Sales Dashboard'"});
  EXPECT_EQ(ok.result(), PB::Common::ResultCode::OK) << message(ok);
  screen.windows[0].foreground = false;
  screen.windows[1].foreground = true;
  const auto bad = window_check({"filter=is_foreground = 1", "warning=none", "critical=title not like 'Sales Dashboard'"});
  EXPECT_EQ(bad.result(), PB::Common::ResultCode::CRITICAL) << message(bad);
  EXPECT_NE(message(bad).find("notepad.exe: Untitled - Notepad"), std::string::npos) << message(bad);
}

TEST_F(check_fixture, DialogsWarnAndHungWindowsAreCritical) {
  screen.windows.push_back(window("Sales Dashboard", "msedge.exe", "Chrome_WidgetWin_1"));
  protocol::window_info dialog = window("Windows Update", "MusNotification.exe", "#32770");
  dialog.dialog = true;
  screen.windows.push_back(dialog);
  EXPECT_EQ(window_check({}).result(), PB::Common::ResultCode::WARNING);
  EXPECT_EQ(window_check({"filter=is_dialog = 1", "warning=none", "critical=count > 0"}).result(), PB::Common::ResultCode::CRITICAL);
  screen.windows[1].dialog = false;
  EXPECT_EQ(window_check({"filter=is_dialog = 1", "warning=none", "critical=count > 0"}).result(), PB::Common::ResultCode::OK);
  screen.windows[0].hung = true;
  EXPECT_EQ(window_check({}).result(), PB::Common::ResultCode::CRITICAL);
}

TEST_F(check_fixture, WindowsAreListedWithoutRegions) {
  screen_context c = ctx();
  c.regions.clear();
  screen.windows.push_back(window("Sales Dashboard", "msedge.exe", "Chrome_WidgetWin_1"));
  const auto r = run(&check_screen::check_window, "check_window", {}, c);
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << message(r);
  ASSERT_EQ(screen.calls.size(), 1u);
  EXPECT_EQ(screen.calls[0], std::vector<std::string>({"capture", "--windows"}));
}

// ===========================================================================
// nscp screen
// ===========================================================================

TEST_F(check_fixture, LearnShowAndForget) {
  screen.regions["content"] = page(1);
  screen.regions["header"] = flat(20, 60, 160);
  std::string out;
  EXPECT_EQ(command_line(ctx(), {"--learn-all"}, out), 0) << out;
  EXPECT_NE(out.find("Learned content (1920x950 px)"), std::string::npos) << out;
  EXPECT_NE(out.find("Learned header"), std::string::npos) << out;

  screen.windows.push_back(window("Sales Dashboard", "msedge.exe", "Chrome_WidgetWin_1"));
  EXPECT_EQ(command_line(ctx(), {"--show"}, out), 0) << out;
  EXPECT_NE(out.find("0: 1920x1080 at 0,0 (primary)"), std::string::npos) << out;
  EXPECT_NE(out.find("similarity 100"), std::string::npos) << out;
  EXPECT_NE(out.find("msedge.exe: Sales Dashboard"), std::string::npos) << out;

  EXPECT_EQ(command_line(ctx(), {"--forget", "header"}, out), 0) << out;
  EXPECT_EQ(command_line(ctx(), {"--show"}, out), 0) << out;
  EXPECT_NE(out.find("no reference (nscp screen --learn header)"), std::string::npos) << out;

  EXPECT_NE(command_line(ctx(), {"--learn", "nope"}, out), 0);
  EXPECT_NE(out.find("Unknown region: nope"), std::string::npos) << out;
  EXPECT_NE(command_line(ctx(), {}, out), 0);
  EXPECT_NE(out.find("--learn"), std::string::npos) << out;
}

TEST_F(check_fixture, LearningOnTheLockScreenIsRefused) {
  screen.desktop = "Winlogon";
  std::string out;
  EXPECT_NE(command_line(ctx(), {"--learn", "content"}, out), 0);
  EXPECT_NE(out.find("locked"), std::string::npos) << out;
  reference_store refs;
  std::string error;
  ASSERT_TRUE(refs.load(tmp.file("refs.txt"), error));
  EXPECT_EQ(refs.size(), 0u);
}

TEST_F(check_fixture, SnapshotOfARegionAsksForItsArea) {
  std::string out;
  EXPECT_EQ(command_line(ctx(), {"--snapshot", tmp.file("shot.bmp"), "--region", "header"}, out), 0) << out;
  ASSERT_EQ(screen.calls.size(), 1u);
  const std::vector<std::string> &args = screen.calls[0];
  ASSERT_GE(args.size(), 6u);
  EXPECT_EQ(args[0], "snapshot");
  EXPECT_EQ(args[4], "--area");
  EXPECT_EQ(args[5], "0%,0%,100%,12%");
}
