/** @fileoverview Hold-to-straighten recognition and the editor's pen mode. */
#include "shape-snap-smoke.hpp"

#include "capture.hpp"
#include "editor.hpp"
#include "palm-guard.hpp"
#include "shape-snap.hpp"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QLineF>
#include <QMouseEvent>
#include <QPointF>
#include <QPointingDevice>
#include <QtTest/QTest>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

using shape::Snapped;
using Kind = Snapped::Kind;

/// Deterministic wobble: a hand is not a ruler.
QPointF wobble(int index, qreal amount) {
  return {amount * std::sin(index * 0.71) + 0.5 * amount * std::sin(index * 2.3),
          amount * std::cos(index * 0.53) + 0.5 * amount * std::sin(index * 1.7)};
}

QVector<QPointF> polyline(const QVector<QPointF> &corners, int perEdge,
                          qreal noise) {
  QVector<QPointF> out;
  int index = 0;
  for (qsizetype edge = 0; edge + 1 < corners.size(); ++edge)
    for (int step = 0; step < perEdge; ++step, ++index)
      out.push_back(QLineF(corners.at(edge), corners.at(edge + 1))
                        .pointAt(static_cast<qreal>(step) / perEdge) +
                    wobble(index, noise));
  out.push_back(corners.last());
  return out;
}

QVector<QPointF> ellipse(QPointF center, qreal a, qreal b, qreal rotation,
                         qreal from, qreal sweep, int count, qreal noise) {
  QVector<QPointF> out;
  for (int index = 0; index <= count; ++index) {
    const qreal t = from + sweep * index / count;
    const QPointF p(a * std::cos(t), b * std::sin(t));
    out.push_back(center +
                  QPointF(p.x() * std::cos(rotation) - p.y() * std::sin(rotation),
                          p.x() * std::sin(rotation) + p.y() * std::cos(rotation)) +
                  wobble(index, noise));
  }
  return out;
}

bool near(const QPointF &a, const QPointF &b, qreal tolerance) {
  return QLineF(a, b).length() <= tolerance;
}

struct Case {
  const char *name;
  QVector<QPointF> stroke;
  std::optional<Kind> kind;
  QPointF start{};
  QPointF end{};
  qreal tolerance = 0.0; ///< 0 skips the geometry check
};

} // namespace

bool runShapeSnapRules(QString &error) {
  constexpr qreal pi = std::numbers::pi;
  QVector<QPointF> tilted;
  for (const QPointF corner : {QPointF(0, 0), QPointF(200, 0), QPointF(200, 120),
                               QPointF(0, 120), QPointF(0, 0)})
    tilted.push_back(QPointF(300 + corner.x() * std::cos(0.5) -
                                 corner.y() * std::sin(0.5),
                             200 + corner.x() * std::sin(0.5) +
                                 corner.y() * std::cos(0.5)));
  QVector<QPointF> scribble;
  for (int index = 0; index < 200; ++index)
    scribble.push_back({100 + index * 1.5 + 40 * std::sin(index * 0.37),
                        200 + 60 * std::sin(index * 0.23) * std::cos(index * 0.11)});
  QVector<QPointF> cursive;
  for (int index = 0; index < 160; ++index)
    cursive.push_back({100 + index * 2.0, 200 + 25 * std::sin(index * 0.4)});

  const QVector<Case> cases{
      {"line", polyline({{100, 100}, {400, 180}}, 60, 2.0), Kind::Line,
       {100, 100}, {400, 180}, 4.0},
      {"near-level line levels", polyline({{100, 100}, {400, 110}}, 60, 1.5),
       Kind::Line, {100, 101.5}, {400, 101.5}, 2.0},
      {"circle with overshoot",
       ellipse({300, 300}, 100, 96, 0, 0, 2 * pi + 0.4, 120, 2.5),
       Kind::Ellipse, {200, 200}, {400, 400}, 6.0},
      {"circle with a gap",
       ellipse({300, 300}, 100, 104, 0, 0.3, 2 * pi - 0.5, 120, 2.5),
       Kind::Ellipse, {198, 198}, {402, 402}, 8.0},
      {"wide ellipse", ellipse({300, 300}, 100, 50, 0.05, 0, 2 * pi + 0.2, 120, 2.0),
       Kind::Ellipse, {200, 250}, {400, 350}, 6.0},
      {"tall ellipse", ellipse({300, 300}, 50, 110, 0, 0, 2 * pi, 120, 2.0),
       Kind::Ellipse, {250, 190}, {350, 410}, 6.0},
      {"tilted ellipse stays tilted",
       ellipse({300, 300}, 120, 50, 0.7, 0, 2 * pi + 0.1, 120, 2.0), Kind::Path},
      {"rectangle",
       polyline({{100, 100}, {320, 104}, {318, 230}, {98, 226}, {102, 104}}, 30, 2.0),
       Kind::Rectangle, {100, 102}, {319, 228}, 4.0},
      {"rectangle with overshoot",
       polyline({{100, 100}, {320, 100}, {320, 230}, {100, 230}, {100, 90}}, 30, 2.5),
       Kind::Rectangle, {100, 100}, {320, 230}, 4.0},
      {"tilted rectangle stays tilted", polyline(tilted, 30, 2.0), Kind::Path},
      {"triangle", polyline({{200, 100}, {320, 300}, {80, 300}, {200, 100}}, 40, 2.0),
       Kind::Path},
      {"corner", polyline({{100, 100}, {100, 300}, {300, 300}}, 40, 1.5), Kind::Path},
      {"arc", ellipse({300, 300}, 150, 150, 0, pi, pi / 2, 60, 1.5), Kind::Path},
      {"scribble", scribble, std::nullopt},
      {"handwriting", cursive, std::nullopt},
      {"dot", polyline({{100, 100}, {104, 103}}, 10, 0.5), std::nullopt},
  };
  for (const Case &test : cases) {
    const std::optional<Snapped> snapped = shape::recognize(test.stroke);
    if (snapped.has_value() != test.kind.has_value() ||
        (snapped && snapped->kind != *test.kind)) {
      error = QStringLiteral("Shape snap read the %1 as %2")
                  .arg(QString::fromLatin1(test.name),
                       snapped ? snapped->name : QStringLiteral("nothing"));
      return false;
    }
    if (snapped && test.tolerance > 0.0 &&
        (!near(snapped->start, test.start, test.tolerance) ||
         !near(snapped->end, test.end, test.tolerance))) {
      error = QStringLiteral("Shape snap put the %1 at (%2,%3)-(%4,%5)")
                  .arg(QString::fromLatin1(test.name))
                  .arg(snapped->start.x())
                  .arg(snapped->start.y())
                  .arg(snapped->end.x())
                  .arg(snapped->end.y());
      return false;
    }
  }
  const std::optional<Snapped> triangle = shape::recognize(cases.at(10).stroke);
  if (!triangle || triangle->points.size() != 4 ||
      triangle->points.first() != triangle->points.last()) {
    error = QStringLiteral("A triangle did not close into three corners");
    return false;
  }
  return true;
}

