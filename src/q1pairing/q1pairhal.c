// q1-pair-hal: pairs and unpairs Touch controllers through Meta's sensors HAL (docs/controller-pairing.md).
//
//   q1-pair-hal scan           one 16-hex id per controller advertising in pairing mode (none: no output)
//   q1-pair-hal pair <hex id>  pair that controller; exit 0 when the HAL says so
//   q1-pair-hal unpair <hex id>
//   q1-pair-hal paired         the paired controllers, read only (with --raw: the HAL's records in hex; with
//                              --serial: each id, then its serial number, "-" when the HAL has none: it knows it
//                              only while the controller is connected (personal data: never log it); its firmware's
//                              version; and the version that Meta's library asks for, "-" when it has that one)
//   q1-pair-hal watch <s>      a burst for Steam's page: for at most s seconds (or until SIGTERM) look for a
//                              controller in pairing mode every 0.5 s, pair the first one found, and stop; one line
//                              per attempt ("pair: result N").
//
// While the HAL's management client is held, the HAL stops both controllers' input ("MANAGEMENT_FORCE_STREAMING: Not
// enabled" in its log); disposing of the client (IDisposable::dispose) gives it back in ~1 s, and a client released
// without dispose() is logged as a leak [V 2026-12-18]. So every command disposes of its client before it exits, and
// q1pairing looks only in short bursts (src/q1pairing/q1pair_trigger.h): first, a new helper for each scan every 2 s
// made the controllers vanish and come back for as long as the page was open; then one helper held for the page's
// whole window left them off, page included.
//
// src/q1pairing (q1-pairing.service, Steam's "Add controllers" page) runs it. It talks to the HAL already running for the tracking (vendor.oculus.hardware.sensors@1.0-service) over
// /dev/hwbinder, in plain C (q1hidl.h): libsyncboss is never opened a second time, and the HAL does what its own
// pairing flow does around syncboss_input_pair (input stopped and started again).
//
// The calls (transaction codes from the BpHw* proxies of vendor.oculus.hardware.sensors@1.0.so, 2026-12-18):
//   hwservicemanager  android.hidl.manager@1.0::IServiceManager  1 get(fqName, instance) -> binder
//   IControllerProvider            1 getPairedControllers() -> vec<PairedControllerInfo, 448 bytes>
//                                  7 getManagementClient() -> IControllerManagementClient
//   IControllerManagementClient    1 dispose() (IDisposable's, with its descriptor)
//                                  2 getAdvertisingControllers() -> vec<AdvertisingControllerInfo, 48 bytes>
//                                  5 pairController(ControllerAddr) -> uint32 result
//                                  6 unpairController(ControllerAddr) -> uint32 result
// Never called: enterDMM / exitDMM / updateFirmware (the controller's firmware), nor anything on the controllers' radio.
// AdvertisingControllerInfo (the service fills it from syncboss_input_enumerate_advertising_devices): +0 type (u32),
// +8 address (u64, what pairController takes), +16 name (char[16]), +40 mask of the valid fields.
//
// Exit: 0 done, 1 the HAL refused or failed (its result is printed), 2 no HAL / binder error, 3 usage.
// Build (Holo, glibc, no other library): gcc -std=gnu11 -O2 -Wall -o q1-pair-hal q1pairhal.c
#include "q1hidl.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/android/binder.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <signal.h>
#include <time.h>
#include <sys/mman.h>
#include <unistd.h>

_Static_assert(sizeof(struct q1_flat_obj) == sizeof(struct flat_binder_object), "flat_binder_object");
_Static_assert(sizeof(struct q1_buf_obj) == sizeof(struct binder_buffer_object), "binder_buffer_object");
_Static_assert(Q1_TYPE_PTR == BINDER_TYPE_PTR && Q1_TYPE_HANDLE == BINDER_TYPE_HANDLE, "binder types");
_Static_assert(Q1_BUF_HAS_PARENT == BINDER_BUFFER_FLAG_HAS_PARENT, "HAS_PARENT");

