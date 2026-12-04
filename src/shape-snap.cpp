/** @fileoverview Hold-to-straighten shape recognition for pen strokes. */
#include "shape-snap.hpp"

#include <QLineF>
#include <QRectF>
#include <QSizeF>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace shape {
namespace {

/// Points a stroke is resampled to before fitting, evenly by arc length.
constexpr int kSamples = 96;
/// A stroke whose ends meet within this share of its size is closed.
constexpr qreal kClosedGap = 0.2;
/// Mean distance from the stroke to its fitted shape, as a share of the
/// stroke's size, above which the shape is not what was drawn.
constexpr qreal kClosedTolerance = 0.032;
constexpr qreal kOpenTolerance = 0.026;
/// A line may stray from its chord by this share of its length.
constexpr qreal kLineTolerance = 0.07;
/// Within this many degrees of level or plumb, a shape is levelled.
constexpr qreal kLevelLineDegrees = 4.0;
constexpr qreal kLevelShapeDegrees = 15.0;
constexpr qreal kLevelEllipseDegrees = 12.0;
/// An ellipse this round (minor over major axis) is a circle.
constexpr qreal kCircleRatio = 0.85;

qreal degrees(qreal radians) { return radians * 180.0 / std::numbers::pi; }

qreal pathLength(const QVector<QPointF> &points) {
  qreal length = 0.0;
  for (qsizetype index = 1; index < points.size(); ++index)
    length += QLineF(points.at(index - 1), points.at(index)).length();
  return length;
}

QRectF boundsOf(const QVector<QPointF> &points) {
  qreal left = points.first().x();
  qreal right = left;
  qreal top = points.first().y();
  qreal bottom = top;
  for (const QPointF &point : points) {
    left = std::min(left, point.x());
    right = std::max(right, point.x());
    top = std::min(top, point.y());
    bottom = std::max(bottom, point.y());
  }
  return {QPointF(left, top), QPointF(right, bottom)};
}

qreal diagonal(const QRectF &rect) {
  return std::hypot(rect.width(), rect.height());
}

/// `count` points evenly spaced along the polyline, both ends included.
QVector<QPointF> resample(const QVector<QPointF> &points, int count) {
  const qreal total = pathLength(points);
  QVector<QPointF> out;
  out.reserve(count);
  out.push_back(points.first());
  if (total <= 0.0)
    return out;
  const qreal step = total / (count - 1);
  qreal target = step;
  qreal walked = 0.0;
  for (qsizetype index = 1; index < points.size(); ++index) {
    const QLineF segment(points.at(index - 1), points.at(index));
    const qreal length = segment.length();
    while (length > 0.0 && walked + length >= target &&
           out.size() < count - 1) {
      out.push_back(segment.pointAt((target - walked) / length));
      target += step;
    }
    walked += length;
  }
  out.push_back(points.last());
  return out;
}

qreal segmentDistance(const QPointF &point, const QPointF &a,
                      const QPointF &b) {
  const QPointF ab = b - a;
  const qreal lengthSquared = QPointF::dotProduct(ab, ab);
  if (lengthSquared <= 0.0)
    return QLineF(point, a).length();
  const qreal t =
      std::clamp(QPointF::dotProduct(point - a, ab) / lengthSquared, 0.0, 1.0);
  return QLineF(point, a + ab * t).length();
}

/// Ramer–Douglas–Peucker: marks the points of [first, last] that keep the
/// polyline within `epsilon` of the samples.
void simplify(const QVector<QPointF> &points, qsizetype first, qsizetype last,
              qreal epsilon, QVector<bool> &keep) {
  if (last <= first + 1)
    return;
  qreal farthest = -1.0;
  qsizetype split = first;
  for (qsizetype index = first + 1; index < last; ++index) {
    const qreal distance =
        segmentDistance(points.at(index), points.at(first), points.at(last));
    if (distance > farthest) {
      farthest = distance;
      split = index;
    }
  }
  if (farthest <= epsilon)
    return;
  keep[split] = true;
  simplify(points, first, split, epsilon, keep);
  simplify(points, split, last, epsilon, keep);
}

/// Degrees the path turns at `at`: 0 runs straight on, 180 doubles back.
qreal turnAt(const QPointF &before, const QPointF &at, const QPointF &after) {
  const QPointF in = at - before;
  const QPointF out = after - at;
  const qreal lengths = std::hypot(in.x(), in.y()) * std::hypot(out.x(), out.y());
  if (lengths <= 0.0)
    return 0.0;
  return degrees(std::acos(
      std::clamp(QPointF::dotProduct(in, out) / lengths, -1.0, 1.0)));
}

/**
 * Drops corners that barely turn and merges corners closer than
 * `minimumEdge` (a looped corner leaves two), so what remains are the
 * corners the hand meant. A closed polygon wraps; an open one keeps its ends.
 */
QVector<QPointF> cleanCorners(QVector<QPointF> corners, bool closed,
                              qreal minimumTurn, qreal minimumEdge) {
  const auto turn = [&](qsizetype index) {
    const qsizetype count = corners.size();
    return turnAt(corners.at((index + count - 1) % count), corners.at(index),
                  corners.at((index + 1) % count));
  };
  bool changed = true;
  while (changed) {
    changed = false;
    const qsizetype minimum = closed ? 3 : 2;
    if (corners.size() <= minimum)
      break;
    // Merge the shortest edge first: it is two corners for one. A rounded
    // corner leaves a short chamfer, short next to the shape's own sides.
    const qsizetype edges = closed ? corners.size() : corners.size() - 1;
    QVector<qreal> lengths;
    for (qsizetype index = 0; index < edges; ++index)
      lengths.push_back(
          QLineF(corners.at(index), corners.at((index + 1) % corners.size()))
              .length());
    std::nth_element(lengths.begin(), lengths.begin() + lengths.size() / 2,
                     lengths.end());
    qsizetype shortest = -1;
    qreal shortestLength =
        std::max(minimumEdge, 0.3 * lengths.at(lengths.size() / 2));
    for (qsizetype index = 0; index < edges; ++index) {
      const qreal length =
          QLineF(corners.at(index), corners.at((index + 1) % corners.size()))
              .length();
      if (length < shortestLength) {
        shortestLength = length;
        shortest = index;
      }
    }
    if (shortest >= 0) {
      const qsizetype next = (shortest + 1) % corners.size();
      if (!closed && shortest == 0) {
        corners.remove(next); // keep the stroke's first point
      } else if (!closed && next == corners.size() - 1) {
        corners.remove(shortest); // and its last
      } else {
        corners[shortest] = (corners.at(shortest) + corners.at(next)) / 2.0;
        corners.remove(next);
      }
      changed = true;
      continue;
    }
    qsizetype flattest = -1;
    qreal flattestTurn = minimumTurn;
    const qsizetype begin = closed ? 0 : 1;
    const qsizetype end = closed ? corners.size() : corners.size() - 1;
    for (qsizetype index = begin; index < end; ++index) {
      const qreal angle = turn(index);
      if (angle < flattestTurn) {
        flattestTurn = angle;
        flattest = index;
      }
    }
    if (flattest >= 0) {
      corners.remove(flattest);
      changed = true;
    }
  }
  return corners;
}

/// Mean distance from the samples to the polyline (closed or open).
qreal polylineError(const QVector<QPointF> &samples,
                    const QVector<QPointF> &corners, bool closed) {
  qreal total = 0.0;
  const qsizetype edges = closed ? corners.size() : corners.size() - 1;
  for (const QPointF &point : samples) {
    qreal nearest = std::numeric_limits<qreal>::max();
    for (qsizetype index = 0; index < edges; ++index)
      nearest = std::min(
          nearest, segmentDistance(point, corners.at(index),
                                   corners.at((index + 1) % corners.size())));
    total += nearest;
  }
  return total / static_cast<qreal>(samples.size());
}

/// Degrees between a direction and the nearest of level or plumb.
qreal offLevel(qreal angleDegrees) {
  const qreal folded = std::fmod(std::abs(angleDegrees), 90.0);
  return std::min(folded, 90.0 - folded);
}

struct EllipseFit {
  QPointF center;
  qreal major = 0.0; ///< semi-axis along `angle`
  qreal minor = 0.0;
  qreal angle = 0.0; ///< radians
  qreal error = std::numeric_limits<qreal>::max();
};

/// Orientation from the samples' principal axis; extent and center from
/// their spread along it, so the fit spans what was actually drawn.
EllipseFit fitEllipse(const QVector<QPointF> &samples) {
  EllipseFit fit;
  QPointF mean;
  for (const QPointF &point : samples)
    mean += point;
  mean /= static_cast<qreal>(samples.size());
  qreal xx = 0.0;
  qreal xy = 0.0;
  qreal yy = 0.0;
  for (const QPointF &point : samples) {
    const QPointF d = point - mean;
    xx += d.x() * d.x();
    xy += d.x() * d.y();
    yy += d.y() * d.y();
  }
  const qreal angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
  const QPointF u(std::cos(angle), std::sin(angle));
  const QPointF v(-u.y(), u.x());
  qreal uLow = std::numeric_limits<qreal>::max();
  qreal uHigh = std::numeric_limits<qreal>::lowest();
  qreal vLow = uLow;
  qreal vHigh = uHigh;
  for (const QPointF &point : samples) {
    const qreal pu = QPointF::dotProduct(point - mean, u);
    const qreal pv = QPointF::dotProduct(point - mean, v);
    uLow = std::min(uLow, pu);
    uHigh = std::max(uHigh, pu);
    vLow = std::min(vLow, pv);
    vHigh = std::max(vHigh, pv);
  }
  const qreal a = (uHigh - uLow) / 2.0;
  const qreal b = (vHigh - vLow) / 2.0;
  if (a <= 0.0 || b <= 0.0)
    return fit;
  const qreal cu = (uHigh + uLow) / 2.0;
  const qreal cv = (vHigh + vLow) / 2.0;
  fit.center = mean + u * cu + v * cv;
  fit.major = a;
  fit.minor = b;
  fit.angle = angle;
  qreal total = 0.0;
  for (const QPointF &point : samples) {
    const qreal du = QPointF::dotProduct(point - mean, u) - cu;
    const qreal dv = QPointF::dotProduct(point - mean, v) - cv;
    const qreal radius = std::hypot(du, dv);
    const qreal scaled = std::hypot(du / a, dv / b);
    // Distance along the ray from the center, a close enough measure of
    // how far the point sits off the curve.
    total += scaled > 0.0 ? std::abs(radius - radius / scaled) : std::min(a, b);
  }
  fit.error = total / static_cast<qreal>(samples.size());
  return fit;
}

QVector<QPointF> ellipsePoints(const EllipseFit &fit, int count) {
  const QPointF u(std::cos(fit.angle), std::sin(fit.angle));
  const QPointF v(-u.y(), u.x());
  QVector<QPointF> points;
  points.reserve(count + 1);
  for (int index = 0; index <= count; ++index) {
    const qreal t = 2.0 * std::numbers::pi * index / count;
    points.push_back(fit.center + u * (fit.major * std::cos(t)) +
                     v * (fit.minor * std::sin(t)));
  }
  return points;
}

struct CircleFit {
  QPointF center;
  qreal radius = 0.0;
  qreal error = std::numeric_limits<qreal>::max();
};

/// Algebraic (Kåsa) least-squares circle, in coordinates centred on the
/// samples' mean so large canvas offsets do not cost precision.
CircleFit fitCircle(const QVector<QPointF> &samples) {
  CircleFit fit;
  QPointF mean;
  for (const QPointF &point : samples)
    mean += point;
  mean /= static_cast<qreal>(samples.size());
  qreal suu = 0, suv = 0, svv = 0, suuu = 0, svvv = 0, suvv = 0, svuu = 0;
  for (const QPointF &point : samples) {
    const qreal u = point.x() - mean.x();
    const qreal v = point.y() - mean.y();
    suu += u * u;
    suv += u * v;
    svv += v * v;
    suuu += u * u * u;
    svvv += v * v * v;
    suvv += u * v * v;
    svuu += v * u * u;
  }
  const qreal determinant = suu * svv - suv * suv;
  if (std::abs(determinant) < 1e-9)
    return fit;
  const qreal bu = (suuu + suvv) / 2.0;
  const qreal bv = (svvv + svuu) / 2.0;
  const qreal uc = (bu * svv - bv * suv) / determinant;
  const qreal vc = (bv * suu - bu * suv) / determinant;
  fit.center = mean + QPointF(uc, vc);
  fit.radius = std::sqrt(uc * uc + vc * vc +
                         (suu + svv) / static_cast<qreal>(samples.size()));
  qreal total = 0.0;
  for (const QPointF &point : samples)
    total += std::abs(QLineF(point, fit.center).length() - fit.radius);
  fit.error = total / static_cast<qreal>(samples.size());
  return fit;
}

/**
 * Moves each side of a level box to the mean of the samples running along
 * it, so neither rounded corners (which pull the corner points in) nor
 * overshoots (which push the extremes out) decide where a side lies.
 */
void refineSides(const QVector<QPointF> &samples, QPointF &topLeft,
                 QPointF &bottomRight) {
  const QRectF box = QRectF(topLeft, bottomRight).normalized();
  const qreal reach = 0.15 * std::min(box.width(), box.height());
  std::array<qreal, 4> sum{};    // left, top, right, bottom
  std::array<int, 4> count{};
  for (const QPointF &point : samples) {
    const std::array<qreal, 4> distance{
        std::abs(point.x() - box.left()), std::abs(point.y() - box.top()),
        std::abs(point.x() - box.right()), std::abs(point.y() - box.bottom())};
    const auto nearest = static_cast<std::size_t>(
        std::min_element(distance.begin(), distance.end()) - distance.begin());
    // Only the straight run of a side: not near the corners.
    const bool alongX = nearest == 1 || nearest == 3;
    const qreal along = alongX ? point.x() : point.y();
    const qreal low = alongX ? box.left() : box.top();
    const qreal high = alongX ? box.right() : box.bottom();
    if (distance.at(nearest) > reach || along < low + reach ||
        along > high - reach)
      continue;
    sum.at(nearest) += alongX ? point.y() : point.x();
    ++count.at(nearest);
  }
  const auto side = [&](std::size_t index, qreal fallback) {
    return count.at(index) > 0 ? sum.at(index) / count.at(index) : fallback;
  };
  topLeft = QPointF(side(0, box.left()), side(1, box.top()));
  bottomRight = QPointF(side(2, box.right()), side(3, box.bottom()));
}

QString polygonName(qsizetype corners) {
  switch (corners) {
  case 3:
    return QStringLiteral("Triangle");
  case 4:
    return QStringLiteral("Quadrilateral");
  case 5:
    return QStringLiteral("Pentagon");
  case 6:
    return QStringLiteral("Hexagon");
  default:
    return QStringLiteral("Polygon");
  }
}

std::optional<Snapped> recognizeLine(const QVector<QPointF> &stroke) {
  const QPointF first = stroke.first();
  const QPointF last = stroke.last();
  const qreal chord = QLineF(first, last).length();
  if (chord < 10.0)
    return std::nullopt;
  qreal farthest = 0.0;
  for (const QPointF &point : stroke)
    farthest = std::max(farthest, segmentDistance(point, first, last));
  if (farthest > kLineTolerance * chord)
    return std::nullopt;
  Snapped line;
  line.kind = Snapped::Kind::Line;
  line.name = QStringLiteral("Line");
  line.start = first;
  line.end = last;
  const QLineF span(first, last);
  const qreal angle = span.angle(); // counter-clockwise degrees, 0..360
  const qreal nearest = std::round(angle / 90.0) * 90.0;
  if (std::abs(angle - nearest) <= kLevelLineDegrees) {
    QLineF level = span;
    level.setAngle(nearest);
    line.end = level.p2();
  }
  return line;
}

std::optional<Snapped> recognizeClosed(const QVector<QPointF> &stroke,
                                       qreal size) {
  QVector<QPointF> loop = stroke;
  loop.push_back(stroke.first());
  const QVector<QPointF> samples = resample(loop, kSamples);

  // Corners: split the loop at the point farthest from its start, simplify
  // both halves, then keep only real turns.
  qsizetype far = 0;
  qreal farDistance = -1.0;
  for (qsizetype index = 0; index < samples.size() - 1; ++index) {
    const qreal distance = QLineF(samples.first(), samples.at(index)).length();
    if (distance > farDistance) {
      farDistance = distance;
      far = index;
    }
  }
  QVector<bool> keep(samples.size(), false);
  keep[0] = true;
  keep[far] = true;
  const qreal epsilon = 0.045 * size;
  simplify(samples, 0, far, epsilon, keep);
  simplify(samples, far, samples.size() - 1, epsilon, keep);
  QVector<QPointF> corners;
  for (qsizetype index = 0; index < samples.size() - 1; ++index)
    if (keep.at(index))
      corners.push_back(samples.at(index));
  corners = cleanCorners(corners, true, 28.0, 0.1 * size);

  std::optional<Snapped> polygon;
  qreal polygonError = std::numeric_limits<qreal>::max();
  if (corners.size() >= 3 && corners.size() <= 6) {
    bool sharp = true;
    for (qsizetype index = 0; index < corners.size(); ++index) {
      const qsizetype count = corners.size();
      sharp = sharp && turnAt(corners.at((index + count - 1) % count),
                              corners.at(index),
                              corners.at((index + 1) % count)) >= 40.0;
    }
    if (sharp) {
      polygonError = polylineError(samples, corners, true);
      Snapped snapped;
      snapped.kind = Snapped::Kind::Path;
      snapped.name = polygonName(corners.size());
      snapped.points = corners;
      snapped.points.push_back(corners.first());
      if (corners.size() == 4) {
        bool squareCorners = true;
        qreal worstLevel = 0.0;
        for (qsizetype index = 0; index < 4; ++index) {
          squareCorners =
              squareCorners &&
              std::abs(turnAt(corners.at((index + 3) % 4), corners.at(index),
                              corners.at((index + 1) % 4)) -
                       90.0) <= 35.0;
          worstLevel = std::max(
              worstLevel,
              offLevel(QLineF(corners.at(index), corners.at((index + 1) % 4))
                           .angle()));
        }
        if (squareCorners)
          snapped.name = QStringLiteral("Rectangle");
        if (squareCorners && worstLevel <= kLevelShapeDegrees) {
          // Each side sits midway between the two corners nearest it, so a
          // corner that overshoots does not stretch the box.
          QVector<qreal> xs;
          QVector<qreal> ys;
          for (const QPointF &corner : corners) {
            xs.push_back(corner.x());
            ys.push_back(corner.y());
          }
          std::sort(xs.begin(), xs.end());
          std::sort(ys.begin(), ys.end());
          snapped.kind = Snapped::Kind::Rectangle;
          snapped.points.clear();
          snapped.start = QPointF((xs[0] + xs[1]) / 2.0, (ys[0] + ys[1]) / 2.0);
          snapped.end = QPointF((xs[2] + xs[3]) / 2.0, (ys[2] + ys[3]) / 2.0);
          refineSides(samples, snapped.start, snapped.end);
        }
      }
      polygon = snapped;
    }
  }

  const EllipseFit ellipse = fitEllipse(samples);
  const bool ellipseUsable = ellipse.minor >= 0.12 * ellipse.major;
  if (ellipseUsable && ellipse.error < polygonError &&
      ellipse.error <= kClosedTolerance * size) {
    Snapped snapped;
    snapped.kind = Snapped::Kind::Ellipse;
    snapped.name = QStringLiteral("Ellipse");
    QSizeF radii(ellipse.major, ellipse.minor);
    const qreal tilt = offLevel(degrees(ellipse.angle));
    if (ellipse.minor >= kCircleRatio * ellipse.major) {
      const qreal radius = (ellipse.major + ellipse.minor) / 2.0;
      radii = QSizeF(radius, radius);
      snapped.name = QStringLiteral("Circle");
    } else if (tilt <= kLevelEllipseDegrees) {
      // The major axis lies along x or y; which one decides the box.
      const qreal folded = std::fmod(std::abs(degrees(ellipse.angle)), 180.0);
      if (folded > 45.0 && folded < 135.0)
        radii.transpose();
    } else {
      snapped.kind = Snapped::Kind::Path;
      snapped.points = ellipsePoints(ellipse, 72);
      return snapped;
    }
    snapped.start = ellipse.center - QPointF(radii.width(), radii.height());
    snapped.end = ellipse.center + QPointF(radii.width(), radii.height());
    return snapped;
  }
  if (polygon && polygonError <= kClosedTolerance * size)
    return polygon;
  return std::nullopt;
}

std::optional<Snapped> recognizeOpen(const QVector<QPointF> &stroke,
                                     qreal size) {
  const QVector<QPointF> samples = resample(stroke, kSamples);

  std::optional<Snapped> best;
  qreal bestError = kOpenTolerance * size;

  // An arc: a circle fits well and the stroke sweeps a real angle.
  const CircleFit circle = fitCircle(samples);
  if (circle.radius > 0.0 && circle.radius <= 4.0 * size &&
      circle.error < bestError) {
    const auto angleOf = [&](const QPointF &point) {
      return std::atan2(point.y() - circle.center.y(),
                        point.x() - circle.center.x());
    };
    qreal sweep = 0.0;
    for (qsizetype index = 1; index < samples.size(); ++index) {
      qreal step = angleOf(samples.at(index)) - angleOf(samples.at(index - 1));
      if (step > std::numbers::pi)
        step -= 2.0 * std::numbers::pi;
      else if (step < -std::numbers::pi)
        step += 2.0 * std::numbers::pi;
      sweep += step;
    }
    const qreal sweepDegrees = std::abs(degrees(sweep));
    if (sweepDegrees >= 25.0 && sweepDegrees <= 330.0) {
      Snapped arc;
      arc.kind = Snapped::Kind::Path;
      arc.name = QStringLiteral("Arc");
      const qreal from = angleOf(samples.first());
      constexpr int count = 48;
      for (int index = 0; index <= count; ++index) {
        const qreal angle = from + sweep * index / count;
        arc.points.push_back(circle.center +
                             QPointF(std::cos(angle), std::sin(angle)) *
                                 circle.radius);
      }
      best = arc;
      bestError = circle.error;
    }
  }

  // A polyline: one to four sharp corners between straight runs.
  QVector<bool> keep(samples.size(), false);
  keep.first() = true;
  keep.last() = true;
  simplify(samples, 0, samples.size() - 1, 0.05 * size, keep);
  QVector<QPointF> corners;
  for (qsizetype index = 0; index < samples.size(); ++index)
    if (keep.at(index))
      corners.push_back(samples.at(index));
  corners = cleanCorners(corners, false, 25.0, 0.1 * size);
  if (corners.size() >= 3 && corners.size() <= 6) {
    bool sharp = true;
    for (qsizetype index = 1; index + 1 < corners.size(); ++index)
      sharp = sharp && turnAt(corners.at(index - 1), corners.at(index),
                              corners.at(index + 1)) >= 35.0;
    const qreal error = sharp ? polylineError(samples, corners, false)
                              : std::numeric_limits<qreal>::max();
    if (error < bestError) {
      Snapped polyline;
      polyline.kind = Snapped::Kind::Path;
      polyline.name = corners.size() == 3 ? QStringLiteral("Corner")
                                          : QStringLiteral("Polyline");
      polyline.points = corners;
      best = polyline;
    }
  }
  return best;
}

} // namespace

std::optional<Snapped> recognize(const QVector<QPointF> &stroke) {
  if (stroke.size() < 2)
    return std::nullopt;
  const qreal size = diagonal(boundsOf(stroke));
  if (size < 12.0 || pathLength(stroke) < 20.0)
    return std::nullopt;

  if (auto line = recognizeLine(stroke))
    return line;

  // Closed when the stroke comes back to its start: the nearest return in
  // its second half, so an overshoot past the start is trimmed away.
  qsizetype closest = stroke.size() - 1;
  qreal closestGap = QLineF(stroke.first(), stroke.last()).length();
  for (qsizetype index = stroke.size() / 2; index < stroke.size(); ++index) {
    const qreal gap = QLineF(stroke.first(), stroke.at(index)).length();
    if (gap < closestGap) {
      closestGap = gap;
      closest = index;
    }
  }
  const QVector<QPointF> trimmed = stroke.mid(0, closest + 1);
  if (closestGap <= kClosedGap * size &&
      pathLength(trimmed) >= 1.8 * diagonal(boundsOf(trimmed)))
    return recognizeClosed(trimmed, diagonal(boundsOf(trimmed)));
  return recognizeOpen(stroke, size);
}

} // namespace shape
