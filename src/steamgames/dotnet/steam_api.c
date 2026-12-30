/*
 * steam_api.dll for arm64 Windows, for a .NET game that q1clr.exe runs (docs/pc-games.md, "XNA games without FEX"). Valve has none.
 *
 * It answers nothing itself. Each call goes on to the Steam that runs: without Steam, SteamAPI_Init fails, and whether the game is owned is Steam's to
 * say. A function that is not here says its name in the log (Q1CLR_LOG) and gives 0, which the API has for "no".
 *
 * The way there is Proton's own. Its lsteamclient has two halves. The one for Linux' side, lsteamclient.so, is arm64: it calls Steam's client library and
 * turns structures, paths and messages from one side's form to the other's. The one for Windows' side fills a structure for each call and is x86 (arm64ec)
 * alone, so an arm64 process cannot load it (seen 2026-12-30: error 193). What follows does its part, by a list made when this is built
 * (steam_table.py). The first half's functions have numbers that change from one Proton to the next: they are looked up by name in the file itself
 * (Q1CLR_LSTEAMCLIENT), and one that is not there is not called.
 */
#include "log.h"
#include <shellapi.h>
#include <stdint.h>
#include "steam_table.h"

typedef uint64_t u64;
#define API __declspec(dllexport)
enum { FAILED_GENERIC = 1, NO_STEAM = 2, VERSION_MISMATCH = 3 }; /* ESteamAPIInitResult */
enum { CALL_COMPLETED = 703 }; /* SteamAPICallCompleted_t */

struct message { int user, id; void *data; int size; }; /* CallbackMsg_t */
struct completed { u64 call; int id; unsigned size; };

/* CCallbackBase, as the C++ of a game (or Steamworks.NET, by hand) makes it: Visual C++ puts the later overload first */
struct listener {
	struct {
		void (*answer)(struct listener *, void *data, int failed, u64 call);
		void (*callback)(struct listener *, void *data);
		int (*size)(struct listener *);
	} *functions;
	unsigned char flags;
	int id;
};
enum { REGISTERED = 1, GAME_SERVER = 2 };

/* what a game holds as an interface */
struct interface { u64 there; const struct version *version; struct interface *next; };

static struct interface *client, *utils, *interfaces;
static int pipe, user;
static uintptr_t started; /* how often: SteamInternal_ContextInit */
static CRITICAL_SECTION lock;

/* (kernel32's lstrcmp compares as a dictionary does, and takes its time) */
static int same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

static int starts(const char *text, const char *with)
{
	while (*with && *with == *text)
		with++, text++;
	return !*with;
}

/* --- lsteamclient.so ---------------------------------------------------------------------------------------------- */

/* wine/unixlib.h's: a library of Linux' side by its name, and a call of the function with that number in it */
typedef LONG (NTAPI *query)(HANDLE, const void *, int, void *, SIZE_T, SIZE_T *);
enum { MemoryWineLoadUnixLibByName = 1002 };
static LONG (**dispatch)(u64 library, unsigned number, void *arguments);
static u64 library;

/* the functions' names by their numbers, from the file's own list of symbols: its table of functions is filled as it is loaded, by a list too */
static const char *numbers[8192];
static int count;

struct elf_header { unsigned char id[16]; unsigned short type, machine; unsigned version; u64 entry, segments, sections; unsigned flags;
	unsigned short size, segment_size, segment_count, section_size, section_count, names; };
struct elf_section { unsigned name, type; u64 flags, address, offset, size; unsigned link, info; u64 align, each; };
struct elf_symbol { unsigned name; unsigned char info, other; unsigned short section; u64 value, size; };
struct elf_relocation { u64 at, what, value; };

