// quest1_ovrplatform: LibOVRPlatformImpl64_1.dll and LibOVRPlatformImpl32_1.dll, which Meta's own signed LibOVRPlatform64_1.dll and
// LibOVRPlatform32_1.dll pass every call on to (docs/meta-pc-games.md): the few questions that a PC game of Meta's store asks at its start.
// Whether the game is owned is asked of Meta itself, each time, with the player's own sign-in (metapc-run.c, which keeps no answer). There is no way
// here to say "yes" without that: no sign-in, no network, another game's number or no metapc-run is "no". Who plays is a number, asked the same way.
// What is not there (friends, achievements, purchases, multiplayer) is answered with an error, as on a PC without a connection.
// Written from the names and numbers that a game's own files show; nothing copied.
#include <winsock2.h>
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define OVR __declspec(dllexport)

typedef uint64_t ovrRequest;
typedef int yes_no; // a bool of one byte in Meta's header, but C# (Unity's games) reads four: what the other three held made an error of a "yes" (Epic Fun)
enum { M_INIT = 0x6DA7BA8F, M_ENTITLED = 0x186B58B1, M_USER = 0x436F345D };
struct message { struct message *next; ovrRequest id; uint32_t type; int code, http; const char *error; uint64_t user; };
static struct message *first, **last = &first;
static SRWLOCK lock = SRWLOCK_INIT;
static LONG ids;
static char app[32];

//! For whoever looks why a game does not run: Proton's own log has it (PROTON_LOG=1). Never the account's number
static void note(const char *f, ...)
{
	char line[256] = "Meta PC games, account: ";
	const size_t n = strlen(line);
	va_list a;
	va_start(a, f);
	vsnprintf(line + n, sizeof(line) - n, f, a);
	va_end(a);
	OutputDebugStringA(line);
}

static void put(ovrRequest id, uint32_t type, int code, int http, const char *error, uint64_t user)
{
	struct message *m = calloc(1, sizeof(*m));
	if (!m)
		return;
	m->id = id, m->type = type, m->code = code, m->http = http, m->error = error, m->user = user;
	AcquireSRWLockExclusive(&lock);
	*last = m, last = &m->next;
	ReleaseSRWLockExclusive(&lock);
}

//! One question to metapc-run, and its line
static void question(const char *ask, char *line, int size)
{
	char port[16];
	WSADATA w;
	line[0] = 0;
	if (!app[0] || !GetEnvironmentVariableA("QUEST1_METAPC_ASK", port, sizeof(port)) || WSAStartup(MAKEWORD(2, 2), &w))
		return;
	SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((u_short)atoi(port)), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	DWORD ms = 40000;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
	if (s != INVALID_SOCKET && !connect(s, (struct sockaddr *)&a, sizeof(a))) {
		const int n = (int)strlen(ask);
		int got = 0, k;
		if (send(s, ask, n, 0) == n)
			while (got < size - 1 && (k = recv(s, line + got, size - 1 - got, 0)) > 0)
				got += k;
		line[got] = 0;
	}
	if (s != INVALID_SOCKET)
		closesocket(s);
	WSACleanup();
}
//! 1: Meta says this account owns it; 0: it says no; -1: nobody could be asked
static int owned(void)
{
	char ask[48], line[64];
	snprintf(ask, sizeof(ask), "owned %s\n", app);
	question(ask, line, sizeof(line));
	return !strncmp(line, "yes\n", 4) ? 1 : !strncmp(line, "no\n", 3) ? 0 : -1;
}
static uint64_t me; // the player's number, once Meta has told it
static DWORD WINAPI ask_who(void *id)
{
	char line[64];
	question("who\n", line, sizeof(line));
	const uint64_t u = strtoull(line, NULL, 10);
	note("who plays? Meta: %s", u ? "told" : "could not be asked");
	if (u)
		me = u;
	put((ovrRequest)(uintptr_t)id, M_USER, u ? 0 : 2, u ? 0 : 503, u ? NULL : "Meta could not be asked", u);
	return 0;
}
static DWORD WINAPI ask(void *id)
{
	const int r = owned();
	note("is it owned? Meta: %s", r > 0 ? "yes" : r ? "could not be asked" : "no");
	put((ovrRequest)(uintptr_t)id, M_ENTITLED, r > 0 ? 0 : r ? 2 : 1, r > 0 ? 0 : r ? 503 : 403, r > 0 ? NULL : r ? "Meta could not be asked" : "This account does not own the game", 0);
	return 0;
}

