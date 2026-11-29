#pragma once
#include <QString>
#include <QStringList>

class QWidget;

namespace hcad::app {

// Writes a minidump (Windows) into `dir` when the process crashes. The
// autosave timer protects the user's work; the dump helps fix the bug.
// No-op on other platforms.
void installCrashHandler(const QString& dir);

// Crash reports written since the last call (remembered in settings).
QStringList newCrashReports(const QString& dir);

// Tells the user once about reports from a previous crash.
void reportPreviousCrashes(QWidget* parent, const QString& dir);

} // namespace hcad::app