static int look_up(void)
{
	static u64 addresses[ARRAYSIZE(numbers)];
	const struct elf_header *e;
	const struct elf_section *s, *symbols = NULL;
	const struct elf_symbol *y, *end;
	const char *file, *texts;
	WCHAR path[MAX_PATH];
	HANDLE f, m;
	u64 table = 0;
	int i, k;

	if (count)
		return 1;
	if (!GetEnvironmentVariableW(L"Q1CLR_LSTEAMCLIENT", path, MAX_PATH) ||
	    (f = CreateFileW(path, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE)
		return 0;
	m = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL);
	file = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL; /* kept: the names stay in it */
	CloseHandle(f);
	e = (const void *)file;
	if (!file || *(const unsigned *)file != 0x464c457f || e->machine != 183 /* arm64 */)
		return 0;
	s = (const void *)(file + e->sections);
	for (i = 0; i < e->section_count; i++)
		if (s[i].type == 2 /* SYMTAB */)
			symbols = &s[i];
	if (!symbols)
		return 0;
	texts = file + s[symbols->link].offset;
	y = (const void *)(file + symbols->offset);
	end = y + symbols->size / sizeof(*y);
	for (; y < end; y++)
		if (same(texts + y->name, "__wine_unix_call_funcs")) {
			table = y->value;
			count = min((int)(y->size / 8), (int)ARRAYSIZE(numbers));
		}
	for (i = 0; table && i < e->section_count; i++) {
		if (s[i].type == 4 /* RELA */) {
			const struct elf_relocation *r = (const void *)(file + s[i].offset), *last = r + s[i].size / sizeof(*r);

			for (; r < last; r++)
				if (r->what == 1027 /* RELATIVE */ && r->at >= table && r->at < table + 8 * count)
					addresses[(r->at - table) / 8] = r->value;
		} else if (s[i].type == 1 && s[i].address <= table && table < s[i].address + s[i].size) {
			for (k = 0; k < count; k++) /* a linker that packs that list leaves the value in place */
				if (!addresses[k])
					addresses[k] = ((const u64 *)(file + s[i].offset + table - s[i].address))[k];
		}
	}
	for (y = (const void *)(file + symbols->offset); y < end; y++)
		if ((y->info & 15) == 2 /* FUNC */)
			for (k = 0; k < count; k++)
				if (addresses[k] == y->value)
					numbers[k] = texts + y->name;
	return count;
}

static int number_of(const char *name)
{
	int i;

	for (i = 0; i < count; i++)
		if (numbers[i] && same(numbers[i], name))
			return i;
	say("steam: lsteamclient.so has no %s", name);
	return -1;
}

/* one of its own functions */
#define THERE(name, structure) ({ static int number = -2; there(#name, &number, structure); })
static int there(const char *name, int *number, void *structure)
{
	if (*number == -2)
		*number = number_of(name);
	return *number >= 0 && !(*dispatch)(library, *number, structure);
}

#pragma pack(push, 1)
struct there_init { char *path; const char *app; char no_app; const char *children; char no_children; };
struct there_create { u64 interface; const char *name; int *code; };
struct there_result { char answer; int pipe; u64 call; void *data; int size, id; BOOLEAN *failed; };
struct there_get { char answer; int pipe; u64 cookie; struct message *message; int *ignored; };
struct there_receive { u64 cookie; struct message *message; };
struct there_free { char answer; int pipe; };
struct there_known { char answer; const char *name; };
struct there_next { char answer; struct work *work; unsigned size; };
#pragma pack(pop)

static int load(void)
{
	static const struct { unsigned short length, room; const WCHAR *text; } name = {30, 32, L"lsteamclient.so"};
	static char path[4096], app[64], children[64];
	HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	query ask = (query)(void *)GetProcAddress(ntdll, "NtQueryVirtualMemory");
	struct there_init init = {path, app, 0, children, 0};
	u64 handles[2] = {0};
	LONG e;

	if (library)
		return 1;
	dispatch = (void *)GetProcAddress(ntdll, "__wine_unix_call_dispatcher");
	if (!dispatch || (e = ask(GetCurrentProcess(), &name, MemoryWineLoadUnixLibByName, handles, sizeof(handles), NULL))) {
		say("steam: lsteamclient.so cannot be loaded, %x", dispatch ? e : 0);
		return 0;
	}
	if (!look_up()) {
		say("steam: the functions of lsteamclient.so cannot be told (Q1CLR_LSTEAMCLIENT)");
		return 0;
	}
	library = handles[1];
	init.no_app = !GetEnvironmentVariableA("SteamAppId", app, sizeof(app));
	init.no_children = !GetEnvironmentVariableA("IgnoreChildProcesses", children, sizeof(children));
	if (!THERE(steamclient_init, &init)) {
		say("steam: Steam's client library cannot be loaded");
		library = 0;
		return 0;
	}
	return 1;
}

/* what Steam wants called here that is not a message: a function of the game's */
struct work {
	unsigned type, size;
	union {
		struct { void (*f)(unsigned, const char *); int level; char text[1]; } hook;
		struct { void (*f)(void *); char data[1]; } call;
		struct { void ***of; u64 a, b; } method;
	};
};

static void do_work(void)
{
	static struct work *room;
	struct there_next n = {0, room, room ? room->size : 0};

	while (n.answer = 0, THERE(steamclient_next_callback, &n) && n.answer) {
		if (!room || n.size > room->size) {
			HeapFree(GetProcessHeap(), 0, room);
			n.work = room = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n.size + sizeof(*room));
			if (!room)
				return;
			room->size = n.size;
			continue;
		}
		if (room->type == 1 || room->type == 2)
			room->hook.f(room->hook.level, room->hook.text);
		else if (room->type == 3)
			room->call.f(room->call.data);
		else if (room->type >= 4 && room->type <= 12)
			((void (*)(void *, u64, u64))(*room->method.of)[(room->type - 4) / 3])(room->method.of, room->method.a, room->method.b);
		else
			say("steam: work of kind %u is not known", room->type);
	}
}

