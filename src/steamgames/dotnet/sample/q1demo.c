/* q1demo.dll: stands for a game's native library, steam_api.dll for one. x86 beside the game, arm64 in q1clr's folder of stand-ins */
#ifdef __aarch64__
#define MACHINE 0xaa64
#else
#define MACHINE 0x14c
#endif
typedef struct {
	unsigned char a;
	__declspec(align(8)) unsigned long long id;
	int n;
	const char *name;
} info;

__declspec(dllexport) int demo_arch(void)
{
	return MACHINE;
}

__declspec(dllexport) int demo_call(int (*back)(int), int v)
{
	return back(v);
}

__declspec(dllexport) void demo_fill(info *i)
{
	i->a = 3;
	i->id = 76500000000000000ull;
	i->n = 5;
	i->name = "a name";
}

int __stdcall DllMainCRTStartup(void *a, unsigned b, void *c)
{
	return 1;
}
