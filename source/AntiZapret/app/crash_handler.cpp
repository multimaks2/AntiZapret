#include "app/crash_handler.h"

#include "app/app_log.h"
#include "zapret/zapret_paths.h"

#include <Windows.h>
#include <DbgHelp.h>
#include <shellapi.h>

#include <crtdbg.h>
#include <csignal>
#include <cstdlib>
#include <exception>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

namespace
{
	constexpr const wchar_t* kIssuesUrl = L"https://github.com/multimaks2/AntiZapret/issues";
	std::atomic<bool> g_handlingCrash{ false };

	struct CrashArtifacts
	{
		std::wstring dumpPath;
		std::wstring logPath;
	};

	std::wstring MakeTimestamp()
	{
		const std::time_t t = std::time(nullptr);
		std::tm tm {};
		localtime_s(&tm, &t);
		wchar_t buf[64] = {};
		wcsftime(buf, _countof(buf), L"%Y%m%d-%H%M%S", &tm);
		return buf;
	}

	std::wstring BuildDumpDir()
	{
		std::filesystem::path dir = std::filesystem::path(ZapretPaths::GetAppDirectory()) / L"Dump";
		std::error_code ec;
		std::filesystem::create_directories(dir, ec);
		return dir.wstring();
	}

	std::string WideToUtf8(const std::wstring& value)
	{
		if (value.empty())
			return {};
		const int len = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
		if (len <= 1)
			return {};
		std::string out(static_cast<size_t>(len - 1), '\0');
		WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, out.data(), len, nullptr, nullptr);
		return out;
	}

	void WriteMiniDump(const std::wstring& dumpPath, EXCEPTION_POINTERS* exceptionPointers)
	{
		HANDLE file = CreateFileW(
			dumpPath.c_str(),
			GENERIC_WRITE,
			FILE_SHARE_READ,
			nullptr,
			CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL,
			nullptr);
		if (file == INVALID_HANDLE_VALUE)
			return;

		MINIDUMP_EXCEPTION_INFORMATION mei {};
		mei.ThreadId = GetCurrentThreadId();
		mei.ExceptionPointers = exceptionPointers;
		mei.ClientPointers = FALSE;

		const MINIDUMP_TYPE dumpType = static_cast<MINIDUMP_TYPE>(
			MiniDumpWithIndirectlyReferencedMemory
			| MiniDumpScanMemory
			| MiniDumpWithThreadInfo
			| MiniDumpWithUnloadedModules);

		MiniDumpWriteDump(
			GetCurrentProcess(),
			GetCurrentProcessId(),
			file,
			dumpType,
			exceptionPointers ? &mei : nullptr,
			nullptr,
			nullptr);

		CloseHandle(file);
	}

	void WriteLogSnapshot(
		const std::wstring& logPath,
		const wchar_t* reportKind,
		const wchar_t* reportDetail,
		EXCEPTION_POINTERS* exceptionPointers)
	{
		std::ofstream out(logPath, std::ios::binary | std::ios::trunc);
		if (!out)
			return;

		out << "AntiZapret crash log\r\n";
		out << "Dump/log time (local): " << WideToUtf8(MakeTimestamp()) << "\r\n";
		if (reportKind && reportKind[0])
			out << "Report: " << WideToUtf8(reportKind) << "\r\n";
		if (reportDetail && reportDetail[0])
			out << "Message:\r\n" << WideToUtf8(reportDetail) << "\r\n";
		if (exceptionPointers && exceptionPointers->ExceptionRecord)
		{
			char buf[128] = {};
			std::snprintf(
				buf,
				sizeof(buf),
				"ExceptionCode: 0x%08lX\r\nExceptionAddress: %p\r\n",
				static_cast<unsigned long>(exceptionPointers->ExceptionRecord->ExceptionCode),
				exceptionPointers->ExceptionRecord->ExceptionAddress);
			out << buf;
		}
		out << "Issues: https://github.com/multimaks2/AntiZapret/issues\r\n";
		out << "\r\n=== AppLog (best effort) ===\r\n";

		// AppLog uses a mutex; snapshot in a worker to avoid deadlocking the crash thread.
		std::vector<LogEntry> entries;
		std::atomic<bool> done{ false };
		std::thread worker([&]() {
			try
			{
				std::uint64_t rev = 0;
				AppLog::Instance().SnapshotIfChanged(LogFilter::All, rev, entries);
			}
			catch (...)
			{
			}
			done.store(true, std::memory_order_release);
		});

		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while (!done.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(20));

		if (done.load(std::memory_order_acquire))
		{
			if (worker.joinable())
				worker.join();
			for (const auto& e : entries)
			{
				const char* source = "App";
				switch (e.source)
				{
				case LogSource::Zapret: source = "Zapret"; break;
				case LogSource::Telegram: source = "Telegram"; break;
				case LogSource::VpnRouting: source = "VPN"; break;
				default: break;
				}
				out << "[" << source << "] ";
				if (!e.action.empty())
					out << e.action;
				if (!e.result.empty())
					out << " : " << e.result;
				if (e.action.empty() && e.result.empty())
					out << e.text;
				out << "\r\n";
			}
		}
		else
		{
			// Do not join a stuck worker during crash handling.
			worker.detach();
			out << "(не удалось безопасно снять snapshot лога: таймаут/возможный дедлок)\r\n";
		}
	}

	CrashArtifacts WriteCrashArtifacts(
		const wchar_t* reportKind,
		const wchar_t* reportDetail,
		EXCEPTION_POINTERS* exceptionPointers)
	{
		const std::wstring dumpDir = BuildDumpDir();
		const std::wstring stamp = MakeTimestamp();
		CrashArtifacts files;
		files.dumpPath = (std::filesystem::path(dumpDir) / (stamp + L"-crash.dmp")).wstring();
		files.logPath = (std::filesystem::path(dumpDir) / (stamp + L"-crash.log")).wstring();

		WriteMiniDump(files.dumpPath, exceptionPointers);
		WriteLogSnapshot(files.logPath, reportKind, reportDetail, exceptionPointers);
		return files;
	}

	[[noreturn]] void TerminateAfterRuntimeError(const wchar_t* reportKind, const wchar_t* reportDetail)
	{
		if (!g_handlingCrash.exchange(true))
			WriteCrashArtifacts(reportKind, reportDetail, nullptr);

		// Never fall back to the CRT assertion/abort dialog here: the dump is already on disk.
		TerminateProcess(GetCurrentProcess(), 3);
		for (;;)
			Sleep(INFINITE);
	}

	int __cdecl CrtReportHook(int reportType, wchar_t* message, int* returnValue)
	{
		if (reportType != _CRT_ASSERT && reportType != _CRT_ERROR)
			return FALSE; // warnings/other reports keep default behavior

		const wchar_t* kind = reportType == _CRT_ASSERT ? L"CRT assertion" : L"CRT error";
		TerminateAfterRuntimeError(kind, message ? message : L"");
	}

	void __cdecl InvalidParameterHandler(
		const wchar_t* expression,
		const wchar_t* function,
		const wchar_t* file,
		unsigned int line,
		uintptr_t)
	{
		std::wstring detail;
		if (expression && expression[0])
			detail += std::wstring(L"Expression: ") + expression + L"\r\n";
		if (function && function[0])
			detail += std::wstring(L"Function: ") + function + L"\r\n";
		if (file && file[0])
			detail += std::wstring(L"File: ") + file + L"\r\n";
		if (line != 0)
		{
			wchar_t lineBuf[32] = {};
			swprintf_s(lineBuf, L"%u", line);
			detail += std::wstring(L"Line: ") + lineBuf + L"\r\n";
		}
		TerminateAfterRuntimeError(L"CRT invalid parameter", detail.c_str());
	}

	void __cdecl PureCallHandler()
	{
		TerminateAfterRuntimeError(L"Pure virtual call", L"Вызов чисто виртуальной функции.");
	}

	void AbortSignalHandler(int)
	{
		TerminateAfterRuntimeError(L"Abort", L"Процесс прерван (abort / SIGABRT).");
	}

	void TerminateHandler()
	{
		TerminateAfterRuntimeError(L"std::terminate", L"Необработанное исключение C++ / завершение процесса.");
	}

	LONG WINAPI UnhandledExceptionHandler(EXCEPTION_POINTERS* exceptionPointers)
	{
		bool expected = false;
		if (!g_handlingCrash.compare_exchange_strong(expected, true))
			return EXCEPTION_EXECUTE_HANDLER;

		const CrashArtifacts files = WriteCrashArtifacts(L"Unhandled exception", L"", exceptionPointers);

		std::wstring msg;
		msg += L"AntiZapret аварийно завершился.\n\n";
		msg += L"Дамп:\n" + files.dumpPath + L"\n\n";
		msg += L"Лог:\n" + files.logPath + L"\n\n";
		msg += L"Открыть страницу issues для отчёта?\n";
		msg += kIssuesUrl;

		const int answer = MessageBoxW(
			nullptr,
			msg.c_str(),
			L"AntiZapret - Crash",
			MB_ICONERROR | MB_YESNO | MB_TASKMODAL | MB_SETFOREGROUND);
		if (answer == IDYES)
		{
			ShellExecuteW(nullptr, L"open", kIssuesUrl, nullptr, nullptr, SW_SHOWNORMAL);
		}

		return EXCEPTION_EXECUTE_HANDLER;
	}
}

void CrashHandler::Install()
{
	SetUnhandledExceptionFilter(UnhandledExceptionHandler);

	// Runtime-library errors (CRT assertions, invalid parameters, pure virtual calls,
	// abort/terminate) are redirected to the same Dump/<timestamp>-crash.* artifacts
	// instead of showing the "Microsoft Visual C++ Runtime Library" dialog.
	_CrtSetReportHookW2(_CRT_RPTHOOK_INSTALL, CrtReportHook);
	_set_invalid_parameter_handler(InvalidParameterHandler);
	_set_purecall_handler(PureCallHandler);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	std::signal(SIGABRT, AbortSignalHandler);
	std::set_terminate(TerminateHandler);
}
