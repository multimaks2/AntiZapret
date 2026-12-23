#pragma once

namespace CrashHandler
{
	// Installs a process-wide crash handler that writes a minidump + log to Dump/
	// and shows a message box with a link to the issue tracker.
	void Install();
}
