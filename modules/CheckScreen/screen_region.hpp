// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>
#include <vector>

#include "screen_signature.hpp"

// Region geometry: the `area` and `mask` settings, and how they map onto a
// monitor's pixels and the signature grid. Platform-neutral (the helper uses
// it to place regions, the module to validate settings and build masks).
namespace check_screen {

// A rectangle in percent: x, y, width, height. `area` is a percentage of the
// monitor, `mask` a percentage of the region, so neither is invalidated by a
// resolution change.
struct rect_pct {
  double x = 0;
  double y = 0;
  double w = 100;
  double h = 100;
};

// Parse "x,y,w,h" - each a number with an optional trailing %, whitespace
// allowed around the parts. Rejects anything outside 0-100, a zero or
// negative width or height, and a rectangle that ends past 100%.
bool parse_rect(const std::string &text, rect_pct &out, std::string &error);

// Parse a `mask`: zero or more rectangles separated by `;`. Empty is no mask.
bool parse_rects(const std::string &text, std::vector<rect_pct> &out, std::string &error);

// The grid cells a set of mask rectangles touch. Conservative: a cell any
// part of a mask rectangle overlaps is ignored, so a clock straddling a cell
// edge is masked whole.
cell_mask mask_cells(const std::vector<rect_pct> &rects);

struct pixel_rect {
  long left = 0;
  long top = 0;
  long width = 0;
  long height = 0;
};

// Place a percentage rectangle on a monitor, in that monitor's (virtual
// desktop) pixel coordinates. Rounded outwards to whole pixels and clipped to
// the monitor; at least one pixel each way.
pixel_rect place(const rect_pct &area, const pixel_rect &monitor);

// "x,y,w,h" with the percent signs, as settings and output show it.
std::string to_string(const rect_pct &r);

}  // namespace check_screen
