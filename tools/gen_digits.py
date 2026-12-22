#!/usr/bin/env python3
"""Regenerates src/c/digits.h from the glyph table below.

Each glyph is a list of polylines in a unit box: x 0..0.416, y 0..1 (y down).
A polyline with a single point is a dot (the colon). Run from the repo root:

    python3 tools/gen_digits.py
"""
import os

ADVANCE = 0.395   # pen advance per glyph, in cap heights
STROKE = 0.115    # stroke width, in cap heights

# (x, y) pairs; a new polyline starts at each tuple boundary in the list.
GLYPHS = {
    "0": [[(0.208, 0.0), (0.104, 0.038), (0.030, 0.146), (0.0, 0.309), (0.0, 0.691),
           (0.030, 0.854), (0.104, 0.962), (0.208, 1.0), (0.312, 0.962), (0.386, 0.854),
           (0.416, 0.691), (0.416, 0.309), (0.386, 0.146), (0.312, 0.038), (0.208, 0.0)]],
    "1": [[(0.0, 0.22), (0.208, 0.0), (0.208, 1.0)]],
    "2": [[(0.0, 0.22), (0.05, 0.07), (0.13, 0.01), (0.29, 0.01), (0.38, 0.07),
           (0.416, 0.22), (0.416, 0.33), (0.0, 0.94), (0.416, 0.94)]],
    "3": [[(0.02, 0.14), (0.09, 0.02), (0.208, 0.0), (0.33, 0.02), (0.40, 0.14),
           (0.40, 0.34), (0.28, 0.47), (0.40, 0.60), (0.40, 0.84), (0.33, 0.98),
           (0.208, 1.0), (0.09, 0.98), (0.02, 0.86)]],
    "4": [[(0.31, 1.0), (0.31, 0.0), (0.0, 0.66), (0.416, 0.66)]],
    "5": [[(0.39, 0.0), (0.04, 0.0), (0.03, 0.40), (0.208, 0.34), (0.35, 0.38),
           (0.41, 0.54), (0.41, 0.82), (0.34, 0.97), (0.208, 1.0), (0.07, 0.97),
           (0.01, 0.86)]],
    "6": [[(0.38, 0.02), (0.208, 0.0), (0.07, 0.10), (0.01, 0.34), (0.01, 0.80),
           (0.08, 0.97), (0.208, 1.0), (0.34, 0.97), (0.41, 0.80), (0.41, 0.62),
           (0.34, 0.48), (0.208, 0.44), (0.07, 0.48), (0.01, 0.60)]],
    "7": [[(0.0, 0.0), (0.416, 0.0), (0.14, 1.0)]],
    "8": [[(0.208, 0.494), (0.10, 0.445), (0.03, 0.358), (0.01, 0.25), (0.03, 0.142),
           (0.10, 0.055), (0.208, 0.006), (0.316, 0.055), (0.386, 0.142), (0.406, 0.25),
           (0.386, 0.358), (0.316, 0.445), (0.208, 0.494), (0.10, 0.555), (0.03, 0.642),
           (0.01, 0.75), (0.03, 0.858), (0.10, 0.945), (0.208, 0.994), (0.316, 0.945),
           (0.386, 0.858), (0.406, 0.75), (0.386, 0.642), (0.316, 0.555), (0.208, 0.494)]],
    "9": [[(0.04, 0.98), (0.208, 1.0), (0.35, 0.90), (0.41, 0.66), (0.41, 0.20),
           (0.34, 0.03), (0.208, 0.0), (0.08, 0.03), (0.01, 0.20), (0.01, 0.38),
           (0.08, 0.52), (0.208, 0.56), (0.35, 0.52), (0.41, 0.40)]],
    ":": [[(0.19, 0.30)], [(0.19, 0.70)]],
}


def main():
    points, polylines, glyphs = [], [], []
    for ch, lines in GLYPHS.items():
        first = len(polylines)
        for line in lines:
            polylines.append((len(points), len(line)))
            points.extend(line)
        glyphs.append((ch, first, len(lines)))

    out = ["#pragma once", "",
           "// Vector digits for the clock, in a unit box: x 0..0.416, y 0..1 (y down).",
           "// Each glyph is a list of polylines; a polyline of one point is a dot (the",
           "// colon). The same table drives the design preview, so the mock and the watch",
           "// agree. Generated file - edit tools/gen_digits.py, not this.", "",
           "#include <stdint.h>", "",
           "#define DIGIT_ADVANCE %.3ff" % ADVANCE,
           "#define DIGIT_STROKE %.3ff" % STROKE, "",
           "typedef struct {", "  float x, y;", "} DigitPoint;", "",
           "typedef struct {", "  uint16_t first;  // index into DIGIT_POINTS",
           "  uint8_t count;", "} DigitPolyline;", "",
           "typedef struct {", "  char ch;", "  uint8_t first;  // index into DIGIT_POLYLINES",
           "  uint8_t count;", "} DigitGlyph;", "",
           "static const DigitPoint DIGIT_POINTS[] = {"]
    out += ["    {%.3ff, %.3ff}," % p for p in points]
    out += ["};", "", "static const DigitPolyline DIGIT_POLYLINES[] = {"]
    out += ["    {%d, %d}," % p for p in polylines]
    out += ["};", "", "static const DigitGlyph DIGIT_GLYPHS[] = {"]
    out += ["    {'%s', %d, %d}," % g for g in glyphs]
    out += ["};", "",
            "#define DIGIT_GLYPH_COUNT ((int)(sizeof(DIGIT_GLYPHS) / sizeof(DIGIT_GLYPHS[0])))", ""]

    path = os.path.join(os.path.dirname(__file__), "..", "src", "c", "digits.h")
    with open(path, "w") as f:
        f.write("\n".join(out))
    print("wrote", os.path.normpath(path))


if __name__ == "__main__":
    main()
