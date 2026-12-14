#include "updater/detached-start.hpp"

#include <QProcess>

#include <windows.h>

namespace cf {

void applyNoInherit(QProcess::CreateProcessArguments *a)
{
	if (!a) {
		return;
	}
	a->inheritHandles = false;
	if (a->startupInfo) {
		a->startupInfo->dwFlags &= ~static_cast<DWORD>(STARTF_USESTDHANDLES);
		a->startupInfo->hStdInput = nullptr;
		a->startupInfo->hStdOutput = nullptr;
		a->startupInfo->hStdError = nullptr;
	}
}

bool startDetachedNoInherit(const QString &program, const QStringList &args, const QString &workingDir, qint64 *pid)
{
	QProcess process;
	process.setProgram(program);
	process.setArguments(args);
	process.setWorkingDirectory(workingDir);
	// The static QProcess::startDetached passes bInheritHandles=TRUE (see the header). No standard handles are
	// redirected here, so the child needs none of ours.
	process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { applyNoInherit(a); });
	qint64 p = -1;
	const bool ok = process.startDetached(&p);
	if (pid) {
		*pid = ok ? p : -1;
	}
	return ok;
}

} // namespace cf
