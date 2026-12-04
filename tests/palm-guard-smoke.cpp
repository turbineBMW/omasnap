/** @fileoverview Exercises palm rejection: touch yields to the pen. */
#include "palm-guard-smoke.hpp"

#include "capture.hpp"
#include "editor.hpp"
#include "palm-guard.hpp"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QMouseEvent>
#include <QPointF>
#include <QPointingDevice>
#include <QtTest/QTest>

namespace {

using Verdict = PalmGuard::Verdict;

bool runRules(QString &error) {
  {
    PalmGuard guard;
    if (guard.touchPress(10'000) != Verdict::Pass ||
        guard.touchMove() != Verdict::Pass ||
        guard.touchRelease() != Verdict::Pass) {
      error = QStringLiteral("A touch with no pen nearby was rejected");
      return false;
    }
  }
  {
    PalmGuard guard;
    guard.precisePointer(10'000);
    if (guard.touchPress(10'000 + PalmGuard::graceMs - 1) != Verdict::Drop ||
        guard.touchMove() != Verdict::Drop ||
        guard.touchRelease() != Verdict::Drop) {
      error = QStringLiteral("A touch just after the pen was not dropped");
      return false;
    }
    if (guard.touchPress(10'000 + PalmGuard::graceMs) != Verdict::Pass) {
      error = QStringLiteral("Touch stayed off after the grace period");
      return false;
    }
    guard.touchRelease();
  }
  {
    PalmGuard guard;
    guard.penProximity(true, 0);
    if (guard.touchPress(PalmGuard::proximityStaleMs - 1) != Verdict::Drop) {
      error = QStringLiteral("A touch with the pen hovering was not dropped");
      return false;
    }
    guard.touchRelease();
    if (guard.touchPress(PalmGuard::proximityStaleMs) != Verdict::Pass) {
      error = QStringLiteral("A missed proximity-out disabled touch for good");
      return false;
    }
    guard.touchRelease();
    guard.penProximity(true, 20'000);
    guard.penProximity(false, 20'000);
    if (guard.touchPress(20'000 + PalmGuard::graceMs - 1) != Verdict::Drop) {
      error = QStringLiteral("Leaving proximity skipped the grace period");
      return false;
    }
    guard.touchRelease();
  }
  {
    // The palm lands first, then the pen arrives.
    PalmGuard guard;
    guard.touchPress(10'000);
    if (!guard.precisePointer(10'100) || guard.touchMove() != Verdict::Drop ||
        guard.precisePointer(10'200) ||
        guard.touchRelease() != Verdict::Drop || guard.touchDown()) {
      error = QStringLiteral("A palm that landed first was not aborted once");
      return false;
    }
  }
  return true;
}

void sendMouse(QWidget &widget, QEvent::Type type, QPointF point,
               Qt::MouseButtons buttons, const QPointingDevice *device) {
  const Qt::MouseButton button =
      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
  QMouseEvent event(type, point, widget.mapToGlobal(point), button, buttons,
                    Qt::NoModifier, device);
  QApplication::sendEvent(&widget, &event);
}

void touchStroke(QWidget &widget, QPointF from, QPointF to,
                 const QPointingDevice *touch) {
  sendMouse(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, touch);
  for (int step = 1; step <= 8; ++step)
    sendMouse(widget, QEvent::MouseMove, from + (to - from) * step / 8.0,
              Qt::LeftButton, touch);
  sendMouse(widget, QEvent::MouseButtonRelease, to, Qt::NoButton, touch);
}

} // namespace

bool runPalmGuardSmoke(QApplication &application, QString &error) {
  if (!runRules(error))
    return false;

  CaptureData capture;
  capture.monitor.name = QStringLiteral("TEST");
  capture.monitor.geometry = {0, 0, 400, 300};
  capture.monitor.pixelSize = {400, 300};
  capture.monitor.scale = 1.0;
  capture.source = QImage(400, 300, QImage::Format_ARGB32_Premultiplied);
  capture.source.fill(QColor(240, 240, 240));
  capture.previewSize = capture.source.size();

  const QPointingDevice *touch = QTest::createTouchDevice();
  const QPointingDevice *mouse = QPointingDevice::primaryPointingDevice();

  CaptureEditor editor(capture, CaptureEditor::CaptureMode::File);
  editor.setSuppressSnapshots(true);
  editor.resize(800, 600);
  editor.show();
  application.processEvents();
  const QPointF origin = editor.editImageRectForTest().topLeft();
  QTest::keyClick(&editor, Qt::Key_F);

  // No pen nearby: a finger still draws.
  touchStroke(editor, origin + QPointF(40, 40), origin + QPointF(200, 60), touch);
  application.processEvents();
  if (editor.annotationCountForTest() != 1) {
    error = QStringLiteral("A finger stroke with no pen nearby did not draw");
    return false;
  }

  // The pen hovers, then a palm drags: nothing is drawn.
  sendMouse(editor, QEvent::MouseMove, origin + QPointF(300, 200), Qt::NoButton,
            mouse);
  touchStroke(editor, origin + QPointF(40, 120), origin + QPointF(200, 160),
              touch);
  application.processEvents();
  if (editor.annotationCountForTest() != 1) {
    error = QStringLiteral("A palm drag next to the hovering pen drew a stroke");
    return false;
  }

  // The palm lands before the pen, which then draws: only the pen's stroke.
  QTest::qWait(static_cast<int>(PalmGuard::graceMs) + 50);
  const QPointF palm = origin + QPointF(60, 220);
  sendMouse(editor, QEvent::MouseButtonPress, palm, Qt::LeftButton, touch);
  sendMouse(editor, QEvent::MouseMove, palm + QPointF(30, 5), Qt::LeftButton,
            touch);
  QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier,
                    (origin + QPointF(250, 40)).toPoint());
  for (int step = 1; step <= 6; ++step)
    QTest::mouseMove(&editor, (origin + QPointF(250 + step * 15, 50)).toPoint(),
                     1);
  sendMouse(editor, QEvent::MouseMove, palm + QPointF(60, 10), Qt::LeftButton,
            touch);
  QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier,
                      (origin + QPointF(350, 50)).toPoint());
  sendMouse(editor, QEvent::MouseButtonRelease, palm + QPointF(60, 10),
            Qt::NoButton, touch);
  application.processEvents();
  if (editor.annotationCountForTest() != 2) {
    error = QStringLiteral("A palm that landed first kept or broke the stroke "
                           "(%1 layers, wanted 2)")
                .arg(editor.annotationCountForTest());
    return false;
  }
  if (!editor.statusForTest().contains(QStringLiteral("smoothing"))) {
    error = QStringLiteral("Aborting the palm disarmed the pen tool: %1")
                .arg(editor.statusForTest());
    return false;
  }
  return true;
}
