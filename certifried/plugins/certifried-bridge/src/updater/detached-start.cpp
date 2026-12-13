#include "updater/detached-start.hpp"

#include <QProcess>

namespace cf {

bool startDetachedNoInherit(const QString &program, const QStringList &args, const QString &workingDir, qint64 *pid)
{
	QProcess process;
	process.setProgram(program);
	process.setArguments(args);
	process.setWorkingDirectory(workingDir);
	// The static QProcess::startDetached passes bInheritHandles=TRUE (see the header). No standard handles are
	// redirected here, so the child needs none of ours.
	process.setCreateProcessArgumentsModifier(
		[](QProcess::CreateProcessArguments *a) { a->inheritHandles = false; });
	qint64 p = -1;
	const bool ok = process.startDetached(&p);
	if (pid) {
		*pid = ok ? p : -1;
	}
	return ok;
}

} // namespace cf
