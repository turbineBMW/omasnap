#pragma once

#include <QtGlobal>

#include <limits>

/**
 * Palm rejection for a touchscreen that shares the glass with a pen.
 *
 * Qt turns the first finger of an unhandled touch into mouse events, so a
 * palm resting on the screen while the pen writes would otherwise start
 * strokes, move layers or end the pen's own drag. The pen wins: while it is
 * in proximity, and for a short grace period after any pen or mouse event,
 * a new touch is dropped until it lifts. A touch that was already drawing
 * when the pen arrives is aborted (the palm landed first) and also dropped
 * until it lifts. Time is passed in so the rules are testable without a clock.
 */
class PalmGuard {
public:
  /// How long after the last pen or mouse event a new touch is still a palm.
  static constexpr qint64 graceMs = 700;
  /// A proximity-in with no pen event for this long is treated as missed
  /// proximity-out, so a lost event cannot disable touch for good.
  static constexpr qint64 proximityStaleMs = 5000;

  enum class Verdict { Pass, Drop };

  /**
   * Records pen, tablet or mouse activity. Returns true when a touch that
   * was passing through must be aborted now; it is dropped from here on.
   */
  bool precisePointer(qint64 nowMs);
  void penProximity(bool inProximity, qint64 nowMs);

  Verdict touchPress(qint64 nowMs);
  Verdict touchMove() const;
  Verdict touchRelease();

  [[nodiscard]] bool touchDown() const { return touchDown_; }
  [[nodiscard]] bool touchDropped() const { return touchDropped_; }

  /// The pen is hovering, or was used within the grace period.
  [[nodiscard]] bool penNear(qint64 nowMs) const;

private:

  static constexpr qint64 never = std::numeric_limits<qint64>::min() / 2;
  qint64 lastPreciseMs_ = never;
  bool penInProximity_ = false;
  bool touchDown_ = false;
  bool touchDropped_ = false;
};
