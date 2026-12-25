#include "CrashReporter.h"
#include "Logger.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <DbgHelp.h>
#include <cstdio>

namespace
{
    DWORD writeDump(const char* path, EXCEPTION_POINTERS* exception)
    {
        HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return GetLastError();

        MINIDUMP_EXCEPTION_INFORMATION info = { GetCurrentThreadId(), exception, FALSE };
        BOOL saved = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
            MiniDumpNormal, &info, nullptr, nullptr);
        DWORD error = saved ? ERROR_SUCCESS : GetLastError();
        CloseHandle(file);
        return error;
    }

    LONG WINAPI handleException(EXCEPTION_POINTERS* exception)
    {
        // Avoid the logger here. The faulting thread may already hold its mutex.
        static LONG reporting = 0;
        if (InterlockedExchange(&reporting, 1)) return EXCEPTION_CONTINUE_SEARCH;

        SYSTEMTIME time;
        GetSystemTime(&time);
        char timestamp[32];
        sprintf_s(timestamp, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
            time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);

        CreateDirectoryA("CrashReports", nullptr);
        char reportId[64];
        char directory[MAX_PATH];
        sprintf_s(reportId, "%04u%02u%02u-%02u%02u%02u-%03u-%lu",
            time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
            time.wMilliseconds, GetCurrentProcessId());
        sprintf_s(directory, "CrashReports\\%s", reportId);
        if (!CreateDirectoryA(directory, nullptr)) return EXCEPTION_CONTINUE_SEARCH;

        char path[MAX_PATH];
        sprintf_s(path, "%s\\crash.dmp", directory);
        // Demo hook for the integration test: ENGINE_NO_DUMP disables dump saving
        // so the test can show a failing run (report and log are still written).
        char dumpDisabled[8] = "";
        GetEnvironmentVariableA("ENGINE_NO_DUMP", dumpDisabled, sizeof(dumpDisabled));
        DWORD dumpError = dumpDisabled[0] ? ERROR_ACCESS_DENIED : writeDump(path, exception);
        sprintf_s(path, "%s\\engine.log", directory);
        DWORD logError = CopyFileA("engine.log", path, TRUE) ? ERROR_SUCCESS : GetLastError();

        sprintf_s(path, "%s\\report.txt", directory);
        HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            char text[512];
            int size = sprintf_s(text,
                "reportId=%s\r\ntimeUtc=%s\r\nbuildId=%s\r\nsha=%s\r\n"
                "exception=0x%08lX\r\nthreadId=%lu\r\ndumpError=%lu\r\nlogError=%lu\r\n",
                reportId, timestamp, ENGINE_BUILD_ID, ENGINE_COMMIT_SHA,
                exception->ExceptionRecord->ExceptionCode, GetCurrentThreadId(), dumpError, logError);
            DWORD written;
            WriteFile(file, text, size, &written, nullptr);
            CloseHandle(file);
        }
        return EXCEPTION_EXECUTE_HANDLER;
    }
}

void CrashReporter::initialize()
{
    SetUnhandledExceptionFilter(handleException);
    LOG_INFO("buildId=" ENGINE_BUILD_ID " sha=" ENGINE_COMMIT_SHA);
}

__declspec(noinline) void CrashReporter::divideByZero()
{
    LOG_INFO("Crash test: Integer divide by zero");
    volatile int divisor = 0;
    volatile int result = 42 / divisor;
}

__declspec(noinline) void CrashReporter::accessViolation()
{
    LOG_INFO("Crash test: Access violation");
    volatile int* volatile address = nullptr;
    *address = 42;
}

__declspec(noinline) void CrashReporter::assertionFailure()
{
    LOG_INFO("Crash test: Assertion failure");
    // Standard assert is disabled in RelWithDebInfo.
    RaiseException(STATUS_ASSERTION_FAILURE, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}
