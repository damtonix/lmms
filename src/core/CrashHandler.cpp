/*
 * CrashHandler.cpp - write a crash log (stack with module offsets) and a session log on Windows
 *
 * Custom (PtH-LMMS): helps tracking down crashes of the Windows build.
 *
 * On a crash (access violation etc., uncaught C++ exception, abort, pure virtual call) a file
 * "crash-<date>_<time>.txt" is written to <LMMS user folder>/logs. It contains the exception
 * and the call stack as "module+offset", which can be resolved to source lines with
 * addr2line, because the build is RelWithDebInfo (DWARF symbols in lmms.exe and the plugin DLLs).
 * Additionally all Qt messages (qDebug/qWarning/...) of the running session are written to
 * logs/lmms-session.log; on a crash that file is copied next to the crash log.
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "CrashHandler.h"

#include "lmmsconfig.h"

#ifdef LMMS_BUILD_WIN32

#include <windows.h>

#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <mutex>
#include <string>
#include <vector>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QString>
#include <QtGlobal>

namespace lmms::CrashHandler
{

namespace
{

// everything the crash path needs is prepared up front: no allocations while crashing
wchar_t s_logDir[MAX_PATH * 2] = L"";
wchar_t s_sessionLog[MAX_PATH * 2] = L"";
char s_version[128] = "?";
DWORD s_mainThreadId = 0;
volatile LONG s_crashing = 0;
char s_buf[2048];
char s_reasonBuf[1024];

std::mutex s_logMutex;
FILE* s_logFile = nullptr;
std::vector<QByteArray> s_pending; // messages before the log directory is known


void writeRaw(HANDLE f, const char* text)
{
	DWORD written = 0;
	WriteFile(f, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
}


void writeFmt(HANDLE f, const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	std::vsnprintf(s_buf, sizeof(s_buf), fmt, args);
	va_end(args);
	writeRaw(f, s_buf);
}


bool isReadable(const void* addr, size_t size)
{
	MEMORY_BASIC_INFORMATION mbi;
	if (VirtualQuery(addr, &mbi, sizeof(mbi)) == 0) { return false; }
	if (mbi.State != MEM_COMMIT) { return false; }
	if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) { return false; }
	const auto end = static_cast<const char*>(mbi.BaseAddress) + mbi.RegionSize;
	return static_cast<const char*>(addr) + size <= end;
}


//! "lmms.exe+0x1234" for an address
void describeAddress(DWORD64 addr, char* out, size_t outSize)
{
	HMODULE mod = nullptr;
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(addr)), &mod) && mod)
	{
		wchar_t path[MAX_PATH] = L"";
		GetModuleFileNameW(mod, path, MAX_PATH);
		const wchar_t* name = path;
		for (const wchar_t* p = path; *p; ++p)
		{
			if (*p == L'\\' || *p == L'/') { name = p + 1; }
		}
		char name8[MAX_PATH * 3] = "";
		WideCharToMultiByte(CP_UTF8, 0, name, -1, name8, sizeof(name8), nullptr, nullptr);
		std::snprintf(out, outSize, "%s+0x%llx", name8,
			static_cast<unsigned long long>(addr - reinterpret_cast<uintptr_t>(mod)));
	}
	else
	{
		std::snprintf(out, outSize, "?");
	}
}


void writeStack(HANDLE f, const CONTEXT* start)
{
	writeRaw(f, "\r\nCall stack (module+offset):\r\n");
	char where[MAX_PATH * 3 + 32];
#if defined(_M_X64) || defined(__x86_64__)
	CONTEXT ctx = *start;
	for (int i = 0; i < 64; ++i)
	{
		const DWORD64 pc = ctx.Rip;
		if (pc == 0) { break; }
		describeAddress(pc, where, sizeof(where));
		writeFmt(f, "  #%02d  %-48s (0x%016llx)\r\n", i, where, static_cast<unsigned long long>(pc));

		DWORD64 imageBase = 0;
		PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &imageBase, nullptr);
		if (fn)
		{
			PVOID handlerData = nullptr;
			DWORD64 establisherFrame = 0;
			RtlVirtualUnwind(0 /* UNW_FLAG_NHANDLER */, imageBase, pc, fn, &ctx, &handlerData, &establisherFrame, nullptr);
		}
		else
		{
			// leaf function or a call through a bad pointer: the return address is on top of the stack
			const auto sp = reinterpret_cast<const DWORD64*>(ctx.Rsp);
			if (!isReadable(sp, sizeof(DWORD64))) { break; }
			ctx.Rip = *sp;
			ctx.Rsp += sizeof(DWORD64);
		}
	}