/* --- the interfaces' functions ------------------------------------------------------------------------------------ */

static const struct version *version_of(const char *name)
{
	int i;

	for (i = 0; name && i < (int)ARRAYSIZE(versions); i++)
		if (same(versions[i].name, name))
			return &versions[i];
	return NULL;
}

static struct interface *hold(u64 there, const char *name)
{
	const struct version *v = version_of(name);
	struct interface *i;

	if (!there || !v) {
		say("steam: no %s%s", name ? name : "?", there ? " here" : "");
		return NULL;
	}
	EnterCriticalSection(&lock);
	for (i = interfaces; i && (i->there != there || i->version != v); i = i->next)
		;
	if (!i && (i = HeapAlloc(GetProcessHeap(), 0, sizeof(*i)))) {
		i->there = there;
		i->version = v;
		i->next = interfaces;
		interfaces = i;
	}
	LeaveCriticalSection(&lock);
	return i;
}

/* Q1CLR_STEAM_READ_ONLY=1, for a trial: nothing of the player's is written, neither the cloud's files nor the achievements */
static int writes(const char *name)
{
	static const char *const names[] = {
		"RemoteStorage_FileWrite", "RemoteStorage_FileDelete", "RemoteStorage_FileForget", "RemoteStorage_FileShare", "RemoteStorage_Set",
		"RemoteStorage_Publish", "RemoteStorage_Update", "RemoteStorage_Delete", "RemoteStorage_CommitPublished", "UserStats_Set", "UserStats_Clear",
		"UserStats_Store", "UserStats_Reset", "UserStats_Upload", "UserStats_Indicate", "UGC_Submit", "UGC_Create", "UGC_Delete", "UGC_Subscribe",
		"UGC_Unsubscribe", "UGC_SetUserItemVote", "Inventory_Consume", "Inventory_Exchange", "Inventory_StartPurchase", "Inventory_Trigger",
	};
	static int only = -1;
	WCHAR w[4];
	int i;

	if (only < 0)
		only = GetEnvironmentVariableW(L"Q1CLR_STEAM_READ_ONLY", w, 4) == 1 && w[0] == '1';
	for (i = 0; only && i < (int)ARRAYSIZE(names); i++)
		if (starts(name, names[i]))
			return 1;
	return 0;
}