static int begin(const char *id)
{
	size_t n = 0;
	while (id && id[n] >= '0' && id[n] <= '9')
		n++;
	if (!n || n >= sizeof(app) || id[n])
		return 0;
	memcpy(app, id, n + 1);
	note("game %s", app);
	return 1;
}
OVR yes_no ovr_UnityInitWrapperWindows(const char *id, void *log) { (void)log; return begin(id); }
OVR ovrRequest ovr_UnityInitWrapperWindowsAsynchronous(const char *id, void *log)
{
	(void)log;
	const ovrRequest r = (ovrRequest)InterlockedIncrement(&ids);
	const int ok = begin(id);
	put(r, M_INIT, ok ? 0 : 1, 0, ok ? NULL : "not a game's number", 0);
	return r;
}
OVR void ovr_UnityInitGlobals(void *log) { (void)log; }
OVR void ovr_UnityResetTestPlatform(void) { }
OVR int ovr_PlatformInitializeWindows(const char *id) { return begin(id) ? 0 : -1; }
OVR int ovr_PlatformInitializeWindowsEx(const char *id, int product, int major) { (void)product, (void)major; return begin(id) ? 0 : -1; }
OVR ovrRequest ovr_PlatformInitializeWindowsAsynchronous(const char *id) { return ovr_UnityInitWrapperWindowsAsynchronous(id, NULL); }
OVR ovrRequest ovr_PlatformInitializeWindowsAsynchronousEx(const char *id, int product, int major) { (void)product, (void)major; return ovr_UnityInitWrapperWindowsAsynchronous(id, NULL); }
OVR int ovr_PlatformInitializeUnityWindows(const char *id) { return begin(id) ? 0 : -1; }
OVR int ovr_PlatformInitializeUnrealWindows(const char *id) { return begin(id) ? 0 : -1; }
OVR ovrRequest ovr_PlatformInitializeUnityWindowsAsynchronous(const char *id) { return ovr_UnityInitWrapperWindowsAsynchronous(id, NULL); }
//! The old question that waits for its answer: 1 only after Meta's own yes
OVR yes_no ovr_IsEntitled(void)
{
	const int r = owned();
	note("is it owned (the old way)? Meta: %s", r > 0 ? "yes" : r ? "could not be asked" : "no");
	return r > 0;
}
OVR yes_no ovr_IsPlatformInitialized(void) { return app[0] != 0; }

