#include "app/application.h"
#include "app/crash_handler.h"

#include <Windows.h>

int APIENTRY wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int)
{
	CrashHandler::Install();
	return RunApplication();
}