/* x: x0 to x8, then d0 to d7, as the caller left them; more: its other arguments. The answer goes to the first two of x and the first of d */
void steam_call_on(unsigned number, u64 *x, const u64 *more)
{
	static unsigned char told[FUNCTIONS];
	static short found[ARRAYSIZE(versions)][128]; /* the function's number in lsteamclient.so, plus 2; 1: it has none */
	const char *name = function_names[number], *why = NULL, *kind = NULL, *k;
	const struct interface *i = (const struct interface *)x[0];
	const struct version *v = i ? i->version : NULL;
	char structure[256] = {0}, whole[160], *p = structure;
	u64 *d = x + 9, *answer, **text_to = NULL, big[5] = {0}, value = 0;
	int m = 0, ints = 1, floats = 0, size, code = 1;

	for (; v && m < v->count && v->methods[m].number != number; m++)
		;
	if (!v)
		why = "without an interface";
	else if (m == v->count)
		why = "not in this version";
	else if (!(kind = v->methods[m].kind))
		why = "not here";
	else if (writes(name + lstrlenA("SteamAPI_ISteam")))
		why = "refused, a trial";
	if (!told[number]) {
		told[number] = 1;
		say("steam: %s%s%s", name, why ? ": " : "", why ? why : "");
	}
	if (!why && !(code = found[v - versions][m])) {
		wsprintfA(whole, "%s_%s_%s", v->of, v->name, v->methods[m].name);
		code = found[v - versions][m] = number_of(whole) + 2;
	}
	if (code < 2) {
		x[0] = x[1] = d[0] = 0;
		return;
	}

	/* packed: the interface, a text that is told by an argument (where, how long), the answer, the arguments */
	*(u64 *)p = i->there;
	p += 8;
	for (k = kind + 1; *k; k++)
		if (*k == 'o')
			p += 16;
	answer = (u64 *)p;
	if (*kind >= 'A' && *kind <= 'J') {
		*answer = (u64)big;
		p += 8;
	} else {
		p += *kind == 'v' ? 0 : *kind == 's' ? 16 : *kind == 'f' ? 4 : *kind == 'i' || *kind == 'd' ? 8 : *kind - '0';
	}
	for (k = kind + 1; *k; k++) {
		if (*k == 'f' || *k == 'd')
			value = floats < 8 ? d[floats++] : *more++;
		else
			value = ints < 8 ? x[ints++] : *more++;
		if (*k == 'o')
			text_to = (u64 **)value;
		size = *k == 'f' ? 4 : *k == 'd' || *k == 'o' ? 8 : *k - '0';
		memcpy(p, &value, size);
		p += size;
	}
	(*dispatch)(library, code - 2, structure);

	if (text_to)
		*text_to = *(u64 **)(structure + 8);
	if (*kind == 'v') {
		x[0] = 0;
	} else if (*kind == 'f' || *kind == 'd') {
		d[0] = 0;
		memcpy(d, answer, *kind == 'f' ? 4 : 8);
	} else if (*kind == 'i') {
		x[0] = (u64)hold(*answer, (const char *)value); /* its version was the last argument */
	} else if (*kind > 'D' && *kind <= 'J') {
		memcpy((void *)x[8], big, 4 * (*kind - 'A' + 1));
	} else if (*kind >= 'A' && *kind <= 'D') {
		x[0] = big[0];
		x[1] = big[1];
	} else {
		x[0] = 0;
		memcpy(x, answer, *kind == 's' ? 8 : *kind - '0');
	}
}

/* a function for our own use */
static u64 ask(struct interface *i, const char *name, u64 a, u64 b, u64 c)
{
	u64 x[17] = {(u64)i, a, b, c};
	int n;

	for (n = 1; n < FUNCTIONS; n++)
		if (same(function_names[n], name)) {
			steam_call_on(n, x, NULL);
			return x[0];
		}
	return 0;
}

/* --- the start and the end ---------------------------------------------------------------------------------------- */

static struct interface *create(const char *version)
{
	struct there_create c = {0, version, NULL};

	return load() && version_of(version) && THERE(steamclient_CreateInterface, &c) && c.interface ? hold(c.interface, version) : NULL;
}