OVR ovrRequest ovr_Entitlement_GetIsViewerEntitled(void)
{
	const ovrRequest r = (ovrRequest)InterlockedIncrement(&ids);
	HANDLE t = CreateThread(NULL, 0, ask, (void *)(uintptr_t)r, 0, NULL);
	if (t)
		CloseHandle(t);
	else
		put(r, M_ENTITLED, 2, 503, "Meta could not be asked", 0);
	return r;
}
static ovrRequest none(uint32_t type, const char *what)
{
	const ovrRequest r = (ovrRequest)InterlockedIncrement(&ids);
	note("%s: there is none", what);
	put(r, type, 100, 503, "Not available", 0);
	return r;
}
#define NONE(name, type) OVR ovrRequest name(void) { return none(type, #name); }
OVR ovrRequest ovr_User_GetLoggedInUser(void)
{
	const ovrRequest r = (ovrRequest)InterlockedIncrement(&ids);
	HANDLE t = CreateThread(NULL, 0, ask_who, (void *)(uintptr_t)r, 0, NULL);
	if (t)
		CloseHandle(t);
	else
		put(r, M_USER, 2, 503, "Meta could not be asked", 0);
	return r;
}
NONE(ovr_User_GetLoggedInUserFriends, 0x587C2A8D)
NONE(ovr_User_GetLoggedInUserFriendsAndRooms, 0x5E870B87)
NONE(ovr_Achievements_GetAllDefinitions, 0x3D3458D)
NONE(ovr_Achievements_GetAllProgress, 0x4F9FDE1D)
OVR ovrRequest ovr_Achievements_Unlock(const char *name) { (void)name; return none(0x593CCBDD, "ovr_Achievements_Unlock"); }
OVR ovrRequest ovr_Achievements_AddCount(const char *name, uint64_t n) { (void)name, (void)n; return none(0x3E76231, "ovr_Achievements_AddCount"); }
OVR ovrRequest ovr_Achievements_AddFields(const char *name, const char *bits) { (void)name, (void)bits; return none(0x14AA2129, "ovr_Achievements_AddFields"); }
OVR ovrRequest ovr_Achievements_GetDefinitionsByName(const char **names, int n) { (void)names, (void)n; return none(0x629101BC, "ovr_Achievements_GetDefinitionsByName"); }
OVR ovrRequest ovr_Achievements_GetProgressByName(const char **names, int n) { (void)names, (void)n; return none(0x152663B1, "ovr_Achievements_GetProgressByName"); }
OVR ovrRequest ovr_Leaderboard_GetEntries(const char *name, int limit, int filter, int start) { (void)name, (void)limit, (void)filter, (void)start; return none(0x5DB3474C, "ovr_Leaderboard_GetEntries"); }
OVR ovrRequest ovr_Leaderboard_GetNextEntries(const void *list) { (void)list; return none(0x4E207CD9, "ovr_Leaderboard_GetNextEntries"); }
OVR ovrRequest ovr_Leaderboard_GetPreviousEntries(const void *list) { (void)list; return none(0x4901DAC0, "ovr_Leaderboard_GetPreviousEntries"); }
OVR ovrRequest ovr_Leaderboard_WriteEntry(const char *name, int64_t score, const void *extra, unsigned n, char force)
{
	(void)name, (void)score, (void)extra, (void)n, (void)force;
	return none(0x117FC8FE, "ovr_Leaderboard_WriteEntry");
}
OVR ovrRequest ovr_User_Get(uint64_t id) { (void)id; return none(0x6BCF9E47, "ovr_User_Get"); }
NONE(ovr_User_GetAccessToken, 0x6A85ABE)
NONE(ovr_User_GetUserProof, 0x22810483)
// What an answer would hold. No such answer is ever given (above), but a game looks these up at its start and may stop without them.
#define EMPTY(type, name, value) OVR type name(const void *of) { (void)of; return value; }
EMPTY(const void *, ovr_Message_GetAchievementDefinitionArray, NULL)
EMPTY(const void *, ovr_Message_GetAchievementProgressArray, NULL)
EMPTY(const void *, ovr_Message_GetLeaderboardEntryArray, NULL)
// the message itself stands for its user: a number, and no name
OVR const struct message *ovr_Message_GetUser(const struct message *m) { return m->user ? m : NULL; }
EMPTY(const void *, ovr_Message_GetUserArray, NULL)
EMPTY(const void *, ovr_Message_GetUserProof, NULL)
EMPTY(const void *, ovr_LeaderboardEntry_GetUser, NULL)
EMPTY(size_t, ovr_AchievementDefinitionArray_GetSize, 0)
EMPTY(size_t, ovr_AchievementProgressArray_GetSize, 0)
EMPTY(size_t, ovr_LeaderboardEntryArray_GetSize, 0)
EMPTY(size_t, ovr_UserArray_GetSize, 0)
OVR const void *ovr_AchievementDefinitionArray_GetElement(const void *of, size_t i) { (void)of, (void)i; return NULL; }
OVR const void *ovr_AchievementProgressArray_GetElement(const void *of, size_t i) { (void)of, (void)i; return NULL; }
OVR const void *ovr_LeaderboardEntryArray_GetElement(const void *of, size_t i) { (void)of, (void)i; return NULL; }
OVR const void *ovr_UserArray_GetElement(const void *of, size_t i) { (void)of, (void)i; return NULL; }
EMPTY(unsigned, ovr_AchievementDefinition_GetBitfieldLength, 0)
EMPTY(const char *, ovr_AchievementDefinition_GetName, "")
EMPTY(uint64_t, ovr_AchievementDefinition_GetTarget, 0)
EMPTY(int, ovr_AchievementDefinition_GetType, 0)
EMPTY(const char *, ovr_AchievementProgress_GetBitfield, "")
EMPTY(uint64_t, ovr_AchievementProgress_GetCount, 0)
EMPTY(yes_no, ovr_AchievementProgress_GetIsUnlocked, 0)
EMPTY(const char *, ovr_AchievementProgress_GetName, "")
EMPTY(uint64_t, ovr_AchievementProgress_GetUnlockTime, 0)
EMPTY(const char *, ovr_LeaderboardEntry_GetExtraData, "")
EMPTY(int, ovr_LeaderboardEntry_GetRank, 0)
EMPTY(int64_t, ovr_LeaderboardEntry_GetScore, 0)
EMPTY(uint64_t, ovr_LeaderboardEntry_GetTimestamp, 0)
EMPTY(const char *, ovr_UserProof_GetNonce, "")
OVR uint64_t ovr_User_GetID(const struct message *m) { return m ? m->user : 0; }
EMPTY(const char *, ovr_User_GetImageUrl, "")
EMPTY(const char *, ovr_User_GetInviteToken, "")
EMPTY(const char *, ovr_User_GetOculusID, "")
EMPTY(const char *, ovr_User_GetPresence, "")
OVR uint64_t ovr_GetLoggedInUserID(void) { return me; }
OVR const char *ovr_GetLoggedInUserLocale(void) { return "en_US"; }

