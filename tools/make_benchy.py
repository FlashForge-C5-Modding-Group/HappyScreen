#!/usr/bin/env python3
"""Writes src/benchy_shape.h from assets/benchy.svg: the drawing's lines, and the
areas between them to colour in.

The drawing is from jiib (https://github.com/mrmees/jiib), GPL-3.0."""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
STEPS = 8  # to a curve


def points_of(path):
    """the lines of a path of M, L and C"""
    points = []
    for command, numbers in re.findall(r"([A-Za-z])([^A-Za-z]*)", path):
        n = [float(x) for x in re.findall(r"-?[\d.]+", numbers)]
        pairs = list(zip(n[::2], n[1::2]))
        if command in "ML":
            points += pairs
        elif command == "C":
            for i in range(0, len(pairs), 3):
                a, (b, c, d) = points[-1], pairs[i:i + 3]
                for s in range(1, STEPS + 1):
                    t = s / STEPS
                    u = 1 - t
                    points.append(tuple(u**3 * a[k] + 3 * u * u * t * b[k] + 3 * u * t * t * c[k] + t**3 * d[k]
                                        for k in (0, 1)))
        else:
            raise ValueError(command)
    return points


def simpler(points, off=1.2):
    """without the points that are on the way to the next (Douglas and Peucker)"""
    if len(points) < 3:
        return points
    (ax, ay), (bx, by) = points[0], points[-1]
    length = max(1e-6, ((bx - ax)**2 + (by - ay)**2)**0.5)
    far = [abs((bx - ax) * (ay - y) - (ax - x) * (by - ay)) / length if length > 1 else ((x - ax)**2 + (y - ay)**2)**0.5
           for x, y in points]
    i = max(range(len(points)), key=far.__getitem__)
    return simpler(points[:i + 1])[:-1] + simpler(points[i:]) if far[i] > off else [points[0], points[-1]]


def main():
    svg = (ROOT / "assets/benchy.svg").read_text(encoding="utf-8")
    lines = [simpler(points_of(d)) for d in re.findall(r' d="([^"]*)"', svg)]
    hull, rail, door, roof, back, deck, box, front, cap, funnel, funnel_front = lines[:11]
    # what is behind first; the hull hides the lower ends of the rest
    areas = [
        ("0xE8762B", funnel + funnel_front[::-1]),
        ("0xF58A3C", cap),
        ("0xF79A50", box + back[-1:]),
        ("0xF58A3C", back + front[::-1]),
        ("0x3A2418", door),
        ("0xE8762B", roof),
        ("0xF58A3C", hull + deck[::-1]),
        ("0xFFB074", deck + rail[::-1]),
    ]
    out = ["// Made by tools/make_benchy.py from assets/benchy.svg, a drawing from jiib",
           "// (https://github.com/mrmees/jiib), GPL-3.0.", "#pragma once", "", "#include <cstdint>", "#include <vector>", "",
           "namespace BenchyShape {", "", "struct Point {", "  int16_t x, y;", "};", "struct Area {", "  uint32_t colour;",
           "  std::vector<Point> points;", "};", ""]

    def listed(points):
        return "{" + ", ".join("{%d, %d}" % (round(x), round(y)) for x, y in points) + "}"

    out.append("inline std::vector<Area> areas() {\n  return {")
    out += ["    {%s, %s}," % (colour, listed(points)) for colour, points in areas]
    out.append("  };\n}\n\ninline std::vector<std::vector<Point>> lines() {\n  return {")
    out += ["    %s," % listed(points) for points in lines]
    out.append("  };\n}\n\n}  // namespace BenchyShape")
    (ROOT / "src/benchy_shape.h").write_text("\n".join(out) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
