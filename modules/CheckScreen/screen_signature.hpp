// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The signature a screen region is reduced to, and everything check_screen
// derives from it. Platform-neutral and dependency-free on purpose: the
// capture helper (a small Win32 executable with no nscp libraries) builds
// signatures with this file, the module compares them with it, and the unit
// test exercises it on Linux with synthetic bitmaps.
//
// A signature is the region downscaled by area averaging to a fixed 32x32
// grid of colour cells. Every keyword is computed from the grid, never from
// full-resolution pixels: that is what makes the comparison tolerant of
// anti-aliasing and one-pixel rendering shifts, and what keeps a stored
// reference from being readable screen content.
namespace check_screen {

constexpr int kGrid = 32;
constexpr int kCells = kGrid * kGrid;

struct rgb {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
};

struct signature {
  std::vector<rgb> cells;  // kCells entries, row-major, top row first
  signature() : cells(kCells) {}
};

// Grid cells to leave out of every keyword (a clock, a ticker). A set bit is
// ignored. A mask that ignores every cell leaves nothing to measure; the
// keywords then report their neutral value (see each function).
typedef std::bitset<kCells> cell_mask;

// Area-average a 32-bit BGRA (or BGRX) bitmap, top row first, into a
// signature. `stride` is the byte length of one row. A bitmap narrower or
// shorter than the grid repeats pixels rather than failing. Throws
// std::invalid_argument for a non-positive size or a stride too short for
// the width.
signature downscale_bgra(const std::uint8_t *pixels, int width, int height, int stride);

// Perceived luminance of a cell, 0-255 (Rec. 601 weights).
double luma(const rgb &c);

// Mean luminance of the unmasked cells, 0-100. Near 0 is a black screen.
int brightness(const signature &s, const cell_mask &mask);

// How close the unmasked cells are to one flat colour, 0-100: 100 minus the
// standard deviation of their luminance as a share of the largest possible
// (half the range). A flat colour scores 100; a page of text on white
// scores in the 60s-80s; a photo lower.
int uniformity(const signature &s, const cell_mask &mask);

// The named bucket most unmasked cells fall in: black, white, grey, red,
// orange, yellow, green, cyan, blue, purple or magenta.
std::string color_bucket(const rgb &c);
std::string dominant_color(const signature &s, const cell_mask &mask);

// How closely `current` matches `reference`, 0-100. Each unmasked cell is
// scored by its largest channel difference: up to kSimilarityNoise levels
// counts as a full match, kSimilarityNoise + kSimilarityRange or more as a
// full mismatch, linear in between. The result is the mean match.
//
// That makes the score read as "the share of the region that still looks
// like the reference": an anti-aliasing or sub-pixel shift moves a cell a
// few levels and costs nothing, while a different page moves most cells far
// enough to count as mismatches. A plain mean difference was rejected
// because two unrelated mostly-white pages differ little on average and
// score deceptively high.
constexpr int kSimilarityNoise = 6;
constexpr int kSimilarityRange = 26;
int similarity(const signature &current, const signature &reference, const cell_mask &mask);

// True when any unmasked cell differs from `previous` by more than
// kChangeNoise levels on any channel. Drives unchanged_for: the floor keeps
// capture noise (dithering, a blinking caret averaged into a cell) from
// resetting the clock, while any real content change moves at least one cell
// further than that.
constexpr int kChangeNoise = 8;
bool differs(const signature &current, const signature &previous, const cell_mask &mask);

// Signature <-> lowercase hex, 6 characters per cell (rrggbb), row-major.
// from_hex rejects anything but exactly kCells * 6 hex digits.
std::string to_hex(const signature &s);
bool from_hex(const std::string &hex, signature &out);

}  // namespace check_screen