#define SM_DESC "android.hidl.manager@1.0::IServiceManager"
#define PROVIDER_DESC "vendor.oculus.hardware.sensors@1.0::IControllerProvider"
#define MGMT_DESC "vendor.oculus.hardware.sensors@1.0::IControllerManagementClient"
#define DISPOSABLE_DESC "vendor.oculus.hardware.sensors@1.0::IDisposable"
#define ADV_SIZE 48
#define ADV_ADDR 8
#define PAIRED_SIZE 448
// PairedControllerInfo: +8 address, +0x18 serial number (char[16], libsyncboss's assembly_sn; seen 2026-12-23)
#define PAIRED_SERIAL 0x18
// +0x11 its firmware is not the one Meta's library asks for, +0x28 its version, +0xe8 the one asked for (char[64] each; read in the HAL, which copies
// them from syncboss_input_device_info, 2026-12-28)
#define PAIRED_FW_OTHER 0x11
#define PAIRED_FW 0x28
#define PAIRED_FW_EXPECTED 0xe8
enum { LIST_IDS, LIST_RAW, LIST_SERIAL };

static int bfd = -1;

static int bwr(void *wbuf, size_t wlen, void *rbuf, size_t rlen, size_t *rconsumed)
{
	struct binder_write_read b;
	memset(&b, 0, sizeof(b));
	b.write_buffer = (binder_uintptr_t)(uintptr_t)wbuf;
	b.write_size = wlen;
	b.read_buffer = (binder_uintptr_t)(uintptr_t)rbuf;
	b.read_size = rlen;
	while (ioctl(bfd, BINDER_WRITE_READ, &b) < 0)
		if (errno != EINTR)
			return -1;
	if (rconsumed)
		*rconsumed = b.read_consumed;
	return 0;
}

static void bc_handle(uint32_t cmd, uint32_t handle)
{
	struct __attribute__((packed)) {
		uint32_t cmd, handle;
	} w = {cmd, handle};
	bwr(&w, sizeof(w), NULL, 0, NULL);
}

static void free_buffer(binder_uintptr_t buf)
{
	struct __attribute__((packed)) {
		uint32_t cmd;
		binder_uintptr_t buf;
	} w = {BC_FREE_BUFFER, buf};
	bwr(&w, sizeof(w), NULL, 0, NULL);
}

// one call; on success *r is the reply and *buf the kernel buffer to free once read
static int transact(uint32_t handle, uint32_t code, struct q1_parcel *p, struct q1_reply *r, binder_uintptr_t *buf)
{
	if (p->err)
		return -1;
	struct __attribute__((packed)) {
		uint32_t cmd;
		struct binder_transaction_data_sg sg;
	} w;
	memset(&w, 0, sizeof(w));
	w.cmd = BC_TRANSACTION_SG;
	w.sg.transaction_data.target.handle = handle;
	w.sg.transaction_data.code = code;
	w.sg.transaction_data.flags = TF_ACCEPT_FDS;
	w.sg.transaction_data.data_size = p->len;
	w.sg.transaction_data.offsets_size = p->noffs * sizeof(binder_size_t);
	w.sg.transaction_data.data.ptr.buffer = (binder_uintptr_t)(uintptr_t)p->data;
	w.sg.transaction_data.data.ptr.offsets = (binder_uintptr_t)(uintptr_t)p->offs;
	w.sg.buffers_size = p->sg_size;
	if (bwr(&w, sizeof(w), NULL, 0, NULL) < 0) {
		perror("q1-pair-hal: BC_TRANSACTION_SG");
		return -1;
	}
	for (;;) {
		uint32_t rb[64];
		size_t n = 0;
		if (bwr(NULL, 0, rb, sizeof(rb), &n) < 0) {
			perror("q1-pair-hal: binder read");
			return -1;
		}
		const uint8_t *q = (const uint8_t *)rb, *end = q + n;
		while (q + 4 <= end) {
			uint32_t cmd;
			memcpy(&cmd, q, 4);
			q += 4;
			switch (cmd) {
			case BR_NOOP:
			case BR_TRANSACTION_COMPLETE:
			case BR_OK:
			case BR_SPAWN_LOOPER:
				break;
			case BR_INCREFS:
			case BR_ACQUIRE:
			case BR_RELEASE:
			case BR_DECREFS:
				q += sizeof(struct binder_ptr_cookie); // this process has no binder of its own: nothing to count
				break;
			case BR_ERROR:
				q += 4;
				fprintf(stderr, "q1-pair-hal: BR_ERROR\n");
				return -1;
			case BR_DEAD_REPLY:
			case BR_FAILED_REPLY:
				fprintf(stderr, "q1-pair-hal: %s\n", cmd == BR_DEAD_REPLY ? "the HAL is gone" : "the call failed");
				return -1;
			case BR_REPLY: {
				struct binder_transaction_data tr;
				memcpy(&tr, q, sizeof(tr));
				q += sizeof(tr);
				*buf = tr.data.ptr.buffer;
				if (tr.flags & TF_STATUS_CODE) {
					int32_t st = 0;
					if (tr.data_size >= 4)
						memcpy(&st, (const void *)(uintptr_t)tr.data.ptr.buffer, 4);
					fprintf(stderr, "q1-pair-hal: status %d from the HAL\n", st);
					free_buffer(*buf);
					return -1;
				}
				memset(r, 0, sizeof(*r));
				r->data = (const uint8_t *)(uintptr_t)tr.data.ptr.buffer;
				r->len = tr.data_size;
				r->offs = (const uint64_t *)(uintptr_t)tr.data.ptr.offsets;
				r->noffs = tr.offsets_size / sizeof(binder_size_t);
				return 0;
			}
			default:
				fprintf(stderr, "q1-pair-hal: unexpected binder command 0x%x\n", cmd);
				return -1;
			}
		}
	}
}