OVR struct message *ovr_PopMessage(void)
{
	AcquireSRWLockExclusive(&lock);
	struct message *m = first;
	if (m && !(first = m->next))
		last = &first;
	ReleaseSRWLockExclusive(&lock);
	return m;
}
OVR void ovr_FreeMessage(struct message *m) { free(m); }
OVR uint32_t ovr_Message_GetType(const struct message *m) { return m->type; }
OVR ovrRequest ovr_Message_GetRequestID(const struct message *m) { return m->id; }
OVR yes_no ovr_Message_IsError(const struct message *m) { return m->error != NULL; }
OVR const struct message *ovr_Message_GetNativeMessage(const struct message *m) { return m; }
OVR const struct message *ovr_Message_GetError(const struct message *m) { return m; }
OVR const char *ovr_Message_GetString(const struct message *m) { return m->error ? m->error : ""; }
OVR const struct message *ovr_Message_GetPlatformInitialize(const struct message *m) { return m; }
OVR int ovr_PlatformInitialize_GetResult(const struct message *m) { return m->error ? -1 : 0; }
OVR int ovr_Error_GetCode(const struct message *m) { return m->code; }
OVR int ovr_Error_GetHttpCode(const struct message *m) { return m->http; }
OVR const char *ovr_Error_GetMessage(const struct message *m) { return m->error ? m->error : ""; }
OVR const char *ovr_Error_GetDisplayableMessage(const struct message *m) { return m->error ? m->error : ""; }
#include "quest1_ovrplatform_rest.h"