namespace {

const QPointingDevice *testEraser() {
  static const auto *eraser = new QPointingDevice(
      QStringLiteral("omasnap test eraser"), 4243,
      QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Eraser,
      QInputDevice::Capability::Position | QInputDevice::Capability::Pressure,
      1, 3);
  return eraser;
}

const QPointingDevice *testPen() {
  static const auto *pen = new QPointingDevice(
      QStringLiteral("omasnap test pen"), 4242,
      QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Pen,
      QInputDevice::Capability::Position | QInputDevice::Capability::Pressure,
      1, 3);
  return pen;
}

void send(QWidget &widget, QEvent::Type type, QPointF point,
          const QPointingDevice *device) {
  const Qt::MouseButton button =
      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
  const Qt::MouseButtons buttons =
      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
  QMouseEvent event(type, point, widget.mapToGlobal(point), button, buttons,
                    Qt::NoModifier, device);
  QApplication::sendEvent(&widget, &event);
}

/// Draws `points` (widget space); `holdMs` > 0 rests at the end first.
void draw(QWidget &widget, const QVector<QPointF> &points,
          const QPointingDevice *device, int holdMs = 0,
          const QVector<QPointF> &after = {}) {
  send(widget, QEvent::MouseButtonPress, points.first(), device);
  for (qsizetype index = 1; index < points.size(); ++index)
    send(widget, QEvent::MouseMove, points.at(index), device);
  if (holdMs > 0)
    QTest::qWait(holdMs);
  for (const QPointF &point : after)
    send(widget, QEvent::MouseMove, point, device);
  send(widget, QEvent::MouseButtonRelease,
       after.isEmpty() ? points.last() : after.last(), device);
}

CaptureData testCapture() {
  CaptureData capture;
  capture.monitor.name = QStringLiteral("TEST");
  capture.monitor.geometry = {0, 0, 800, 600};
  capture.monitor.pixelSize = {800, 600};
  capture.monitor.scale = 1.0;
  capture.source = QImage(800, 600, QImage::Format_ARGB32_Premultiplied);
  capture.source.fill(QColor(235, 235, 235));
  capture.previewSize = capture.source.size();
  return capture;
}

QVector<QPointF> offset(QVector<QPointF> points, QPointF by) {
  for (QPointF &point : points)
    point += by;
  return points;
}

} // namespace