// a call whose result is a binder: its handle, held (BC_ACQUIRE) beyond the reply; 0 if none
static uint32_t call_for_binder(uint32_t handle, uint32_t code, struct q1_parcel *p, const char *what)
{
	struct q1_reply r;
	binder_uintptr_t buf;
	if (transact(handle, code, p, &r, &buf) < 0)
		return 0;
	uint32_t h = 0;
	int32_t st = q1r_status(&r);
	int got = st == 0 ? q1r_handle(&r, &h) : -1;
	if (got == 1) {
		bc_handle(BC_INCREFS, h);
		bc_handle(BC_ACQUIRE, h);
	} else {
		fprintf(stderr, "q1-pair-hal: %s: %s\n", what, st ? "exception" : got == 0 ? "not there" : "bad reply");
		h = 0;
	}
	free_buffer(buf);
	return h;
}

static uint32_t provider(void)
{
	struct q1_parcel p;
	q1p_init(&p);
	q1p_cstr(&p, SM_DESC);
	q1p_hidl_string(&p, PROVIDER_DESC);
	q1p_hidl_string(&p, "default");
	return call_for_binder(0, 1, &p, "IControllerProvider/default");
}

static uint32_t management(uint32_t prov)
{
	struct q1_parcel p;
	q1p_init(&p);
	q1p_cstr(&p, PROVIDER_DESC);
	return call_for_binder(prov, 7, &p, "getManagementClient");
}

// what a reply holds, for a reply that is not what the call returns (stderr)
static void describe(const struct q1_reply *r, int32_t status)
{
	fprintf(stderr, "q1-pair-hal: reply of %zu bytes, %zu objects, exception %d\n", r->len, r->noffs, status);
	for (size_t i = 0; i < r->noffs && r->offs[i] + sizeof(struct q1_buf_obj) <= r->len; i++) {
		struct q1_buf_obj o;
		memcpy(&o, r->data + r->offs[i], sizeof(o));
		fprintf(stderr, "  @%llu type %08x flags %x length %llu parent %llu+%llu\n", (unsigned long long)r->offs[i],
			o.type, o.flags, o.type == Q1_TYPE_PTR ? (unsigned long long)o.length : 0ULL,
			(unsigned long long)o.parent, (unsigned long long)o.parent_offset);
	}
}

