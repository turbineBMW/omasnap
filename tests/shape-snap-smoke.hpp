#pragma once

#include <QString>

class QApplication;

/** Hold-to-straighten recognition, and the editor's pen mode around it. */
bool runShapeSnapRules(QString &error);
bool runShapeSnapSmoke(QApplication &application, QString &error);
