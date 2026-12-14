// lagvr.cpp [SECONDS [BASE_MS [SEED [DETAIL [CTL]]]]]: a badly behaved SteamVR game for the stream stall test (docs/streaming.md,
// "Stalls with a lagging game"), so the stalls the user gets in a heavy VRChat world can be made on the table without
// anyone wearing the headset. Runs on the PC as a scene application while a Steam Link VR session runs.
//
// What it does, after what VRChat did in the runs of 2026-12-06/07 (28-40 new frames a second, hitches, the GPU
// loaded so that NVENC's frames took 39-57 ms instead of 15-20):
// - every frame a full-screen procedural picture, game-like (smooth shapes, a few moving edges: frames of a game's
//   size), drawn as many passes as needed for BASE_MS of GPU time (25 by default: ~35 fps once SteamVR reprojects), measured with
//   D3D11 timestamp queries and held by a controller;
// - every 1.5-4 s one hitch, drawn at random: a GPU spike (one frame of 60-200 ms of GPU work, in ~5 ms draws, as a
//   heavy scene would), a CPU hitch (100-600 ms without a frame, a garbage collection), or a burst (10-40 frames at
//   2-3 x BASE_MS);
// - every 25-50 s a freeze of 1-3 s (a world loading);
// - DETAIL (0 by default, 0..1): that share of the picture's width covered with fixed fine noise (screen-locked), so
//   keyframes are as big as a heavy world's (VRChat's reached 790 KB on 2026-12-08) while the frames after them stay
//   small (the noise does not change);
// - CTL (lagvr.ctl in the current folder by default): a control file read again each time it is written, so a bench can
//   change the load while it runs and make the events it needs when it needs them. Tokens, in any order:
//   "hitches 0|1" (the random hitches and freezes off or on), "base MS", "detail X", "live X" (that share of the
//   width covered with fine noise that changes every frame, so the frames after a keyframe are big too: a heavy world
//   at a low frame rate, where the PC's encoder fills its bitrate with 500-850 KB P frames at ~25 fps, 2026-12-13),
//   and events done once per write:
//   "spike MS" (one frame of MS of GPU work), "hitch MS" (no frame for MS), "freeze MS", "burst FRAMES FACTOR", "quit".
// Logs one line per event to stdout, with the time of day, so the headset's stall records and the PC's vrlink logs
// can be matched to it.
//
// No Valve header: openvr_api.dll is loaded from SteamVR and its C function tables (IVRSystem_026,
// IVRCompositor_029 of the OpenVR SDK 2.15.6) are called by index.
// Build (x64 Developer prompt of Visual Studio):
//   cl /O2 /EHsc lagvr.cpp d3d11.lib dxgi.lib d3dcompiler.lib
// Test tool.
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>

struct M34 {
	float m[3][4];
};
struct V3 {
	float v[3];
};
struct Pose {
	M34 m;
	V3 vel, ang;
	int result;
	bool valid, connected;
};
struct Tex {
	void *handle;
	int type, colorspace;
};
struct Bounds {
	float umin, vmin, umax, vmax;
};

typedef intptr_t(__cdecl *InitFn)(int *, int);
typedef void *(__cdecl *IfaceFn)(const char *, int *);
typedef void(__cdecl *ShutFn)(void);
typedef void(__cdecl *RecSizeFn)(uint32_t *, uint32_t *);
typedef int(__cdecl *WaitFn)(Pose *, uint32_t, Pose *, uint32_t);
typedef int(__cdecl *SubmitFn)(int, Tex *, Bounds *, int);

static void *table(IfaceFn get, const char *name)
{
	char full[64];
	snprintf(full, sizeof full, "FnTable:%s", name);
	int e = 0;
	void *p = get(full, &e);
	if (!p || e) {
		fprintf(stderr, "no %s (%d)\n", name, e);
		exit(1);
	}
	return p;
}