// getAdvertisingControllers / getPairedControllers: print each element, or with ids, keep their addresses there
// (at most *count; *count becomes the number kept)
static int list(uint32_t handle, const char *desc, uint32_t code, size_t elem, int what, uint64_t *ids, int *count)
{
	int max = ids ? *count : 0;
	if (ids)
		*count = 0;
	struct q1_parcel p;
	struct q1_reply r;
	binder_uintptr_t buf;
	q1p_init(&p);
	q1p_cstr(&p, desc);
	if (transact(handle, code, &p, &r, &buf) < 0)
		return 2;
	const uint8_t *e;
	int32_t st = q1r_status(&r);
	long n = st == 0 ? q1r_hidl_vec(&r, elem, &e) : -1;
	if (n < 0)
		describe(&r, st);
	for (long i = 0; i < n; i++) {
		const uint8_t *x = e + (size_t)i * elem;
		if (ids) {
			if (*count < max)
				memcpy(&ids[(*count)++], x + ADV_ADDR, 8);
		} else if (what == LIST_RAW) {
			for (size_t k = 0; k < elem; k++)
				printf("%02x%s", x[k], (k + 1) % 32 == 0 || k + 1 == elem ? "\n" : "");
			printf("\n");
		} else {
			uint64_t addr;
			memcpy(&addr, x + ADV_ADDR, 8);
			printf("%016llx", (unsigned long long)addr);
			if (what == LIST_SERIAL) {
				char serial[17] = "", fw[16] = "", expected[16] = "";
				if (elem == PAIRED_SIZE) {
					memcpy(serial, x + PAIRED_SERIAL, 16);
					memcpy(fw, x + PAIRED_FW, 15);
					memcpy(expected, x + PAIRED_FW_EXPECTED, 15);
				}
				printf(" %s %s %s", *serial && !strchr(serial, ' ') ? serial : "-", *fw ? fw : "-",
				       elem == PAIRED_SIZE && x[PAIRED_FW_OTHER] && *expected ? expected : "-");
			}
			printf("\n");
		}
	}
	free_buffer(buf);
	if (n < 0) {
		fprintf(stderr, "q1-pair-hal: bad reply to the list\n");
		return 2;
	}
	return 0;
}