static struct interface *open_client(const char *wanted)
{
	static const char *const newest[] = {"SteamClient023", "SteamClient021", "SteamClient020", "SteamClient019", "SteamClient018", "SteamClient017"};
	struct interface *c = wanted ? create(wanted) : NULL;
	int i;

	for (i = 0; !c && i < (int)ARRAYSIZE(newest); i++)
		c = create(newest[i]);
	return c;
}

static int fail(char *message, int code, const char *text)
{
	say("steam: SteamAPI_Init failed: %s", text);
	if (message)
		lstrcpynA(message, text, 1024); /* SteamErrMsg */
	return code;
}

static void stop(void)
{
	if (user)
		ask(client, "SteamAPI_ISteamClient_ReleaseUser", pipe, user, 0);
	if (pipe)
		ask(client, "SteamAPI_ISteamClient_BReleaseSteamPipe", pipe, 0, 0);
	pipe = user = 0;
	client = utils = NULL;
}

/* checked: the versions of the interfaces that the game was made with, one after the other, an empty one at the end */
API int SteamInternal_SteamAPI_Init(const char *checked, char *message)
{
	const char *v, *wanted = NULL;
	unsigned app;

	if (message)
		message[0] = 0;
	if (user)
		return 0;
	for (v = checked; v && *v; v += lstrlenA(v) + 1)
		if (starts(v, "SteamClient"))
			wanted = v;
	if (!(client = open_client(wanted)))
		return fail(message, NO_STEAM, "Steam's client library is not there.");
	if (!(pipe = (int)ask(client, "SteamAPI_ISteamClient_CreateSteamPipe", 0, 0, 0))) {
		stop();
		return fail(message, NO_STEAM, "Cannot create an IPC pipe to the Steam client process: Steam is probably not running.");
	}
	if (!(user = (int)ask(client, "SteamAPI_ISteamClient_ConnectToGlobalUser", pipe, 0, 0))) {
		stop();
		return fail(message, FAILED_GENERIC, "ConnectToGlobalUser failed: nobody is signed in to Steam, or it does not take this game.");
	}
	for (v = checked; v && *v; v += lstrlenA(v) + 1) {
		struct there_known k = {0, v};

		if (version_of(v) && THERE(steamclient_Steam_IsKnownInterface, &k) && k.answer)
			continue;
		say("steam: %s is not known %s", v, version_of(v) ? "to Steam" : "here");
		stop();
		return fail(message, VERSION_MISMATCH, "The game uses an interface that this Steam does not have.");
	}
	utils = (struct interface *)ask(client, "SteamAPI_ISteamClient_GetISteamUtils", pipe, (u64)"SteamUtils010", 0);
	if (!(app = (unsigned)ask(utils, "SteamAPI_ISteamUtils_GetAppID", 0, 0, 0))) {
		stop();
		return fail(message, FAILED_GENERIC, "No appID found: the game was not started by Steam.");
	}
	started++;
	say("steam: ready, app %u", app);
	return 0;
}

API int SteamAPI_InitFlat(char *message) { return SteamInternal_SteamAPI_Init(NULL, message); }
API BOOLEAN SteamAPI_Init(void) { return !SteamInternal_SteamAPI_Init(NULL, NULL); }
API BOOLEAN SteamAPI_InitSafe(void) { return SteamAPI_Init(); }

API void SteamAPI_Shutdown(void)
{
	say("steam: shutdown");
	stop();
}

API BOOLEAN SteamAPI_IsSteamRunning(void)
{
	struct interface *c;
	int p;

	if (pipe)
		return 1;
	if (!(c = open_client(NULL)) || !(p = (int)ask(c, "SteamAPI_ISteamClient_CreateSteamPipe", 0, 0, 0)))
		return 0;
	ask(c, "SteamAPI_ISteamClient_BReleaseSteamPipe", p, 0, 0);
	return 1;
}

