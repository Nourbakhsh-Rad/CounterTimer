// DimLeadingZeros.h
//
// Splits a time or number string into a "dim" prefix (leading zeros and the
// separators between them) and a "normal" remainder. Independent of the number
// format, the graphics library and the font.
//
// Examples (dim part in [ ]):
//   0085652        -> [00]85652
//   0785.089       -> [0]785.089
//   00:35:50.805   -> [00:]35:50.805
//   0:05:30.85     -> [0:0]5:30.85
//   00:00:00       -> [00:00:0]0
//   0.05           -> []0.05
//   00:00.5        -> [00:0]0.5
//
// Rules:
//   1. The dim part ends at the first digit 1..9.
//   2. A '0' directly before '.' or ',' is always normal ("0.05", "00:00.5").
//   3. The last digit is always normal, so "00:00:00" is never fully dim.
//   4. A string without any digit is entirely dim.
//   5. The dim part is always a prefix, so a leading sign or spaces end up in
//      it. Strip them first if that is not wanted.
//
// Use (no heap allocation):
//   const size_t k = dimFindStart(buffer);          // char buffer or const char*
//   // buffer[0..k) is drawn dim, buffer[k..] normal.
//   dimFindStart(arduinoString);                    // String / std::string also work
//
// Drawing on a display with a fixed font: draw the dim part with the dim colour,
// then the rest at x + k * charWidth with the normal colour, both with an opaque
// background. Each pixel is written once and nothing has to be erased first.
// See dimDrawSplit() for a generic version, and data/dimzeros.js for the same
// rules in the web panel.
//
// Web page (HTML): <span class="dim"> around the dim part, see dimToHtml().

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Index where the normal part starts, for a character buffer of `len` characters.
inline size_t dimFindStart(const char *s, size_t len)
{
  if (!s || len == 0) return 0;

  size_t lastDigit = len;                    // the last digit is always normal
  for (size_t i = len; i-- > 0;) {
    if (s[i] >= '0' && s[i] <= '9') { lastDigit = i; break; }
  }
  if (lastDigit == len) return len;          // no digits: everything dim

  for (size_t i = 0; i < lastDigit; i++) {
    const char c = s[i];
    if (c >= '1' && c <= '9') return i;                                  // first non-zero digit
    if (c == '0' && (s[i + 1] == '.' || s[i + 1] == ',')) return i;      // zero before the decimal mark
  }
  return lastDigit;
}

inline size_t dimFindStart(const char *s)
{
  return s ? dimFindStart(s, strlen(s)) : 0;
}

// Arduino String, std::string and anything else with length() and operator[].
template <class S>
inline auto dimFindStart(const S &s) -> decltype(s.length(), size_t())
{
  const size_t len = s.length();
  if (len == 0) return 0;

  size_t lastDigit = len;
  for (size_t i = len; i-- > 0;) {
    if (s[i] >= '0' && s[i] <= '9') { lastDigit = i; break; }
  }
  if (lastDigit == len) return len;

  for (size_t i = 0; i < lastDigit; i++) {
    const char c = s[i];
    if (c >= '1' && c <= '9') return i;
    if (c == '0' && (s[i + 1] == '.' || s[i + 1] == ',')) return i;
  }
  return lastDigit;
}

// One string in, two strings out (allocates; prefer dimFindStart() on a device).
template <class S>
inline void dimSplit(const S &in, S &dimPart, S &normalPart)
{
  const size_t start = dimFindStart(in);
  const size_t len   = in.length();

  dimPart = "";
  normalPart = "";
  for (size_t i = 0; i < len; i++) {
    if (i < start) dimPart += in[i];
    else           normalPart += in[i];
  }
}

// ---------------------------------------------------------------------
// Optional drawing helpers. DrawChar and CharWidth can be lambdas or functors:
//   drawChar(int16_t x, int16_t y, char c, uint16_t color)
//   charWidth(char c) -> pixel advance (glyph + spacing)
// ---------------------------------------------------------------------

// Pixel width of a string.
template <class S, class CharWidth>
inline int16_t dimTextWidth(const S &s, CharWidth charWidth)
{
  int16_t w = 0;
  for (size_t i = 0; i < s.length(); i++) w += charWidth(s[i]);
  return w;
}

// Each character is drawn once, in the colour of its part (no copies of the string).
template <class S, class DrawChar, class CharWidth>
inline void dimDrawSplit(int16_t x, int16_t y, const S &text,
                         uint16_t colorNormal, uint16_t colorDim,
                         DrawChar drawChar, CharWidth charWidth)
{
  const size_t start = dimFindStart(text);
  const size_t len   = text.length();

  int16_t cx = x;
  for (size_t i = 0; i < len; i++) {
    drawChar(cx, y, text[i], i < start ? colorDim : colorNormal);
    cx += charWidth(text[i]);
  }
}

// Two-pass overdraw for panels with a transparent-background font: all text in
// the dim colour, then the significant part again in the normal colour. The old
// glyph area must be cleared by the caller on partial updates.
template <class S, class DrawChar, class CharWidth>
inline void dimDrawTwoPass(int16_t x, int16_t y, const S &text,
                           uint16_t colorNormal, uint16_t colorDim,
                           DrawChar drawChar, CharWidth charWidth)
{
  const size_t start = dimFindStart(text);
  const size_t len   = text.length();

  int16_t cx = x, xStart = x;
  for (size_t i = 0; i < len; i++) {
    if (i == start) xStart = cx;
    drawChar(cx, y, text[i], colorDim);
    cx += charWidth(text[i]);
  }

  cx = xStart;
  for (size_t i = start; i < len; i++) {
    drawChar(cx, y, text[i], colorNormal);
    cx += charWidth(text[i]);
  }
}

// HTML for a web page. Only digits and separators are expected (no escaping).
template <class S>
inline S dimToHtml(const S &in)
{
  S d, n, r;
  dimSplit(in, d, n);
  if (d.length()) {
    r += "<span class=\"dim\">";
    r += d;
    r += "</span>";
  }
  r += n;
  return r;
}
