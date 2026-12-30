/*
 * A prototype (docs/pc-games.md, "XNA games without FEX"): tried on a PC only, and no tool starts it yet.
 *
 * q1clr.exe GAME.EXE [arguments]: runs a .NET game in this process, an arm64 one.
 *
 * Wine starts a program flagged x86, as each XNA game is, as an x86 process, and one without the flag as an x86-64 one (arm64ec): Wine-Mono's x86 build
 * then makes x86 code that FEX translates. The IL in it has no processor. This is the arm64 program that has Wine's own mscoree start Wine-Mono's arm64
 * build, and gives it the game as the program to run, as _CorExeMain does. No file of the game's is changed.
 *
 * Q1CLR_LIBRARIES: a folder with arm64 libraries that stand in for the game's x86 ones of the same name.
 */
#include <windows.h>

typedef void *(*fn_ptr)(void);
typedef HRESULT (WINAPI *method)();

/* metahost.h's, which mingw-w64 does not have: the classes, their interfaces, and a method by its place in one */
#define CLR(name, a, b, c, ...) static const GUID name = {0x##a, 0x##b, 0x##c, {__VA_ARGS__}}
CLR(CLSID_MetaHost, 9280188d, 0e8e, 4867, 0xb3, 0x0c, 0x7f, 0xa8, 0x38, 0x84, 0xe8, 0xde);
CLR(IID_MetaHost, d332db9e, b9b3, 4125, 0x82, 0x07, 0xa1, 0x48, 0x84, 0xf5, 0x32, 0x16);
CLR(IID_RuntimeInfo, bd39d1d2, ba2f, 486a, 0x89, 0xb0, 0xb4, 0xb0, 0xcb, 0x46, 0x68, 0x91);
CLR(CLSID_RuntimeHost, 90f1a06e, 7712, 4762, 0x86, 0xb5, 0x7a, 0x5e, 0xba, 0x6b, 0xdb, 0x02);
CLR(IID_RuntimeHost, 90f1a06c, 7712, 4762, 0x86, 0xb5, 0x7a, 0x5e, 0xba, 0x6b, 0xdb, 0x02);
#define CALL(object, slot, ...) ((*(method **)(object))[slot]((object), ##__VA_ARGS__))
enum { MetaHost_GetRuntime = 3, RuntimeInfo_GetInterface = 9, RuntimeHost_Start = 3 };
HRESULT WINAPI CLRCreateInstance(REFCLSID, REFIID, void **);

static fn_ptr mono(const char *name)
{
	fn_ptr f = (fn_ptr)GetProcAddress(GetModuleHandleW(L"libmono-2.0-arm64.dll"), name);

	if (!f)
		ExitProcess(3);
	return f;
}

static void *alloc(size_t n)
{
	return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n);
}

static char *utf8(const WCHAR *w)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	char *s = alloc(n);

	WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
	return s;
}

static WCHAR *join(const WCHAR *a, const WCHAR *b, const WCHAR *c)
{
	WCHAR *s = alloc((lstrlenW(a) + lstrlenW(b) + lstrlenW(c) + 1) * sizeof(WCHAR));

	lstrcpyW(s, a);
	lstrcatW(s, b);
	return lstrcatW(s, c);
}

/* Windows has no window procedure in an int for a 64-bit program: SetWindowLong(GWL_WNDPROC) fails there. Games written for x86 alone do it so (Terraria's
 * text input). A procedure above 2 GB is given to them as a jump to it that lies below; Mono's own functions lie below already. */