static void stamp(const char *fmt, ...)
{
	SYSTEMTIME t;
	GetLocalTime(&t);
	printf("%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
	va_list a;
	va_start(a, fmt);
	vprintf(fmt, a);
	va_end(a);
	putchar('\n');
	fflush(stdout);
}

static const char *SHADER = R"(
cbuffer K : register(b0) { float time; float yaw; float pitch; float loops; float detail; float live; float2 pad; };
float4 vs(uint id : SV_VertexID) : SV_Position {
	float2 p = float2((id << 1) & 2, id & 2);
	return float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1); // clockwise: the front face
}
float h(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float n(float2 p) {
	float2 i = floor(p), f = frac(p);
	f = f * f * (3 - 2 * f);
	return lerp(lerp(h(i), h(i + float2(1, 0)), f.x), lerp(h(i + float2(0, 1)), h(i + 1), f.x), f.y);
}
float4 ps(float4 pos : SV_Position) : SV_Target {
	// a game-like picture: smooth large shapes and a few sharp moving edges, world-locked-ish (it scrolls with the
	// head), so the encoder's frames are the size of a game's (a picture of fine noise made frames of 650-800 KB,
	// beyond what the link carries at 72 fps; VRChat's were 100-250 KB)
	float2 p = pos.xy / 256 + float2(yaw * 10, pitch * 10);
	float3 c = 0;
	float a = 0.5, sum = 0;
	[loop] for (int i = 0; i < (int)loops; i++) {
		float2 q = p * (1 + i * 0.37) + time * float2(0.15 + i * 0.03, 0.08);
		c += a * float3(n(q), n(q + 17.3), n(q * 1.9 + 5.1));
		sum += a;
		a *= 0.6;
	}
	c /= sum;
	float bars = step(0.5, frac(pos.x / 240 + yaw * 20 + time * 0.25)) * step(0.7, frac(pos.y / 300 + pitch * 20));
	if (frac(pos.x / 2048) < detail) // bands of noise, screen-locked: the same in every frame
		c = float3(h(pos.xy), h(pos.xy + 31.7), h(pos.xy + 77.1));
	else if (frac(pos.x / 2048 + 0.5) < live) { // bands of noise that change every frame
		float2 q = pos.xy + frac(time * 7.31) * 911.3;
		c = float3(h(q), h(q + 31.7), h(q + 77.1));
	}
	return float4(c * 0.8 + bars * 0.15, 1);
}
)";