bool runShapeSnapSmoke(QApplication &application, QString &error) {
  if (!runShapeSnapRules(error))
    return false;
  const QPointingDevice *pen = testPen();
  const QPointingDevice *mouse = QPointingDevice::primaryPointingDevice();
  const int hold = 650;

  // A region dragged with the pen opens the editor on the pen, even when
  // the capture would otherwise go straight to the clipboard.
  {
    CaptureEditor editor(testCapture(), CaptureEditor::CaptureMode::Region,
                         QuickOutputMode::Copy);
    editor.setSuppressSnapshots(true);
    editor.setProcessLauncherForTest(
        [](const QString &, const QStringList &) { return true; });
    editor.resize(800, 600);
    editor.show();
    application.processEvents();
    draw(editor, {{100, 100}, {400, 300}, {700, 500}}, pen);
    application.processEvents();
    if (!editor.penModeForTest() ||
        editor.armedToolForTest() != CaptureEditor::Tool::Freehand) {
      error = QStringLiteral("A pen-selected region did not open the editor "
                             "on the pen (pen mode %1)")
                  .arg(editor.penModeForTest());
      return false;
    }
  }

  CaptureEditor editor(testCapture(), CaptureEditor::CaptureMode::File);
  editor.setSuppressSnapshots(true);
  editor.resize(1000, 750);
  editor.show();
  application.processEvents();
  QTest::keyClick(&editor, Qt::Key_F);
  const QPointF origin = editor.editImageRectForTest().topLeft();
  const auto last = [&] { return editor.currentAnnotationsForTest().last(); };

  // A quick pen stroke stays freehand.
  draw(editor, offset(ellipse({0, 0}, 60, 60, 0, 0, 2 * std::numbers::pi, 40, 1.0),
                      origin + QPointF(150, 150)),
       pen);
  if (editor.annotationCountForTest() != 1 ||
      last().kind != Annotation::Kind::Freehand) {
    error = QStringLiteral("A pen stroke that did not rest was straightened");
    return false;
  }
  // The same loop, held at the end, becomes a circle layer.
  draw(editor, offset(ellipse({0, 0}, 60, 60, 0, 0, 2 * std::numbers::pi, 40, 1.0),
                      origin + QPointF(350, 150)),
       pen, hold);
  if (editor.annotationCountForTest() != 2 ||
      last().kind != Annotation::Kind::Ellipse) {
    error = QStringLiteral("A held pen loop did not become an ellipse (%1)")
                .arg(editor.statusForTest());
    return false;
  }
  // A held line, then dragged on: the line's end follows the pen.
  const QPointF lineFrom = origin + QPointF(100, 350);
  const QPointF lineTo = origin + QPointF(300, 352);
  const QPointF stretched = origin + QPointF(360, 420);
  draw(editor, polyline({lineFrom, lineTo}, 30, 1.0), pen, hold,
       {lineTo + QPointF(20, 20), stretched});
  if (editor.annotationCountForTest() != 3 ||
      last().kind != Annotation::Kind::Line) {
    error = QStringLiteral("A held pen line did not become a line layer");
    return false;
  }
  const QPointF stretchedEnd = editor.annotationPointToWidgetForTest(last().end);
  if (!near(stretchedEnd, stretched, 3.0)) {
    error = QStringLiteral("Dragging after the snap left the line's end at "
                           "(%1,%2)")
                .arg(stretchedEnd.x())
                .arg(stretchedEnd.y());
    return false;
  }
  // The mouse never straightens: holding still is just a pause.
  QTest::qWait(static_cast<int>(PalmGuard::graceMs));
  draw(editor, polyline({origin + QPointF(100, 500), origin + QPointF(300, 500)},
                        30, 1.0),
       mouse, hold);
  if (editor.annotationCountForTest() != 4 ||
      last().kind != Annotation::Kind::Freehand) {
    error = QStringLiteral("A held mouse stroke was straightened");
    return false;
  }

  // Outside pen mode a finger still draws (touch is declined and arrives as
  // mouse events).
  QPointingDevice *touch = QTest::createTouchDevice();
  QTest::qWait(static_cast<int>(PalmGuard::graceMs) + 50);
  const QPoint fingerFrom = (origin + QPointF(500, 400)).toPoint();
  QTest::touchEvent(&editor, touch).press(0, fingerFrom);
  for (int step = 1; step <= 6; ++step)
    QTest::touchEvent(&editor, touch).move(0, fingerFrom + QPoint(step * 20, 4));
  QTest::touchEvent(&editor, touch).release(0, fingerFrom + QPoint(120, 4));
  application.processEvents();
  if (editor.annotationCountForTest() != 5) {
    error = QStringLiteral("A finger outside pen mode no longer draws (%1 "
                           "layers)")
                .arg(editor.annotationCountForTest());
    return false;
  }

  // Pen mode: fingers pinch-zoom and never draw.
  editor.setPenModeForTest(true);
  const QPoint center = editor.editImageRectForTest().center().toPoint();
  const auto pinch = [&](int from, int to) {
    QTest::touchEvent(&editor, touch)
        .press(0, center - QPoint(from, 0))
        .press(1, center + QPoint(from, 0));
    for (int step = 1; step <= 5; ++step) {
      const int spread = from + (to - from) * step / 5;
      QTest::touchEvent(&editor, touch)
          .move(0, center - QPoint(spread, 0))
          .move(1, center + QPoint(spread, 0));
    }
    QTest::touchEvent(&editor, touch)
        .release(0, center - QPoint(to, 0))
        .release(1, center + QPoint(to, 0));
    application.processEvents();
  };
  pinch(50, 150);
  if (editor.viewZoomForTest() < 2.0 || editor.annotationCountForTest() != 5) {
    error = QStringLiteral("A pinch in pen mode zoomed to %1 with %2 layers")
                .arg(editor.viewZoomForTest())
                .arg(editor.annotationCountForTest());
    return false;
  }
  // With the pen hovering, a hand on the glass is a palm.
  const qreal zoomed = editor.viewZoomForTest();
  send(editor, QEvent::MouseMove, origin + QPointF(20, 20), pen);
  pinch(150, 50);
  if (!qFuzzyCompare(editor.viewZoomForTest(), zoomed)) {
    error = QStringLiteral("A palm next to the pen changed the zoom");
    return false;
  }
  // A two-finger tap undoes.
  QTest::qWait(static_cast<int>(PalmGuard::graceMs) + 50);
  QTest::touchEvent(&editor, touch)
      .press(0, center - QPoint(40, 0))
      .press(1, center + QPoint(40, 0));
  QTest::touchEvent(&editor, touch)
      .release(0, center - QPoint(40, 0))
      .release(1, center + QPoint(40, 0));
  application.processEvents();
  if (editor.annotationCountForTest() != 4) {
    error = QStringLiteral("A two-finger tap did not undo (%1 layers)")
                .arg(editor.annotationCountForTest());
    return false;
  }

  // Writing a T: the stem starts on the bar and must draw, not drag the bar.
  editor.resetViewForTest();
  application.processEvents();
  const QPointF top = editor.editImageRectForTest().topLeft();
  draw(editor, {top + QPointF(400, 60), top + QPointF(450, 60),
                top + QPointF(500, 60)},
       pen);
  const int afterBar = editor.annotationCountForTest();
  const Annotation bar = last();
  draw(editor, {top + QPointF(450, 60), top + QPointF(450, 110),
                top + QPointF(450, 160)},
       pen);
  if (editor.annotationCountForTest() != afterBar + 1 ||
      editor.currentAnnotationsForTest().at(afterBar - 1).start != bar.start) {
    error = QStringLiteral("In pen mode a stroke starting on a layer grabbed "
                           "it instead of drawing");
    return false;
  }
  // Holding the side button, the pen moves that layer; let go, it draws.
  editor.setPenBarrelForTest(true);
  draw(editor, {top + QPointF(420, 60), top + QPointF(420, 90),
                top + QPointF(420, 120)},
       pen);
  editor.setPenBarrelForTest(false);
  const QVector<Annotation> &layers = editor.currentAnnotationsForTest();
  const bool barMoved = std::any_of(
      layers.cbegin(), layers.cend(), [&](const Annotation &annotation) {
        return annotation.kind == bar.kind &&
               near(annotation.start, bar.start + QPointF(0, 60 / editor.editScaleForTest()), 2.0);
      });
  if (editor.annotationCountForTest() != afterBar + 1 || !barMoved ||
      editor.armedToolForTest() != CaptureEditor::Tool::Freehand) {
    error = QStringLiteral("The side button did not move the layer and hand "
                           "the pen back (%1 layers, tool %2)")
                .arg(editor.annotationCountForTest())
                .arg(static_cast<int>(editor.armedToolForTest()));
    return false;
  }

  // The eraser end crossing a stroke removes it, as one undoable step.
  const int beforeErase = editor.annotationCountForTest();
  draw(editor, {top + QPointF(300, 300), top + QPointF(350, 300),
                top + QPointF(400, 300)},
       pen);
  draw(editor, {top + QPointF(350, 260), top + QPointF(350, 340)},
       testEraser());
  if (editor.annotationCountForTest() != beforeErase) {
    error = QStringLiteral("The eraser did not remove the stroke it crossed "
                           "(%1 layers, wanted %2)")
                .arg(editor.annotationCountForTest())
                .arg(beforeErase);
    return false;
  }
  QTest::keyClick(&editor, Qt::Key_Z, Qt::ControlModifier);
  if (editor.annotationCountForTest() != beforeErase + 1) {
    error = QStringLiteral("Undo did not bring an erased stroke back");
    return false;
  }
  return true;
}