/* A game started by Steam has its number in the environment. One that was not asks Steam to start it, and ends if this says so */
API BOOLEAN SteamAPI_RestartAppIfNecessary(unsigned app)
{
	WCHAR w[64];

	if (GetEnvironmentVariableW(L"SteamAppId", w, 64) || GetEnvironmentVariableW(L"SteamGameId", w, 64))
		return 0;
	wsprintfW(w, L"steam://run/%u", app);
	say("steam: not started by Steam, which is asked to start %u", app);
	return (INT_PTR)ShellExecuteW(NULL, NULL, w, NULL, NULL, SW_SHOWNORMAL) > 32;
}

API const char *SteamAPI_GetSteamInstallPath(void)
{
	static char path[MAX_PATH];
	DWORD n = sizeof(path);

	return RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", RRF_RT_REG_SZ, NULL, path, &n) ? NULL : path;
}

API int SteamAPI_GetHSteamPipe(void) { return pipe; }
API int SteamAPI_GetHSteamUser(void) { return user; }
API int GetHSteamPipe(void) { return pipe; }
API int GetHSteamUser(void) { return user; }
API void *SteamClient(void) { return client; }
API void *SteamInternal_CreateInterface(const char *version) { return create(version); }

API void *SteamInternal_FindOrCreateUserInterface(int of, const char *version)
{
	return client ? (void *)ask(client, "SteamAPI_ISteamClient_GetISteamGenericInterface", of ? of : user, pipe, (u64)version) : NULL;
}

/* C++'s accessors: { function that fills, when it did, what it filled } */
API void *SteamInternal_ContextInit(void *data)
{
	struct { void (*fill)(void *); uintptr_t when; void *what; } *c = data;

	if (c->when != started) {
		c->fill(&c->what);
		c->when = started;
	}
	return &c->what;
}

/* --- what Steam tells the game ------------------------------------------------------------------------------------ */

static struct listener *listeners[512];
static struct { struct listener *who; u64 call; } waiting[512];

API void SteamAPI_RegisterCallback(struct listener *l, int id)
{
	int i;

	EnterCriticalSection(&lock);
	for (i = 0; i < (int)ARRAYSIZE(listeners) && listeners[i]; i++)
		;
	l->id = id;
	if (i < (int)ARRAYSIZE(listeners)) {
		listeners[i] = l;
		l->flags |= REGISTERED;
	} else {
		say("steam: too many callbacks, %d is not heard", id);
	}
	LeaveCriticalSection(&lock);
}

API void SteamAPI_UnregisterCallback(struct listener *l)
{
	int i;

	EnterCriticalSection(&lock);
	for (i = 0; i < (int)ARRAYSIZE(listeners); i++)
		if (listeners[i] == l)
			listeners[i] = NULL;
	l->flags &= ~REGISTERED;
	LeaveCriticalSection(&lock);
}

API void SteamAPI_RegisterCallResult(struct listener *l, u64 call)
{
	int i;

	EnterCriticalSection(&lock);
	for (i = 0; i < (int)ARRAYSIZE(waiting) && waiting[i].who; i++)
		;
	if (i < (int)ARRAYSIZE(waiting)) {
		waiting[i].who = l;
		waiting[i].call = call;
	} else {
		say("steam: too many calls wait for their answer");
	}
	LeaveCriticalSection(&lock);
}

API void SteamAPI_UnregisterCallResult(struct listener *l, u64 call)
{
	int i;

	EnterCriticalSection(&lock);
	for (i = 0; i < (int)ARRAYSIZE(waiting); i++)
		if (waiting[i].who == l && waiting[i].call == call)
			waiting[i].who = NULL;
	LeaveCriticalSection(&lock);
}

static BOOLEAN get_result(int p, u64 call, void *data, int size, int id, BOOLEAN *failed)
{
	struct there_result r = {0, p, call, data, size, id, failed};

	return THERE(steamclient_Steam_GetAPICallResult, &r) && r.answer;
}

/* a message, in the form for Windows' side: its data is kept until the next one */
static void *message_data;