static LONG low(LONG_PTR f)
{
	static struct jump { DWORD code[2]; LONG_PTR to; } *jumps;
	static int used;
	char *at;
	int i;

	if (f >= 0 && f <= 0x7fffffff)
		return (LONG)f;
	for (at = (char *)0x10000000; !jumps && at < (char *)0x7f000000; at += 0x10000)
		jumps = VirtualAlloc(at, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
	for (i = 0; i < used; i++)
		if (jumps[i].to == f)
			return (LONG)(LONG_PTR)&jumps[i];
	if (!jumps || used == 0x10000 / sizeof(*jumps))
		return 0;
	jumps[used].code[0] = 0x58000050; /* ldr x16, .+8 */
	jumps[used].code[1] = 0xd61f0200; /* br x16 */
	jumps[used].to = f;
	FlushInstructionCache(GetCurrentProcess(), &jumps[used], sizeof(*jumps));
	return (LONG)(LONG_PTR)&jumps[used++];
}

__declspec(dllexport) LONG WINAPI q1_SetWindowLong(HWND w, int what, LONG value)
{
	return what == GWLP_WNDPROC ? low(SetWindowLongPtrW(w, what, value)) : SetWindowLongW(w, what, value);
}

/* the name with and without .dll, in any case: "i:" is Mono's sign for that */
static void stand_ins(void)
{
	void (*map)(void *, const char *, const char *, const char *, const char *) = (void *)mono("mono_dllmap_insert");
	WCHAR dir[MAX_PATH], self[MAX_PATH];
	DWORD n = GetEnvironmentVariableW(L"Q1CLR_LIBRARIES", dir, MAX_PATH);
	WIN32_FIND_DATAW f;
	HANDLE h;

	GetModuleFileNameW(NULL, self, MAX_PATH);
	map(NULL, "i:user32.dll", "SetWindowLong", utf8(self), "q1_SetWindowLong");
	map(NULL, "i:user32", "SetWindowLong", utf8(self), "q1_SetWindowLong");
	/* the last one put in is the first one found, and a library's entry for one function would take the others too */
	map(NULL, "i:user32.dll", NULL, "user32.dll", NULL);
	map(NULL, "i:user32", NULL, "user32.dll", NULL);
	if (!n || n >= MAX_PATH || (h = FindFirstFileW(join(dir, L"\\*.dll", L""), &f)) == INVALID_HANDLE_VALUE)
		return;
	do {
		char *path = utf8(join(dir, L"\\", f.cFileName)), *name = utf8(join(L"i:", f.cFileName, L""));

		map(NULL, name, NULL, path, NULL);
		name = utf8(join(L"i:", f.cFileName, L""));
		name[lstrlenA(name) - 4] = 0;
		map(NULL, name, NULL, path, NULL);
	} while (FindNextFileW(h, &f));
	FindClose(h);
}

void start(void)
{
	WCHAR **argw, exe[MAX_PATH], *name;
	char **argv, *dir;
	int argc, i, status = 0;
	void *meta, *info, *host, *domain, *assembly, *cookie = NULL;

	argw = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (argc < 2 || !GetFullPathNameW(argw[1], MAX_PATH, exe, &name) || !name)
		ExitProcess(2);
	if (CLRCreateInstance(&CLSID_MetaHost, &IID_MetaHost, &meta) || CALL(meta, MetaHost_GetRuntime, L"v4.0.30319", &IID_RuntimeInfo, &info) ||
	    CALL(info, RuntimeInfo_GetInterface, &CLSID_RuntimeHost, &IID_RuntimeHost, &host) || CALL(host, RuntimeHost_Start))
		ExitProcess(4);
	argv = alloc((argc + 1) * sizeof(*argv));
	for (i = 1; i < argc; i++)
		argv[i - 1] = utf8(i == 1 ? exe : argw[i]);
	dir = utf8(exe);
	dir[lstrlenA(dir) - lstrlenA(utf8(name))] = 0;

	domain = ((void *(*)(void))mono("mono_get_root_domain"))();
	((void *(*)(void *, void **))mono("mono_threads_attach_coop"))(domain, &cookie);
	((void (*)(void *, const char *, const char *))mono("mono_domain_set_config"))(domain, dir, utf8(join(exe, L".config", L"")));
	stand_ins();
	assembly = ((void *(*)(const char *, int *))mono("mono_assembly_open"))(argv[0], &status);
	if (!assembly)
		ExitProcess(5);
	status = ((int (*)(void *, void *, int, char **))mono("mono_jit_exec"))(domain, assembly, argc - 1, argv);
	((void (*)(void))mono("mono_thread_manage"))();
	((void (*)(void))mono("mono_runtime_quit"))();
	ExitProcess(status);
}
