// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "screen_signature.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace check_screen {

namespace {

// The pixel span [first, last) that grid column (or row) `index` averages.
// Integer bounds so neighbouring cells never share a pixel; a dimension
// smaller than the grid gets at least one pixel per cell (repeated).
void span(const int size, const int index, int &first, int &last) {
  first = static_cast<int>(static_cast<long long>(index) * size / kGrid);
  last = static_cast<int>(static_cast<long long>(index + 1) * size / kGrid);
  if (first >= size) first = size - 1;
  if (last <= first) last = first + 1;
}

int channel_delta(const rgb &a, const rgb &b) {
  const int dr = std::abs(static_cast<int>(a.r) - static_cast<int>(b.r));
  const int dg = std::abs(static_cast<int>(a.g) - static_cast<int>(b.g));
  const int db = std::abs(static_cast<int>(a.b) - static_cast<int>(b.b));
  return std::max(dr, std::max(dg, db));
}

int clamp_percent(const double v) {
  const long r = std::lround(v);
  if (r < 0) return 0;
  if (r > 100) return 100;
  return static_cast<int>(r);
}

int hex_digit(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Bucket order doubles as the tie-break for dominant_color: the first bucket
// with the highest count wins, so the answer never depends on map ordering.
const char *const kBuckets[] = {"black", "white", "grey", "red", "orange", "yellow", "green", "cyan", "blue", "purple", "magenta"};
const std::size_t kBucketCount = sizeof(kBuckets) / sizeof(kBuckets[0]);

}  // namespace

signature downscale_bgra(const std::uint8_t *pixels, const int width, const int height, const int stride) {
  if (pixels == nullptr || width <= 0 || height <= 0) throw std::invalid_argument("empty bitmap");
  if (stride < width * 4) throw std::invalid_argument("bitmap stride shorter than its width");
  signature out;
  for (int gy = 0; gy < kGrid; ++gy) {
    int y0 = 0, y1 = 0;
    span(height, gy, y0, y1);
    for (int gx = 0; gx < kGrid; ++gx) {
      int x0 = 0, x1 = 0;
      span(width, gx, x0, x1);
      unsigned long long sr = 0, sg = 0, sb = 0;
      for (int y = y0; y < y1; ++y) {
        const std::uint8_t *row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        for (int x = x0; x < x1; ++x) {
          const std::uint8_t *px = row + static_cast<std::size_t>(x) * 4;
          sb += px[0];
          sg += px[1];
          sr += px[2];
        }
      }
      const unsigned long long n = static_cast<unsigned long long>(y1 - y0) * static_cast<unsigned long long>(x1 - x0);
      rgb &c = out.cells[static_cast<std::size_t>(gy * kGrid + gx)];
      // Rounded, so a flat colour survives the average exactly.
      c.r = static_cast<std::uint8_t>((sr + n / 2) / n);
      c.g = static_cast<std::uint8_t>((sg + n / 2) / n);
      c.b = static_cast<std::uint8_t>((sb + n / 2) / n);
    }
  }
  return out;
}

double luma(const rgb &c) { return 0.299 * c.r + 0.587 * c.g + 0.114 * c.b; }

// With every cell masked there is nothing to measure: brightness reads 0,
// which is what an operator alerting on a black screen would rather see than
// a silent pass, and the mask is validated at load so this needs a mask that
// covers the whole region on purpose.
int brightness(const signature &s, const cell_mask &mask) {
  double sum = 0;
  int n = 0;
  for (int i = 0; i < kCells; ++i) {
    if (mask.test(static_cast<std::size_t>(i))) continue;
    sum += luma(s.cells[static_cast<std::size_t>(i)]);
    ++n;
  }
  if (n == 0) return 0;
  return clamp_percent(sum / n / 255.0 * 100.0);
}

int uniformity(const signature &s, const cell_mask &mask) {
  double sum = 0, sum2 = 0;
  int n = 0;
  for (int i = 0; i < kCells; ++i) {
    if (mask.test(static_cast<std::size_t>(i))) continue;
    const double l = luma(s.cells[static_cast<std::size_t>(i)]);
    sum += l;
    sum2 += l * l;
    ++n;
  }
  if (n == 0) return 100;
  const double mean = sum / n;
  const double variance = std::max(0.0, sum2 / n - mean * mean);
  // 127.5 is the largest standard deviation 0-255 values can have (half of
  // them at each end), so the scale spans the full 0-100.
  return clamp_percent(100.0 - std::sqrt(variance) / 127.5 * 100.0);
}

std::string color_bucket(const rgb &c) {
  const int mx = std::max(c.r, std::max(c.g, c.b));
  const int mn = std::min(c.r, std::min(c.g, c.b));
  const double v = mx / 255.0;
  const double sat = mx == 0 ? 0.0 : static_cast<double>(mx - mn) / mx;
  if (v < 0.2) return "black";
  if (sat < 0.2) {
    if (v > 0.8) return "white";
    return "grey";
  }
  const double d = static_cast<double>(mx - mn);
  double h = 0;
  if (mx == c.r)
    h = 60.0 * std::fmod((c.g - c.b) / d, 6.0);
  else if (mx == c.g)
    h = 60.0 * ((c.b - c.r) / d + 2.0);
  else
    h = 60.0 * ((c.r - c.g) / d + 4.0);
  if (h < 0) h += 360.0;
  if (h < 15 || h >= 345) return "red";
  if (h < 45) return "orange";
  if (h < 70) return "yellow";
  if (h < 165) return "green";
  if (h < 195) return "cyan";
  if (h < 255) return "blue";
  if (h < 285) return "purple";
  return "magenta";
}

std::string dominant_color(const signature &s, const cell_mask &mask) {
  std::size_t counts[kBucketCount] = {};
  bool any = false;
  for (int i = 0; i < kCells; ++i) {
    if (mask.test(static_cast<std::size_t>(i))) continue;
    const std::string bucket = color_bucket(s.cells[static_cast<std::size_t>(i)]);
    for (std::size_t b = 0; b < kBucketCount; ++b) {
      if (bucket == kBuckets[b]) {
        ++counts[b];
        break;
      }
    }
    any = true;
  }
  if (!any) return "none";
  std::size_t best = 0;
  for (std::size_t b = 1; b < kBucketCount; ++b) {
    if (counts[b] > counts[best]) best = b;
  }
  return kBuckets[best];
}

// With every cell masked nothing can differ, so the region matches: 100.
int similarity(const signature &current, const signature &reference, const cell_mask &mask) {
  double match = 0;
  int n = 0;
  for (int i = 0; i < kCells; ++i) {
    if (mask.test(static_cast<std::size_t>(i))) continue;
    const int delta = channel_delta(current.cells[static_cast<std::size_t>(i)], reference.cells[static_cast<std::size_t>(i)]);
    double mismatch = static_cast<double>(delta - kSimilarityNoise) / kSimilarityRange;
    if (mismatch < 0) mismatch = 0;
    if (mismatch > 1) mismatch = 1;
    match += 1.0 - mismatch;
    ++n;
  }
  if (n == 0) return 100;
  // Floored, not rounded: a region one cell short of a full match must not
  // read 100, or `similarity < 100` could never catch a single-cell change.
  const double pct = match / n * 100.0;
  const int floored = static_cast<int>(std::floor(pct + 1e-9));
  return floored < 0 ? 0 : (floored > 100 ? 100 : floored);
}

bool differs(const signature &current, const signature &previous, const cell_mask &mask) {
  for (int i = 0; i < kCells; ++i) {
    if (mask.test(static_cast<std::size_t>(i))) continue;
    if (channel_delta(current.cells[static_cast<std::size_t>(i)], previous.cells[static_cast<std::size_t>(i)]) > kChangeNoise) return true;
  }
  return false;
}

std::string to_hex(const signature &s) {
  static const char digits[] = "0123456789abcdef";
  std::string out;
  out.reserve(static_cast<std::size_t>(kCells) * 6);
  for (const rgb &c : s.cells) {
    const std::uint8_t channels[3] = {c.r, c.g, c.b};
    for (const std::uint8_t v : channels) {
      out.push_back(digits[v >> 4]);
      out.push_back(digits[v & 0x0f]);
    }
  }
  return out;
}

bool from_hex(const std::string &hex, signature &out) {
  if (hex.size() != static_cast<std::size_t>(kCells) * 6) return false;
  signature tmp;
  for (std::size_t i = 0; i < static_cast<std::size_t>(kCells); ++i) {
    int v[3];
    for (std::size_t ch = 0; ch < 3; ++ch) {
      const int hi = hex_digit(hex[i * 6 + ch * 2]);
      const int lo = hex_digit(hex[i * 6 + ch * 2 + 1]);
      if (hi < 0 || lo < 0) return false;
      v[ch] = hi * 16 + lo;
    }
    tmp.cells[i].r = static_cast<std::uint8_t>(v[0]);
    tmp.cells[i].g = static_cast<std::uint8_t>(v[1]);
    tmp.cells[i].b = static_cast<std::uint8_t>(v[2]);
  }
  out = tmp;
  return true;
}

}  // namespace check_screen