#else
	describeAddress(static_cast<DWORD64>(start->Eip), where, sizeof(where));
	writeFmt(f, "  #00  %s\r\n", where);
#endif
}


const char* exceptionName(DWORD code)
{
	switch (code)
	{
	case EXCEPTION_ACCESS_VIOLATION: return "ACCESS_VIOLATION";
	case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "ARRAY_BOUNDS_EXCEEDED";
	case EXCEPTION_DATATYPE_MISALIGNMENT: return "DATATYPE_MISALIGNMENT";
	case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "FLT_DIVIDE_BY_ZERO";
	case EXCEPTION_FLT_INVALID_OPERATION: return "FLT_INVALID_OPERATION";
	case EXCEPTION_ILLEGAL_INSTRUCTION: return "ILLEGAL_INSTRUCTION";
	case EXCEPTION_IN_PAGE_ERROR: return "IN_PAGE_ERROR";
	case EXCEPTION_INT_DIVIDE_BY_ZERO: return "INT_DIVIDE_BY_ZERO";
	case EXCEPTION_PRIV_INSTRUCTION: return "PRIV_INSTRUCTION";
	case EXCEPTION_STACK_OVERFLOW: return "STACK_OVERFLOW";
	case 0xC0000409: return "STACK_BUFFER_OVERRUN / fail fast";
	case 0xC0000374: return "HEAP_CORRUPTION";
	default: return "unknown";
	}
}


//! Write crash-<time>.txt (+ copy of the session log), tell the user where it is
void writeCrashLog(const char* reason, const EXCEPTION_RECORD* record, const CONTEXT* ctx)
{
	if (InterlockedExchange(&s_crashing, 1) != 0) { return; } // crash while handling a crash

	wchar_t dir[MAX_PATH * 2];
	if (s_logDir[0]) { wcscpy(dir, s_logDir); }
	else
	{
		// crashed before the config was loaded: use %TEMP%
		GetTempPathW(MAX_PATH, dir);
		wcscat(dir, L"lmms-logs\\");
	}
	CreateDirectoryW(dir, nullptr);

	SYSTEMTIME t;
	GetLocalTime(&t);
	wchar_t stamp[64];
	swprintf(stamp, 64, L"%04u-%02u-%02u_%02u-%02u-%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
		t.wSecond);
	wchar_t file[MAX_PATH * 3];
	swprintf(file, MAX_PATH * 3, L"%lscrash-%ls.txt", dir, stamp);

	const HANDLE f = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f != INVALID_HANDLE_VALUE)
	{
		writeFmt(f, "PtH-LMMS crash log\r\nVersion: %s\r\nTime: %04u-%02u-%02u %02u:%02u:%02u\r\n", s_version,
			t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
		const DWORD tid = GetCurrentThreadId();
		writeFmt(f, "Thread: %lu%s\r\n", tid, tid == s_mainThreadId ? " (main/GUI thread)" : " (other thread)");
		writeFmt(f, "Reason: %s\r\n", reason);

		if (record)
		{
			char where[MAX_PATH * 3 + 32];
			describeAddress(reinterpret_cast<uintptr_t>(record->ExceptionAddress), where, sizeof(where));
			writeFmt(f, "Exception: 0x%08lx %s at %s\r\n", record->ExceptionCode,
				exceptionName(record->ExceptionCode), where);
			if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2)
			{
				const auto kind = record->ExceptionInformation[0];
				writeFmt(f, "Access violation: %s address 0x%016llx\r\n",
					kind == 0 ? "reading" : kind == 1 ? "writing" : "executing",
					static_cast<unsigned long long>(record->ExceptionInformation[1]));
			}
		}
		if (ctx) { writeStack(f, ctx); }

		CloseHandle(f);
	}

	// the session log of this run: fflush'ed after every line, copy it as it is
	if (s_sessionLog[0])
	{
		wchar_t copy[MAX_PATH * 3];
		swprintf(copy, MAX_PATH * 3, L"%lscrash-%ls-session.log", dir, stamp);
		CopyFileW(s_sessionLog, copy, FALSE);
	}

	wchar_t msg[MAX_PATH * 4];
	swprintf(msg, MAX_PATH * 4,
		L"PtH-LMMS ist abgestürzt.\n\nEin Absturz-Log wurde gespeichert:\n%ls\n\n"
		L"Schick die Datei (und die -session.log daneben) zum Auswerten.", file);
	MessageBoxW(nullptr, msg, L"PtH-LMMS Absturz", MB_OK | MB_ICONERROR | MB_SYSTEMMODAL | MB_SETFOREGROUND);
}


LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS* info)
{
	writeCrashLog("unhandled exception", info->ExceptionRecord, info->ContextRecord);
	return EXCEPTION_EXECUTE_HANDLER; // terminate without the Windows error dialog
}


void crashHere(const char* reason)
{
	CONTEXT ctx;
	RtlCaptureContext(&ctx);
	writeCrashLog(reason, nullptr, &ctx);
	TerminateProcess(GetCurrentProcess(), 3);
}


void terminateHandler()
{
	const char* what = "std::terminate (uncaught C++ exception or pure virtual call)";
	if (auto e = std::current_exception())
	{
		try { std::rethrow_exception(e); }
		catch (const std::exception& ex)
		{
			std::snprintf(s_reasonBuf, sizeof(s_reasonBuf), "uncaught C++ exception: %s", ex.what());
			what = s_reasonBuf;
		}
		catch (...) { what = "uncaught C++ exception (unknown type)"; }
	}
	crashHere(what);
}


void abortHandler(int)
{
	crashHere("abort() (e.g. qFatal or failed assertion, see session log)");
}


void writeLine(const QByteArray& line)
{
	if (s_logFile)
	{
		std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), s_logFile);
		std::fflush(s_logFile);
	}
	else if (s_pending.size() < 2000)
	{
		s_pending.push_back(line);
	}
}


void messageHandler(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
	const QByteArray local = msg.toLocal8Bit();
	std::fprintf(stderr, "%s\n", local.constData());

	const char* level = "D";
	switch (type)
	{
	case QtDebugMsg: level = "D"; break;
	case QtInfoMsg: level = "I"; break;
	case QtWarningMsg: level = "W"; break;
	case QtCriticalMsg: level = "C"; break;
	case QtFatalMsg: level = "F"; break;
	}
	const QByteArray line = QTime::currentTime().toString("HH:mm:ss.zzz").toLatin1() + " [" + level + "] "
		+ msg.toUtf8() + "\r\n";

	const std::lock_guard<std::mutex> lock(s_logMutex);
	writeLine(line);
}

} // namespace


void install(const char* version)
{
	std::snprintf(s_version, sizeof(s_version), "%s", version);
	s_mainThreadId = GetCurrentThreadId();

	SetUnhandledExceptionFilter(unhandledExceptionFilter);
	std::set_terminate(terminateHandler);
	std::signal(SIGABRT, abortHandler);

	// keep enough stack to write the log after a stack overflow (main thread)
	using GuaranteeFn = BOOL(WINAPI*)(PULONG);
	if (const auto fn = reinterpret_cast<GuaranteeFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadStackGuarantee"))))
	{
		ULONG guarantee = 64 * 1024;
		fn(&guarantee);
	}

	qInstallMessageHandler(messageHandler);
}


void setLogDirectory(const QString& dir)
{
	QDir().mkpath(dir);
	const QString native = QDir::toNativeSeparators(QDir(dir).absolutePath()) + "\\";
	const std::wstring wdir = native.toStdWString();
	if (wdir.size() + 32 >= MAX_PATH * 2) { return; }
	wcscpy(s_logDir, wdir.c_str());

	const QString session = native + "lmms-session.log";
	const QString previous = native + "lmms-session-prev.log";
	const std::wstring wsession = session.toStdWString();
	MoveFileExW(wsession.c_str(), previous.toStdWString().c_str(), MOVEFILE_REPLACE_EXISTING);

	{
		const std::lock_guard<std::mutex> lock(s_logMutex);
		if (s_logFile) { return; }
		s_logFile = _wfopen(wsession.c_str(), L"wb");
		if (!s_logFile) { return; }
		wcscpy(s_sessionLog, wsession.c_str());

		const QByteArray header = "PtH-LMMS " + QByteArray(s_version) + " session started "
			+ QDateTime::currentDateTime().toString(Qt::ISODate).toLatin1() + "\r\n";
		writeLine(header);
		for (const auto& line : s_pending) { writeLine(line); }
		s_pending.clear();
		s_pending.shrink_to_fit();
	}

	// test hook: LMMS_TEST_CRASH=1 crashes right after start-up to check the crash log
	if (qEnvironmentVariableIntValue("LMMS_TEST_CRASH") == 1)
	{
		qWarning("LMMS_TEST_CRASH set, crashing on purpose");
		volatile int* p = nullptr;
		*p = 42;
	}
}

} // namespace lmms::CrashHandler

#else // not Windows

namespace lmms::CrashHandler
{

void install(const char*) {}
void setLogDirectory(const QString&) {}

} // namespace lmms::CrashHandler

#endif
