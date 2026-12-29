#pragma once
// The glass's shape. Most are rectangles the size of the display; a round one is a circle as wide as a square display,
// and its corners are not there at all. What sits on the glass (the pages, the status, the credit, an aircraft card, the
// aircraft and their labels) asks here where it may go, so nothing lands in a corner nobody can see or touch.
#include <algorithm>
#include <cmath>

namespace sky::glass {

struct Shape {
  int width = 0, height = 0;
  bool round = false;
  double radius() const { return std::min(width, height) / 2.0; }
};

// Whether the point (x, y) is on the glass, or within `margin` of it.
inline bool holds(const Shape &g, double x, double y, double margin = 0) {
  if (!g.round) return x >= -margin && x <= g.width + margin && y >= -margin && y <= g.height + margin;
  return std::hypot(x - g.width / 2.0, y - g.height / 2.0) <= g.radius() + margin;
}

// Whether a box at (x, y), `w` by `h`, lies wholly on the glass: on a circle, all four of its corners do.
inline bool holds_box(const Shape &g, double x, double y, double w, double h) {
  if (x < 0 || y < 0 || x + w > g.width || y + h > g.height) return false;
  return !g.round || (holds(g, x, y) && holds(g, x + w, y) && holds(g, x, y + h) && holds(g, x + w, y + h));
}

// How far in from the top (or the bottom) edge a box `w` wide, centered across the glass, must sit for its corners to
// be on it: none on a rectangle; on a circle, the more the wider the box, and half the circle for one wider than it.
inline int edge_inset(const Shape &g, int w) {
  if (!g.round) return 0;
  const double r = g.radius(), half = w / 2.0;
  if (half >= r) return (int) std::ceil(r);
  return (int) std::ceil(r - std::sqrt(r * r - half * half));
}

// How far up from the bottom edge the foot of a box `w` wide, centered, must be to lie on the glass (`gap` from its
// edge) and clear of what is under it along that edge: `under_w` wide, `under_h` tall and `under_gap` from the edge
// itself.
inline int foot_above(const Shape &g, int w, int gap, int under_w, int under_h, int under_gap, int between) {
  return std::max(edge_inset(g, w) + gap, edge_inset(g, under_w) + under_gap + under_h + between);
}

// A page over the whole glass (the menu, the keyboard, the weather): its padding on each side, `pad` on a rectangle; on
// a circle `pad` inside the largest square the circle holds, so its rows and keys are never cut off by the edge. With
// `most`, its content is no wider than that, in the middle of a glass that has more room.
struct Insets {
  int left = 0, top = 0, right = 0, bottom = 0;
};
inline Insets page(const Shape &g, int pad, int most = 0) {
  if (!g.round) {
    const int x = most > 0 ? std::max(pad, (g.width - most) / 2) : pad;
    return {x, pad, x, pad};
  }
  const int side = (int) std::floor(g.radius() * std::sqrt(2.0));
  const int x = (g.width - side + 1) / 2 + pad, y = (g.height - side + 1) / 2 + pad;
  return {x, y, x, y};
}
// The width a page leaves its content.
inline int page_width(const Shape &g, int pad) {
  const Insets in = page(g, pad);
  return g.width - in.left - in.right;
}

}  // namespace sky::glass
