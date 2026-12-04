// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "screen_region.hpp"

#include <cmath>
#include <cstdlib>
#include <sstream>

namespace check_screen {

namespace {

// Tolerance for "ends past 100%": 33.3% + 66.7% must not be refused.
const double kEdgeSlack = 0.001;

std::string trim(const std::string &s) {
  const std::string::size_type b = s.find_first_not_of(" \t");
  if (b == std::string::npos) return "";
  const std::string::size_type e = s.find_last_not_of(" \t");
  return s.substr(b, e - b + 1);
}

bool parse_percent(const std::string &raw, double &out) {
  std::string s = trim(raw);
  if (!s.empty() && s[s.size() - 1] == '%') s = trim(s.substr(0, s.size() - 1));
  if (s.empty()) return false;
  // Plain decimal only: strtod would also take hex, inf and nan.
  for (const char c : s) {
    if (!((c >= '0' && c <= '9') || c == '.')) return false;
  }
  char *end = nullptr;
  out = std::strtod(s.c_str(), &end);
  return end != nullptr && *end == 0 && std::isfinite(out);
}

std::string format_number(const double v) {
  std::ostringstream ss;
  ss << v;
  return ss.str();
}

}  // namespace

bool parse_rect(const std::string &text, rect_pct &out, std::string &error) {
  std::vector<std::string> parts;
  std::string::size_type start = 0;
  for (;;) {
    const std::string::size_type comma = text.find(',', start);
    parts.push_back(text.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  if (parts.size() != 4) {
    error = "expected x,y,width,height in percent (for example 0%,10%,100%,80%), got '" + text + "'";
    return false;
  }
  double v[4];
  for (std::size_t i = 0; i < 4; ++i) {
    if (!parse_percent(parts[i], v[i])) {
      error = "'" + trim(parts[i]) + "' is not a percentage in '" + text + "'";
      return false;
    }
    if (v[i] > 100.0) {
      error = "'" + trim(parts[i]) + "' is over 100% in '" + text + "'";
      return false;
    }
  }
  if (v[2] <= 0 || v[3] <= 0) {
    error = "width and height must be above 0% in '" + text + "'";
    return false;
  }
  if (v[0] + v[2] > 100.0 + kEdgeSlack || v[1] + v[3] > 100.0 + kEdgeSlack) {
    error = "'" + text + "' reaches past the edge (x + width and y + height must be at most 100%)";
    return false;
  }
  out.x = v[0];
  out.y = v[1];
  out.w = v[2];
  out.h = v[3];
  return true;
}

bool parse_rects(const std::string &text, std::vector<rect_pct> &out, std::string &error) {
  std::vector<rect_pct> rects;
  std::string::size_type start = 0;
  for (;;) {
    const std::string::size_type semi = text.find(';', start);
    const std::string part = trim(text.substr(start, semi == std::string::npos ? std::string::npos : semi - start));
    if (!part.empty()) {
      rect_pct r;
      if (!parse_rect(part, r, error)) return false;
      rects.push_back(r);
    }
    if (semi == std::string::npos) break;
    start = semi + 1;
  }
  out = rects;
  return true;
}

cell_mask mask_cells(const std::vector<rect_pct> &rects) {
  cell_mask mask;
  const double cell = 100.0 / kGrid;
  for (const rect_pct &r : rects) {
    for (int gy = 0; gy < kGrid; ++gy) {
      const double cy0 = gy * cell, cy1 = (gy + 1) * cell;
      if (r.y >= cy1 || r.y + r.h <= cy0) continue;
      for (int gx = 0; gx < kGrid; ++gx) {
        const double cx0 = gx * cell, cx1 = (gx + 1) * cell;
        if (r.x >= cx1 || r.x + r.w <= cx0) continue;
        mask.set(static_cast<std::size_t>(gy * kGrid + gx));
      }
    }
  }
  return mask;
}

pixel_rect place(const rect_pct &area, const pixel_rect &monitor) {
  const double x0 = std::floor(area.x / 100.0 * monitor.width + 1e-9);
  const double y0 = std::floor(area.y / 100.0 * monitor.height + 1e-9);
  const double x1 = std::ceil((area.x + area.w) / 100.0 * monitor.width - 1e-9);
  const double y1 = std::ceil((area.y + area.h) / 100.0 * monitor.height - 1e-9);
  pixel_rect out;
  long left = static_cast<long>(x0), top = static_cast<long>(y0);
  long right = static_cast<long>(x1), bottom = static_cast<long>(y1);
  if (left < 0) left = 0;
  if (top < 0) top = 0;
  if (right > monitor.width) right = monitor.width;
  if (bottom > monitor.height) bottom = monitor.height;
  if (left >= monitor.width) left = monitor.width > 0 ? monitor.width - 1 : 0;
  if (top >= monitor.height) top = monitor.height > 0 ? monitor.height - 1 : 0;
  if (right <= left) right = left + 1;
  if (bottom <= top) bottom = top + 1;
  out.left = monitor.left + left;
  out.top = monitor.top + top;
  out.width = right - left;
  out.height = bottom - top;
  return out;
}

std::string to_string(const rect_pct &r) {
  return format_number(r.x) + "%," + format_number(r.y) + "%," + format_number(r.w) + "%," + format_number(r.h) + "%";
}

}  // namespace check_screen