static int pair_call(uint32_t mgmt, uint32_t code, uint64_t addr)
{
	struct q1_parcel p;
	struct q1_reply r;
	binder_uintptr_t buf;
	q1p_init(&p);
	q1p_cstr(&p, MGMT_DESC);
	q1p_buf(&p, &addr, sizeof(addr), -1, 0); // ControllerAddr: a struct of one uint64, passed as a buffer
	if (transact(mgmt, code, &p, &r, &buf) < 0)
		return 2;
	uint32_t res = 0;
	int ok = q1r_status(&r) == 0 && q1r_u32(&r, &res);
	free_buffer(buf);
	if (!ok) {
		fprintf(stderr, "q1-pair-hal: bad reply\n");
		return 2;
	}
	printf("result %u\n", res);
	return res == 0 ? 0 : 1;
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static volatile sig_atomic_t g_stop;

// the management client back to the HAL, which then starts the controllers' input again
static void dispose(uint32_t mgmt)
{
	struct q1_parcel p;
	struct q1_reply r;
	binder_uintptr_t buf;
	q1p_init(&p);
	q1p_cstr(&p, DISPOSABLE_DESC);
	if (transact(mgmt, 1, &p, &r, &buf) < 0)
		return;
	if (q1r_status(&r) != 0)
		fprintf(stderr, "q1-pair-hal: dispose: exception\n");
	free_buffer(buf);
}

// a burst: look every 0.5 s for at most `seconds`, pair the first controller found, stop
static int watch(uint32_t mgmt, int seconds)
{
	const double end = now_s() + seconds;
	while (!g_stop && now_s() < end) {
		if (getppid() == 1) // the caller is gone (PR_SET_PDEATHSIG covers the usual case)
			return 0;
		uint64_t ids[8];
		int n = 8;
		if (list(mgmt, MGMT_DESC, 2, ADV_SIZE, 0, ids, &n) != 0)
			return 2;
		if (n > 0) {
			printf("pair: ");
			return pair_call(mgmt, 5, ids[0]);
		}
		usleep(500000);
	}
	return 0;
}

static void on_term(int sig)
{
	(void)sig;
	g_stop = 1;
}

// Hold the management client (which stops the controllers' input / BM radio mode) for `seconds`, so that an
// out-of-band step (e.g. the SWD pairing harness, issue #78) can drive a DM connect while the radio is free.
// Enumerates once first (reg 0x7c), which also populates the MCU's advertising-device list. Diagnostic only.
static int hold_client(uint32_t mgmt, int seconds)
{
	uint64_t ids[8];
	int n = 8;
	if (list(mgmt, MGMT_DESC, 2, ADV_SIZE, 0, ids, &n) != 0)
		return 2;
	printf("holding (advertising=%d) for %ds\n", n, seconds);
	fflush(stdout);
	const double end = now_s() + seconds;
	while (!g_stop && now_s() < end) {
		if (getppid() == 1)
			break;
		usleep(200000);
	}
	printf("released\n");
	return 0;
}

static int usage(void)
{
	fprintf(stderr, "usage: q1-pair-hal scan | pair <hex id> | unpair <hex id> | paired [--raw | --serial] | watch <seconds> | hold <seconds>\n");
	return 3;
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return usage();
	const char *cmd = argv[1];
	uint64_t addr = 0;
	int isPair = !strcmp(cmd, "pair"), isUnpair = !strcmp(cmd, "unpair");
	if (isPair || isUnpair) {
		char *end;
		if (argc != 3 || !*argv[2])
			return usage();
		addr = strtoull(argv[2], &end, 16);
		if (*end || !addr)
			return usage();
	} else if (!strcmp(cmd, "watch") || !strcmp(cmd, "hold")) {
		if (argc != 3 || atoi(argv[2]) < 1 || atoi(argv[2]) > 600)
			return usage();
		// the burst ends with the caller: q1pairing stops it when the page closes, and its death ends it too
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		setvbuf(stdout, NULL, _IOLBF, 0);
	} else if (strcmp(cmd, "scan") && strcmp(cmd, "paired"))
		return usage();
	// pairController waits for the controller (the HAL times out first); never hang the caller
	alarm(!strcmp(cmd, "watch") || !strcmp(cmd, "hold") ? atoi(argv[2]) + 60 : 60);

	bfd = open("/dev/hwbinder", O_RDWR | O_CLOEXEC);
	int ver = 0;
	if (bfd < 0 || ioctl(bfd, BINDER_VERSION, &ver) < 0 || ver != BINDER_CURRENT_PROTOCOL_VERSION) {
		fprintf(stderr, "q1-pair-hal: no usable /dev/hwbinder\n");
		return 2;
	}
	if (mmap(NULL, 256 * 1024, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, bfd, 0) == MAP_FAILED) {
		perror("q1-pair-hal: mmap");
		return 2;
	}
	uint32_t prov = provider();
	if (!prov)
		return 2;
	if (!strcmp(cmd, "paired"))
		return list(prov, PROVIDER_DESC, 1, PAIRED_SIZE,
			    argc < 3 ? LIST_IDS : !strcmp(argv[2], "--raw") ? LIST_RAW : !strcmp(argv[2], "--serial") ? LIST_SERIAL : LIST_IDS,
			    NULL, NULL);
	// SIGTERM (Steam's page closed) ends the burst through dispose(), not in the middle of a call
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_term;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	uint32_t mgmt = management(prov);
	if (!mgmt)
		return 2;
	int rc;
	if (!strcmp(cmd, "scan"))
		rc = list(mgmt, MGMT_DESC, 2, ADV_SIZE, argc > 2 && !strcmp(argv[2], "--raw") ? LIST_RAW : LIST_IDS, NULL, NULL);
	else if (!strcmp(cmd, "watch"))
		rc = watch(mgmt, atoi(argv[2]));
	else if (!strcmp(cmd, "hold"))
		rc = hold_client(mgmt, atoi(argv[2]));
	else
		rc = pair_call(mgmt, isPair ? 5 : 6, addr);
	dispose(mgmt);
	return rc;
}
