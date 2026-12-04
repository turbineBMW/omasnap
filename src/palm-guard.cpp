#include "palm-guard.hpp"

bool PalmGuard::penNear(qint64 nowMs) const {
  const qint64 idle = nowMs - lastPreciseMs_;
  if (penInProximity_ && idle < proximityStaleMs)
    return true;
  return idle < graceMs;
}

bool PalmGuard::precisePointer(qint64 nowMs) {
  lastPreciseMs_ = nowMs;
  if (!touchDown_ || touchDropped_)
    return false;
  touchDropped_ = true;
  return true;
}

void PalmGuard::penProximity(bool inProximity, qint64 nowMs) {
  penInProximity_ = inProximity;
  // Leaving proximity still starts the grace period: the hand that held the
  // pen is usually still on the glass.
  precisePointer(nowMs);
}

PalmGuard::Verdict PalmGuard::touchPress(qint64 nowMs) {
  touchDown_ = true;
  touchDropped_ = penNear(nowMs);
  return touchDropped_ ? Verdict::Drop : Verdict::Pass;
}

PalmGuard::Verdict PalmGuard::touchMove() const {
  return touchDropped_ ? Verdict::Drop : Verdict::Pass;
}

PalmGuard::Verdict PalmGuard::touchRelease() {
  const Verdict verdict = touchDropped_ ? Verdict::Drop : Verdict::Pass;
  touchDown_ = false;
  touchDropped_ = false;
  return verdict;
}