int main(int argc, char **argv)
{
	double seconds = argc > 1 ? atof(argv[1]) : 600;
	double base_ms = argc > 2 ? atof(argv[2]) : 25;
	unsigned seed = argc > 3 ? (unsigned)atoi(argv[3]) : (unsigned)time(NULL);
	float detail = argc > 4 ? (float)atof(argv[4]) : 0, live = 0;
	const char *ctl = argc > 5 ? argv[5] : "lagvr.ctl";
	srand(seed);
	setvbuf(stdout, NULL, _IOLBF, 4096);

	HMODULE dll = LoadLibraryA("C:\\Program Files (x86)\\Steam\\steamapps\\common\\SteamVR\\bin\\win64\\openvr_api.dll");
	if (!dll) {
		fprintf(stderr, "no openvr_api.dll\n");
		return 1;
	}
	InitFn init = (InitFn)GetProcAddress(dll, "VR_InitInternal");
	IfaceFn get = (IfaceFn)GetProcAddress(dll, "VR_GetGenericInterface");
	ShutFn shut = (ShutFn)GetProcAddress(dll, "VR_ShutdownInternal");
	int err = 0;
	init(&err, 1); // VRApplication_Scene
	if (err) {
		fprintf(stderr, "VR_InitInternal %d\n", err);
		return 1;
	}
	void **sys = (void **)table(get, "IVRSystem_026");
	void **comp = (void **)table(get, "IVRCompositor_029");
	RecSizeFn recsize = (RecSizeFn)sys[0];
	WaitFn wait = (WaitFn)comp[2];
	SubmitFn submit = (SubmitFn)comp[6];
	uint32_t w = 0, h = 0;
	recsize(&w, &h);
	stamp("lagvr: %u x %u per eye, base %.0f ms, seed %u, %.0f s, detail %.2f", w, h, base_ms, seed, seconds, detail);

	// the adapter with the most video memory (the one that renders for SteamVR on a desktop)
	IDXGIFactory1 *fac = NULL;
	CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&fac);
	IDXGIAdapter1 *best = NULL, *ad = NULL;
	SIZE_T bestmem = 0;
	for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; i++) {
		DXGI_ADAPTER_DESC1 d;
		ad->GetDesc1(&d);
		if (d.DedicatedVideoMemory > bestmem) {
			bestmem = d.DedicatedVideoMemory;
			if (best)
				best->Release();
			best = ad;
		} else
			ad->Release();
	}
	ID3D11Device *dev = NULL;
	ID3D11DeviceContext *ctx = NULL;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	if (FAILED(D3D11CreateDevice(best, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &dev, NULL,
				     &ctx))) {
		fprintf(stderr, "D3D11CreateDevice\n");
		return 1;
	}

	D3D11_TEXTURE2D_DESC td = {};
	td.Width = w * 2;
	td.Height = h;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.SampleDesc.Count = 1;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	ID3D11Texture2D *rt = NULL;
	dev->CreateTexture2D(&td, NULL, &rt);
	ID3D11RenderTargetView *rtv = NULL;
	dev->CreateRenderTargetView(rt, NULL, &rtv);

	ID3DBlob *vsb = NULL, *psb = NULL, *eb = NULL;
	if (FAILED(D3DCompile(SHADER, strlen(SHADER), NULL, NULL, NULL, "vs", "vs_5_0", 0, 0, &vsb, &eb)) ||
	    FAILED(D3DCompile(SHADER, strlen(SHADER), NULL, NULL, NULL, "ps", "ps_5_0", 0, 0, &psb, &eb))) {
		fprintf(stderr, "shader: %s\n", eb ? (char *)eb->GetBufferPointer() : "?");
		return 1;
	}
	ID3D11VertexShader *vs = NULL;
	ID3D11PixelShader *ps = NULL;
	dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), NULL, &vs);
	dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), NULL, &ps);
	D3D11_BUFFER_DESC bd = {32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
	ID3D11Buffer *cb = NULL;
	dev->CreateBuffer(&bd, NULL, &cb);

	// GPU time per frame: a ring of timestamp queries, read back without waiting
	enum { RING = 6 };
	ID3D11Query *qd[RING], *q0[RING], *q1[RING];
	int qdraws[RING] = {0};
	for (int i = 0; i < RING; i++) {
		D3D11_QUERY_DESC d = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
		dev->CreateQuery(&d, &qd[i]);
		d.Query = D3D11_QUERY_TIMESTAMP;
		dev->CreateQuery(&d, &q0[i]);
		dev->CreateQuery(&d, &q1[i]);
	}

	const float LOOPS = 6; // one pass's cost; passes are added until the frame costs what it should
	double ms_per_pass = 1.0; // learnt from the queries
	LARGE_INTEGER freq, t0, tn;
	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&t0);
	auto now = [&]() {
		QueryPerformanceCounter(&tn);
		return (double)(tn.QuadPart - t0.QuadPart) / freq.QuadPart;
	};
	auto rnd = [](double a, double b) { return a + (b - a) * rand() / (double)RAND_MAX; };
	double next_hitch = rnd(1.5, 4), next_freeze = rnd(25, 50);
	int burst_left = 0;
	double burst_x = 1;
	uint64_t frame = 0, submitted = 0, lastrep_frames = 0;
	double lastrep = 0, gpu_sum = 0;
	int gpu_n = 0;
	Pose poses[16];
	bool hitches = true;
	FILETIME ctl_time = {0, 0};
	double ctl_check = 0;

	while (now() < seconds) {
		double t = now();
		if (wait(poses, 16, NULL, 0) != 0) {
			Sleep(10);
			continue;
		}
		double target = base_ms;
		// the control file, when it was written since the last look (4 looks a second)
		if (t - ctl_check >= 0.25) {
			ctl_check = t;
			WIN32_FILE_ATTRIBUTE_DATA fa;
			FILE *f;
			if (GetFileAttributesExA(ctl, GetFileExInfoStandard, &fa) &&
			    CompareFileTime(&fa.ftLastWriteTime, &ctl_time) != 0 && (f = fopen(ctl, "r"))) {
				ctl_time = fa.ftLastWriteTime;
				char key[32];
				double v;
				while (fscanf(f, "%31s", key) == 1) {
					if (!strcmp(key, "quit")) {
						stamp("ctl: quit");
						seconds = 0;
					} else if (fscanf(f, "%lf", &v) != 1)
						break;
					else if (!strcmp(key, "hitches")) {
						hitches = v != 0;
						next_hitch = now() + rnd(1.5, 4);
						next_freeze = now() + rnd(25, 50);
						stamp("ctl: hitches %d", (int)hitches);
					} else if (!strcmp(key, "base")) {
						base_ms = v;
						stamp("ctl: base %.0f ms", v);
					} else if (!strcmp(key, "live")) {
						live = (float)v;
						stamp("ctl: live %.2f", v);
					} else if (!strcmp(key, "detail")) {
						detail = (float)v;
						stamp("ctl: detail %.2f", v);
					} else if (!strcmp(key, "spike")) {
						target = v;
						stamp("ctl: gpu spike %.0f ms", v);
					} else if (!strcmp(key, "hitch") || !strcmp(key, "freeze")) {
						stamp("ctl: %s %.0f ms", key, v);
						Sleep((DWORD)v);
					} else if (!strcmp(key, "burst")) {
						double x = 2;
						fscanf(f, "%lf", &x);
						burst_left = (int)v;
						burst_x = x;
						stamp("ctl: burst %d frames x %.1f", burst_left, burst_x);
					}
				}
				fclose(f);
			}
		}
		if (!hitches) {
		} else if (t >= next_freeze) {
			int ms = (int)rnd(1000, 3000);
			stamp("freeze %d ms", ms);
			Sleep(ms);
			next_freeze = now() + rnd(25, 50);
			next_hitch = now() + rnd(1.5, 4);
		} else if (t >= next_hitch) {
			int kind = rand() % 3;
			if (kind == 0) {
				target = rnd(60, 200);
				stamp("gpu spike %.0f ms", target);
			} else if (kind == 1) {
				int ms = (int)rnd(100, 600);
				stamp("cpu hitch %d ms", ms);
				Sleep(ms);
			} else {
				burst_left = (int)rnd(10, 40);
				burst_x = rnd(2, 3);
				stamp("burst %d frames x %.1f", burst_left, burst_x);
			}
			next_hitch = now() + rnd(1.5, 4);
		}
		if (burst_left > 0) {
			burst_left--;
			target = base_ms * burst_x;
		}

		// read back the oldest query of the ring, if done
		int slot = (int)(frame % RING);
		if (frame >= RING) {
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj;
			UINT64 a, b;
			if (ctx->GetData(qd[slot], &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
			    ctx->GetData(q0[slot], &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
			    ctx->GetData(q1[slot], &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint &&
			    qdraws[slot] > 0) {
				double ms = (double)(b - a) * 1000.0 / dj.Frequency;
				ms_per_pass = 0.8 * ms_per_pass + 0.2 * (ms / qdraws[slot]);
				gpu_sum += ms;
				gpu_n++;
			}
		}
		int passes = (int)(target / ms_per_pass + 0.5);
		if (passes < 1)
			passes = 1;
		if (passes > 4000)
			passes = 4000;

		M34 &m = poses[0].m;
		float k[8] = {(float)t, atan2f(m.m[0][2], m.m[2][2]), asinf(fmaxf(-1, fminf(1, m.m[1][2]))), LOOPS, detail, live};
		ctx->UpdateSubresource(cb, 0, NULL, k, 0, 0);
		ctx->Begin(qd[slot]);
		ctx->End(q0[slot]);
		D3D11_VIEWPORT vp = {0, 0, (float)(w * 2), (float)h, 0, 1};
		ctx->RSSetViewports(1, &vp);
		ctx->OMSetRenderTargets(1, &rtv, NULL);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->IASetInputLayout(NULL);
		ctx->VSSetShader(vs, NULL, 0);
		ctx->PSSetShader(ps, NULL, 0);
		ctx->PSSetConstantBuffers(0, 1, &cb);
		for (int i = 0; i < passes; i++)
			ctx->Draw(3, 0);
		ctx->End(q1[slot]);
		ctx->End(qd[slot]);
		qdraws[slot] = passes;

		Tex tex = {rt, 0 /* DirectX */, 0 /* auto */};
		Bounds l = {0, 0, 0.5f, 1}, r = {0.5f, 0, 1, 1};
		submit(0, &tex, &l, 0);
		submit(1, &tex, &r, 0);
		ctx->Flush();
		frame++;
		submitted++;

		if (t - lastrep >= 10) {
			stamp("%.1f fps, gpu %.1f ms/frame, %.2f ms/pass", (submitted - lastrep_frames) / (t - lastrep),
			      gpu_n ? gpu_sum / gpu_n : 0, ms_per_pass);
			lastrep = t;
			lastrep_frames = submitted;
			gpu_sum = 0;
			gpu_n = 0;
		}
	}
	stamp("lagvr: done, %llu frames", (unsigned long long)submitted);
	shut();
	return 0;
}
