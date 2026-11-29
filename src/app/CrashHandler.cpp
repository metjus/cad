#include "app/CrashHandler.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QUrl>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#endif

namespace hcad::app {

#ifdef _WIN32
namespace {
wchar_t g_dumpDir[MAX_PATH] = {0};

LONG WINAPI writeDump(EXCEPTION_POINTERS* info) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  wchar_t path[MAX_PATH + 64];
  swprintf(path, sizeof path / sizeof path[0], L"%ls\\crash-%04d%02d%02d-%02d%02d%02d.dmp", g_dumpDir, t.wYear, t.wMonth, t.wDay,
           t.wHour, t.wMinute, t.wSecond);
  HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION mei{GetCurrentThreadId(), info, FALSE};
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory), &mei, nullptr, nullptr);
    CloseHandle(f);
  }
  return EXCEPTION_CONTINUE_SEARCH; // let Windows end the process as usual
}
} // namespace
#endif

void installCrashHandler(const QString& dir) {
  QDir().mkpath(dir);
#ifdef _WIN32
  const std::wstring w = QDir::toNativeSeparators(dir).toStdWString();
  wcsncpy_s(g_dumpDir, w.c_str(), _TRUNCATE);
  SetUnhandledExceptionFilter(writeDump);
#endif
}

QStringList newCrashReports(const QString& dir) {
  QSettings s;
  const QDateTime seen = s.value("crash/lastSeen").toDateTime();
  QStringList out;
  QDateTime newest = seen;
  for (const QFileInfo& fi : QDir(dir).entryInfoList({"*.dmp"}, QDir::Files, QDir::Time)) {
    if (seen.isValid() && fi.lastModified() <= seen) continue;
    out << fi.absoluteFilePath();
    if (!newest.isValid() || fi.lastModified() > newest) newest = fi.lastModified();
  }
  if (newest.isValid()) s.setValue("crash/lastSeen", newest);
  return out;
}

void reportPreviousCrashes(QWidget* parent, const QString& dir) {
  const QStringList reports = newCrashReports(dir);
  if (reports.isEmpty()) return;
  QMessageBox box(QMessageBox::Warning, "HybridCAD closed unexpectedly",
                  "HybridCAD crashed the last time it ran. Sorry about that.\n\n"
                  "A crash report was saved. Sending it together with a short description of what you were doing helps fix the problem. "
                  "Your work is offered for recovery if an automatic backup exists.",
                  QMessageBox::Close, parent);
  auto* open = box.addButton("Open Crash Reports Folder", QMessageBox::ActionRole);
  box.exec();
  if (box.clickedButton() == open) QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

} // namespace hcad::app
