#pragma once

#include <QPointF>
#include <QString>
#include <QVector>

#include <optional>

/**
 * Shape recognition for a pen stroke held still at its end, the way a
 * tablet's "hold to straighten" works: a wobbly line becomes a line, a
 * loop becomes an ellipse or circle, a box becomes a rectangle.
 *
 * Shapes Omasnap has a layer for (line, rectangle, ellipse) come back as
 * that kind, axis-aligned, so they stay resizable. Anything level enough
 * is levelled. Shapes without a layer of their own — triangles, polygons,
 * a box or ellipse drawn far from level, arcs, an open corner — come back
 * as a Path: clean geometry for a freehand layer with no smoothing.
 * Strokes that fit nothing well return nullopt and stay as drawn.
 *
 * Pure geometry on annotation-space points; no Qt widgets, no clock.
 */
namespace shape {

struct Snapped {
  enum class Kind { Line, Rectangle, Ellipse, Path };

  Kind kind = Kind::Path;
  /// Line: its two ends, in drawing order. Rectangle/Ellipse: two opposite
  /// corners of the bounding box.
  QPointF start;
  QPointF end;
  /// Path: the polyline; a closed path repeats its first point at the end.
  QVector<QPointF> points;
  /// What the stroke was read as ("Line", "Circle", "Triangle", …).
  QString name;
};

/// Recognizes a stroke; nullopt leaves it freehand.
[[nodiscard]] std::optional<Snapped> recognize(const QVector<QPointF> &stroke);

} // namespace shape
