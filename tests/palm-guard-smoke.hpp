#pragma once

#include <QString>

class QApplication;

/** Palm rejection rules and their effect on an editor stroke. */
bool runPalmGuardSmoke(QApplication &application, QString &error);
