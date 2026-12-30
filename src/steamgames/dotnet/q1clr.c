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
 * Q1CLR_LOG: a file for what was loaded and when, the first picture and the pictures a second.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include "log.h"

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

/* SHFILEOPSTRUCT is packed to 1 byte for x86 alone. .NET programs that say so for every processor give one that no 64-bit Windows can read (Terraria's
 * "delete" of a world, to the bin): its strings are then 4 bytes too early. One that is right goes on as it is. */
#pragma pack(push, 1)
struct packed_operation {
	HWND window;
	UINT what;
	const WCHAR *from, *to;
	FILEOP_FLAGS flags;
	BOOL aborted;
	void *names;
	const WCHAR *title;
};
#pragma pack(pop)

__declspec(dllexport) int WINAPI q1_SHFileOperation(void *given)
{
	const SHFILEOPSTRUCTW *right = given;
	struct packed_operation *p = given;
	SHFILEOPSTRUCTW o = {0};
	int answer;

	if (right->pFrom && !IsBadReadPtr(right->pFrom, 2 * sizeof(WCHAR)))
		return SHFileOperationW(given);
	o.hwnd = p->window;
	o.wFunc = p->what;
	o.pFrom = p->from;
	o.pTo = p->to;
	o.fFlags = p->flags;
	answer = SHFileOperationW(&o);
	p->aborted = o.fAnyOperationsAborted;
	return answer;
}

/* --- the log: which libraries, and the pictures. SDL shows each with gdi32's SwapBuffers: counted in between, in this process' copy of SDL's list of
 * imports, and only when there is a log --------------------------------------------------------------------------- */

static BOOL (WINAPI *show)(HDC);

static BOOL WINAPI counted(HDC dc)
{
	static DWORD from, total;
	static int pictures;
	DWORD now = GetTickCount();

	if (!total++) {
		say("the first picture");
		from = now;
	} else if (pictures++, now - from >= 5000) {
		say("%u.%u pictures a second (%u in all)", pictures * 1000 / (now - from), pictures * 10000 / (now - from) % 10, total);
		pictures = 0;
		from = now;
	}
	return show(dc);
}

static void count_pictures(char *image)
{
	IMAGE_NT_HEADERS *h = (IMAGE_NT_HEADERS *)(image + ((IMAGE_DOS_HEADER *)image)->e_lfanew);
	IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(image + h->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	DWORD was;

	for (; d->Name; d++) {
		IMAGE_THUNK_DATA *name = (IMAGE_THUNK_DATA *)(image + d->OriginalFirstThunk), *at = (IMAGE_THUNK_DATA *)(image + d->FirstThunk);

		for (; d->OriginalFirstThunk && name->u1.AddressOfData; name++, at++)
			if (!IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) &&
			    !lstrcmpA((char *)((IMAGE_IMPORT_BY_NAME *)(image + name->u1.AddressOfData))->Name, "SwapBuffers") &&
			    VirtualProtect(at, sizeof(*at), PAGE_READWRITE, &was)) {
				show = (void *)at->u1.Function;
				at->u1.Function = (ULONG_PTR)counted;
				VirtualProtect(at, sizeof(*at), was, &was);
			}
	}
}

struct name { USHORT length, room; WCHAR *text; };
struct loaded { ULONG flags; const struct name *path, *file; void *image; ULONG size; };

static void CALLBACK library(ULONG why, const struct loaded *l, void *x)
{
	if (why == 1)
		say("+ %ls", l->file->text);
}

static DWORD WINAPI wait_for_sdl(void *x)
{
	HMODULE m;

	while (!(m = GetModuleHandleW(L"SDL3.dll")))
		Sleep(20);
	Sleep(20); /* its imports are filled before it is started */
	count_pictures((char *)m);
	return 0;
}

static void watch(void)
{
	LONG (NTAPI *notify)(ULONG, void (CALLBACK *)(ULONG, const struct loaded *, void *), void *, void **);
	void *cookie;

	if (!GetEnvironmentVariableW(L"Q1CLR_LOG", NULL, 0))
		return;
	if ((notify = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification")))
		notify(0, library, NULL, &cookie);
	CloseHandle(CreateThread(NULL, 0, wait_for_sdl, NULL, 0, NULL));
}

/* what a DllImport of the library goes to, for one function or (NULL) for all the others: any case, with .dll and without, and with the blank at its end
 * that Logitech's own sample has. The last one put in is the first one found, and a library's entry for one function would take the others too:
 * so that for all comes last */
static void take(const char *library, const char *function, const char *to, const char *as)
{
	static const char *const forms[] = {"i:%s", "i:%s.dll", "i:%s "};
	void (*map)(void *, const char *, const char *, const char *, const char *) = (void *)mono("mono_dllmap_insert");
	char name[MAX_PATH + 8];
	int i;

	for (i = 0; i < 3; i++) {
		wsprintfA(name, forms[i], library);
		map(NULL, name, function, to, as);
	}
}

static void stand_ins(void)
{
	WCHAR dir[MAX_PATH], self[MAX_PATH];
	DWORD n = GetEnvironmentVariableW(L"Q1CLR_LIBRARIES", dir, MAX_PATH);
	WIN32_FIND_DATAW f;
	HANDLE h;

	GetModuleFileNameW(NULL, self, MAX_PATH);
	take("user32", "SetWindowLong", utf8(self), "q1_SetWindowLong");
	take("user32", NULL, "user32.dll", NULL);
	take("shell32", "SHFileOperation", utf8(self), "q1_SHFileOperation");
	take("shell32", NULL, "shell32.dll", NULL);
	if (!n || n >= MAX_PATH || (h = FindFirstFileW(join(dir, L"\\*.dll", L""), &f)) == INVALID_HANDLE_VALUE)
		return;
	do {
		char *name = utf8(f.cFileName);

		name[lstrlenA(name) - 4] = 0;
		take(name, NULL, utf8(join(dir, L"\\", f.cFileName)), NULL);
	} while (FindNextFileW(h, &f));
	FindClose(h);
}

void start(void)
{
	WCHAR **argw, exe[MAX_PATH], *name;
	char **argv, *dir;
	int argc, i, status = 0;
	void *meta, *info, *host, *domain, *assembly, *cookie = NULL;

	watch();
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
	if (!assembly) {
		say("the game's exe cannot be loaded, status %d", status);
		ExitProcess(5);
	}
	say("Mono runs, the game begins");
	status = ((int (*)(void *, void *, int, char **))mono("mono_jit_exec"))(domain, assembly, argc - 1, argv);
	say("the game ended, status %d", status);
	((void (*)(void))mono("mono_thread_manage"))();
	((void (*)(void))mono("mono_runtime_quit"))();
	ExitProcess(status);
}
