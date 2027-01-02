// metapc-start.exe GAME [ARGUMENTS]: gives Oculus' own "a headset is there" signal (a named event, which a PC game looks for before it loads any of our
// libraries, ovr_Detect) and starts the game beside it. Without it such a game stays on the flat screen. It ends with the game and hands its result on.
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>

int WINAPI WinMain(HINSTANCE h, HINSTANCE p, LPSTR l, int s)
{
	(void)h, (void)p, (void)l, (void)s;
	int n = 0;
	wchar_t **a = CommandLineToArgvW(GetCommandLineW(), &n);
	if (!a || n < 2)
		return 2;
	static wchar_t game[MAX_PATH * 4], line[32768], folder[MAX_PATH * 4];
	if (swprintf(game, MAX_PATH * 4, a[1][0] == '/' ? L"Z:%ls" : L"%ls", a[1]) < 0)
		return 2;
	for (wchar_t *c = game; *c; c++)
		if (*c == '/')
			*c = '\\';
	// what follows the game's name goes on as it was written: past our own name and the game's
	const wchar_t *rest = GetCommandLineW();
	for (int i = 0; i < 2; i++) {
		int quote = 0;
		while (*rest == ' ' || *rest == '\t')
			rest++;
		for (; *rest && (quote || (*rest != ' ' && *rest != '\t')); rest++)
			quote ^= *rest == '"';
	}
	if (swprintf(line, 32768, L"\"%ls\"%ls", game, rest) < 0)
		return 2;
	wcscpy(folder, game);
	wchar_t *end = wcsrchr(folder, '\\');
	if (end)
		*end = 0;
	HANDLE there = CreateEventA(NULL, TRUE, TRUE, "OculusHMDConnected");
	STARTUPINFOW si = {.cb = sizeof(si)};
	PROCESS_INFORMATION pi;
	DWORD code = 1;
	if (!CreateProcessW(game, line, NULL, NULL, FALSE, 0, NULL, end ? folder : NULL, &si, &pi))
		return 127;
	WaitForSingleObject(pi.hProcess, INFINITE);
	GetExitCodeProcess(pi.hProcess, &code);
	CloseHandle(there);
	return (int)code;
}