static BOOLEAN get_message(int p, struct message *m)
{
	int ignored;
	struct there_get g = {0, p, 0, m, &ignored};
	struct there_receive r;

	if (!p || !library)
		return 0;
	do_work();
	if (!THERE(steamclient_Steam_BGetCallback, &g) || !g.answer || !(m->data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, m->size + 1)))
		return 0;
	message_data = m->data;
	r.cookie = g.cookie;
	r.message = m;
	THERE(steamclient_callback_message_receive, &r);
	do_work();
	return 1;
}

static void free_message(int p)
{
	struct there_free f = {0, p};

	HeapFree(GetProcessHeap(), 0, message_data);
	message_data = NULL;
	if (p && library)
		THERE(steamclient_Steam_FreeLastCallback, &f);
}

static void give_answer(struct completed *c)
{
	BOOLEAN failed = 0;
	struct listener *l;
	void *data;
	int i;

	for (i = 0; i < (int)ARRAYSIZE(waiting); i++) {
		if (!(l = waiting[i].who) || waiting[i].call != c->call)
			continue;
		waiting[i].who = NULL;
		data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, c->size + 1);
		if (data && get_result(pipe, c->call, data, c->size, c->id, &failed))
			l->functions->answer(l, data, failed, c->call);
		HeapFree(GetProcessHeap(), 0, data);
	}
}

API void SteamAPI_ManualDispatch_RunFrame(int p)
{
	if (p && p == pipe)
		ask(utils, "SteamAPI_ISteamUtils_RunFrame", 0, 0, 0);
}

API void SteamAPI_RunCallbacks(void)
{
	struct message m;
	struct listener *l;
	int i;

	SteamAPI_ManualDispatch_RunFrame(pipe);
	while (pipe && get_message(pipe, &m)) {
		if (m.id == CALL_COMPLETED)
			give_answer(m.data);
		for (i = 0; i < (int)ARRAYSIZE(listeners); i++)
			if ((l = listeners[i]) && l->id == m.id && !(l->flags & GAME_SERVER))
				l->functions->callback(l, m.data);
		free_message(pipe);
	}
}

/* Steamworks.NET's way since 2023: it asks for each message itself */
API void SteamAPI_ManualDispatch_Init(void) {}
API BOOLEAN SteamAPI_ManualDispatch_GetNextCallback(int p, struct message *m) { return get_message(p, m); }
API void SteamAPI_ManualDispatch_FreeLastCallback(int p) { free_message(p); }
API BOOLEAN SteamAPI_ManualDispatch_GetAPICallResult(int p, u64 call, void *data, int size, int id, BOOLEAN *failed)
{
	return library && get_result(p, call, data, size, id, failed);
}

API void SteamAPI_ReleaseCurrentThreadMemory(void)
{
	int exit = 0;

	if (library)
		THERE(steamclient_Steam_ReleaseThreadLocalMemory, &exit);
}

/* --- small structures, which steam_api.dll fills by itself --------------------------------------------------------- */

struct identity { int type, size; union { u64 steam; char bytes[128]; }; }; /* SteamNetworkingIdentity */
enum { IS_STEAM_ID = 16 };

API void SteamAPI_SteamNetworkingIdentity_Clear(struct identity *i) { ZeroMemory(i, sizeof(*i)); }
API BOOLEAN SteamAPI_SteamNetworkingIdentity_IsInvalid(struct identity *i) { return !i->type; }
API void SteamAPI_SteamNetworkingIdentity_SetSteamID64(struct identity *i, u64 id)
{
	ZeroMemory(i, sizeof(*i));
	i->type = IS_STEAM_ID;
	i->size = sizeof(id);
	i->steam = id;
}
API void SteamAPI_SteamNetworkingIdentity_SetSteamID(struct identity *i, u64 id) { SteamAPI_SteamNetworkingIdentity_SetSteamID64(i, id); }
API u64 SteamAPI_SteamNetworkingIdentity_GetSteamID64(struct identity *i) { return i->type == IS_STEAM_ID ? i->steam : 0; }
API u64 SteamAPI_SteamNetworkingIdentity_GetSteamID(struct identity *i) { return SteamAPI_SteamNetworkingIdentity_GetSteamID64(i); }

