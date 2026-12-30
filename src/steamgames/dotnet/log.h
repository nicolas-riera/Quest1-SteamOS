/* What these programs did, a line each in the file that Q1CLR_LOG names, with the seconds since the process began. Without it, nothing. 1 MB at most. */
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdarg.h>

static void say(const char *format, ...)
{
	static WCHAR path[MAX_PATH];
	static int looked;
	char text[1024];
	ULARGE_INTEGER now, start;
	FILETIME f[4];
	LARGE_INTEGER size;
	DWORD n, ms;
	va_list a;
	HANDLE h;

	if (!looked) {
		if (GetEnvironmentVariableW(L"Q1CLR_LOG", path, MAX_PATH) >= MAX_PATH)
			path[0] = 0;
		looked = 1;
	}
	if (!path[0] || (h = CreateFileW(path, FILE_APPEND_DATA, 7, NULL, OPEN_ALWAYS, 0, NULL)) == INVALID_HANDLE_VALUE)
		return;
	GetProcessTimes(GetCurrentProcess(), &f[0], &f[1], &f[2], &f[3]);
	GetSystemTimeAsFileTime(&f[1]);
	start.LowPart = f[0].dwLowDateTime, start.HighPart = f[0].dwHighDateTime;
	now.LowPart = f[1].dwLowDateTime, now.HighPart = f[1].dwHighDateTime;
	ms = (DWORD)((now.QuadPart - start.QuadPart) / 10000);
	n = wsprintfA(text, "%u.%03u ", ms / 1000, ms % 1000);
	va_start(a, format);
	n += wvsprintfA(text + n, format, a); /* cuts at 1024 by itself */
	va_end(a);
	if (n > sizeof(text) - 2)
		n = sizeof(text) - 2;
	text[n++] = '\n';
	if (GetFileSizeEx(h, &size) && size.QuadPart < 1 << 20)
		WriteFile(h, text, n, &n, NULL);
	CloseHandle(h);
}
