#pragma once

// Starting the installer (Task 3.5 finding). QProcess::startDetached passes bInheritHandles=TRUE to CreateProcess
// (Qt 6.11 qprocess_win.cpp), so Setup inherited every inheritable handle of the app, including obs-websocket's
// asio sockets (WSASocketW without WSA_FLAG_NO_HANDLE_INHERIT). The app's exit then waited for those sockets to
// close, which needs Setup to exit, while Setup waited up to 60 s for the app to exit (Task 2.15): every updater
// install stopped. startDetachedNoInherit starts a program detached with no handles inherited.

#include <QString>
#include <QStringList>

namespace cf {

// Starts `program` with `args` in `workingDir`, detached, inheriting no handles. On success *pid is the new
// process id. Returns false (and *pid = -1) when the process could not be started.
bool startDetachedNoInherit(const QString &program, const QStringList &args, const QString &workingDir, qint64 *pid);

} // namespace cf