/* --- not here: said, and "no" ------------------------------------------------------------------------------------- */

/* a program of its own that others play on, crash reports to Valve, and what only the newer ways of playing together use */
#define NOT_HERE(name) \
	API u64 name(void) \
	{ \
		static int told; \
		if (!told++) \
			say("steam: " #name ": not here"); \
		return 0; \
	}
NOT_HERE(SteamGameServerClient)
NOT_HERE(SteamGameServer_BSecure)
NOT_HERE(SteamGameServer_GetHSteamPipe)
NOT_HERE(SteamGameServer_GetHSteamUser)
NOT_HERE(SteamGameServer_GetSteamID)
NOT_HERE(SteamGameServer_ReleaseCurrentThreadMemory)
NOT_HERE(SteamGameServer_RunCallbacks)
NOT_HERE(SteamGameServer_Shutdown)
NOT_HERE(SteamInternal_FindOrCreateGameServerInterface)
NOT_HERE(SteamAPI_SetBreakpadAppID)
NOT_HERE(SteamAPI_SetMiniDumpComment)
NOT_HERE(SteamAPI_SetTryCatchCallbacks)
NOT_HERE(SteamAPI_UseBreakpadCrashHandler)
NOT_HERE(SteamAPI_WriteMiniDump)
NOT_HERE(SteamAPI_SteamNetworkingMessage_t_Release)
NOT_HERE(SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess)
NOT_HERE(SteamAPI_ISteamNetworkingUtils_IsFakeIPv4)
NOT_HERE(SteamAPI_ISteamNetworkingConnectionSignaling_Release)
NOT_HERE(SteamAPI_ISteamNetworkingConnectionSignaling_SendSignal)
NOT_HERE(SteamAPI_ISteamNetworkingSignalingRecvContext_OnConnectRequest)
NOT_HERE(SteamAPI_ISteamNetworkingSignalingRecvContext_SendRejectionSignal)
#define ADDRESS(name) NOT_HERE(SteamAPI_SteamNetworkingIPAddr_##name)
ADDRESS(Clear) ADDRESS(GetFakeIPType) ADDRESS(GetIPv4) ADDRESS(IsEqualTo) ADDRESS(IsFakeIP) ADDRESS(IsIPv4) ADDRESS(IsIPv6AllZeros) ADDRESS(IsLocalHost)
ADDRESS(ParseString) ADDRESS(SetIPv4) ADDRESS(SetIPv6) ADDRESS(SetIPv6LocalHost) ADDRESS(ToString)
#define IDENTITY(name) NOT_HERE(SteamAPI_SteamNetworkingIdentity_##name)
IDENTITY(GetFakeIPType) IDENTITY(GetGenericBytes) IDENTITY(GetGenericString) IDENTITY(GetIPAddr) IDENTITY(GetIPv4) IDENTITY(GetPSNID) IDENTITY(GetStadiaID)
IDENTITY(GetXboxPairwiseID) IDENTITY(IsEqualTo) IDENTITY(IsFakeIP) IDENTITY(IsLocalHost) IDENTITY(ParseString) IDENTITY(SetGenericBytes) IDENTITY(SetGenericString)
IDENTITY(SetIPAddr) IDENTITY(SetIPv4Addr) IDENTITY(SetLocalHost) IDENTITY(SetPSNID) IDENTITY(SetStadiaID) IDENTITY(SetXboxPairwiseID) IDENTITY(ToString)

API int SteamInternal_GameServer_Init_V2(unsigned ip, unsigned short port, unsigned short query, int mode, const char *version, const char *checked, char *message)
{
	return fail(message, FAILED_GENERIC, "Hosting a server through Steam is not possible with this steam_api.dll.");
}

BOOL WINAPI DllMainCRTStartup(HINSTANCE self, DWORD why, void *x)
{
	if (why == DLL_PROCESS_ATTACH)
		InitializeCriticalSection(&lock);
	return TRUE;
}
