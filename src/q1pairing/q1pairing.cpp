// q1pairing: the backend of Steam's Settings > Controllers > "Add controllers" page (docs/controller-pairing.md).
//
// Steam's UI talks to vrserver's web socket (CSteamVR_ControllerPairing_Request). vrserver does not pair anything
// itself: it forwards every request as a JSON message to the mailbox "frame_controller_pairing", which on a Steam
// Frame is served by Valve's frame_controller driver, and it expects the controller list as a "pairing_state"
// message in its mailbox "web_steam_mailbox". On the Quest 1 nobody serves "frame_controller_pairing", so this
// helper does, through vrclient's IVRMailbox (the same channel as src/camtap/vrmailbox).
//
// Requests handled (JSON {"type": ...}):
//   update_pairing_state | start_pairing {timeout_seconds} | stop_pairing | identify_controller {serial_number}
//   disconnect_controller {serial_number} | disconnect_all_controllers | unpair_controller {serial_number}
//   unpair_all_controllers | unpair_disconnected_controllers
// Answer: {"type":"pairing_state","num_controller_slots":2,"is_pairing":b,
//          "connected_controllers":[{"serial_number","role":"left"|"right"}],"paired_controllers":[{"serial_number"}]}
//
// A controller the HAL no longer has paired is left out (q1pair_list.h): the file keeps it.
//
// And for the "Oculus Quest" page of SteamVR's settings (src/steamvr-quest1/touch_controllers.js), which names each
// controller by a key of ours, never its id or serial, and gives the mailbox to answer:
//   touch_controllers {returnAddress} | forget_touch_controller {returnAddress, key}
// Answer to both: {"type":"touch_controllers","controllers":[{"key","hand","connected","battery","model","serial"}]}
// and "firmware", its version, or "oldFirmware" for a controller that does nothing because of it (issue #267)
// The real serial number (class SerialBook) is personal data: it goes in that answer only, which stays on the headset
// (vrserver's web socket listens on 127.0.0.1 and refuses other sites' pages), and never in the log.
//
// The pairing itself is behind class Backend, the only code that can change a controller's pairing:
//   RealBackend    (the default since 2026-12-18, issue #58) runs the program in QUEST1_PAIR_CMD (default
//                  /usr/local/libexec/q1-pair-hal) as
//                      q1-pair-hal watch <seconds> | unpair <hex id>    (and `paired`, the list)
//                  That program (q1pairhal.c) asks the sensors HAL's IControllerManagementClient over hwbinder, in
//                  short bursts only (q1pair_trigger.h: holding that client stops the controllers' input).
//   DryRunBackend  with QUEST1_PAIR_DRYRUN=1: it only logs what it would do. QUEST1_PAIR_SIM=1 then fakes a controller
//                  that connects 4 s after pairing starts (in memory only), to see the whole flow in Steam's page.
// This process never loads libsyncboss and never calls syncboss_*.
//
// Controller list: /run/q1track/controllers (written by fakelogd from the sensors HAL log; one
// "<16 hex id> <1 left | 2 right> <1 connected | 0 not yet>" line per paired controller), read only. Serial numbers are
// the driver's ("QUEST1-Touch-Left/Right", src/steamvr-quest1/controllers.cpp), so Steam's Identify matches.
//
// Build: see build.sh (tools/build-native.sh for the image). Run: started by q1-pairing.service (device/holo-pairing.sh).
#include <openvr.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../steamvr-quest1/q1json.h"
#include "q1pair_list.h"
#include "q1pair_trigger.h"

using namespace vr;

// IVRMailbox_001 is not in the public SDK: the layout is the one Proton's vrclient bindings use (as in src/camtap/vrmailbox.cpp).
class IVRMailbox_001
{
public:
	virtual int RegisterMailbox(const char *name, uint64_t *handle) = 0;
	virtual int UndoRegisterMailbox(uint64_t handle) = 0;
	virtual int SendMessage(uint64_t handle, const char *address, const char *message) = 0;
	virtual int ReadMessage(uint64_t handle, char *buffer, uint32_t size, uint32_t *bytes) = 0;
};

static const char *k_requestMailbox = "frame_controller_pairing";
static const char *k_stateMailbox = "web_steam_mailbox";
static const char *k_controllerFile = "/run/q1track/controllers";
static const char *k_chargeFile = "/run/q1track/ctlbattery";
static const char *k_firmwareFile = "/run/q1track/ctlfirmware";
static const char *k_calibrationDir = "/data/vendor/misc/sensors/controllercal/"; //!< one file a controller, by its id
static const int k_slots = 2;

static volatile sig_atomic_t g_quit;

static double Now()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void Log(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "q1pairing: ");
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static std::vector<Ctl> ReadControllers()
{
	std::vector<Ctl> v;
	FILE *f = fopen(k_controllerFile, "r");
	if (!f)
		return v;
	char line[128];
	Ctl c;
	while (fgets(line, sizeof(line), f))
		if (ParseController(line, c))
			v.push_back(c);
	fclose(f);
	return v;
}

static const char *PairCmd()
{
	const char *e = getenv("QUEST1_PAIR_CMD");
	return e && *e ? e : "/usr/local/libexec/q1-pair-hal";
}

//! What the sensors HAL has paired, asked again when the controller file changes and every 30 s (something
//! else can use q1-pair-hal). A read only call: the controllers' input is not stopped.
class PairedList
{
public:
	std::vector<Ctl> Filter(const std::vector<Ctl> &file)
	{
		struct stat st = {};
		const long long changed =
			stat(k_controllerFile, &st) == 0 ? st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
		if (!file.empty() && (changed != mtime || Now() >= next)) {
			mtime = changed;
			next = Now() + 30.0;
			Ask();
		}
		return StillPaired(file, known, ids);
	}
	void Forget() { next = 0; }
	//! The paired ones, with the serial numbers the HAL gives (connected controllers only). Empty while it is not known.
	const Serials &Ids() const { return ids; }
	const std::map<std::string, Firmware> &Versions() const { return versions; }
	bool Known() const { return known; }

private:
	void Ask()
	{
		known = false;
		FILE *p = popen((std::string(PairCmd()) + " paired --serial 2>/dev/null").c_str(), "r");
		if (!p)
			return;
		std::string out;
		char b[256];
		size_t n;
		while ((n = fread(b, 1, sizeof(b), p)) > 0)
			out.append(b, n);
		known = pclose(p) == 0;
		ids = ParsePaired(out);
		// (none for a controller that is off: the last one known is still right)
		for (auto &v : ParseVersions(out))
			versions[v.first] = v.second;
	}

	Serials ids;
	std::map<std::string, Firmware> versions;
	bool known = false;
	long long mtime = -1;
	double next = 0;
};
static PairedList g_paired; //!< for Steam's page and for the bursts

static std::string ReadAll(const std::string &path, size_t most)
{
	std::string text;
	if (FILE *f = fopen(path.c_str(), "r")) {
		char b[4096];
		size_t n;
		while (text.size() < most && (n = fread(b, 1, sizeof(b), f)) > 0)
			text.append(b, n);
		fclose(f);
	}
	return text;
}

//! The controllers' serial numbers, for our settings page. The HAL has one only while its controller is connected; a
//! Quest 2 controller's calibration file has it too, a Quest 1 one's does not. So what the HAL gave is kept, for the paired
//! ones only, in a file of this user alone (0600).
class SerialBook
{
public:
	Serials Of(const std::vector<Ctl> &shown, const PairedList &paired)
	{
		if (!read) {
			read = true;
			book = ParsePaired(ReadAll(Path(), 65536));
		}
		if (paired.Known()) {
			const Serials now = Remember(book, paired.Ids());
			if (now != book) {
				book = now;
				Write();
			}
		}
		Serials all = book;
		for (auto &c : shown) {
			std::string &serial = all[LowerHex(c.hexId)];
			if (serial.empty()) // (a calibration file is ~8 KB)
				serial = CalibrationSerial(ReadAll(k_calibrationDir + LowerHex(c.hexId), 65536));
		}
		return all;
	}

private:
	static std::string Dir()
	{
		const char *home = getenv("HOME");
		return std::string(home && *home ? home : "/home/steamos") + "/.local/state/q1pairing";
	}
	static std::string Path() { return Dir() + "/serials"; }
	void Write()
	{
		const std::string dir = Dir(), tmp = Path() + ".tmp";
		for (size_t at = dir.find('/', 1);; at = dir.find('/', at + 1)) {
			mkdir(dir.substr(0, at).c_str(), 0700);
			if (at == std::string::npos)
				break;
		}
		const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (fd < 0)
			return;
		std::string text;
		for (auto &s : book)
			text += s.first + " " + s.second + "\n";
		const bool ok = write(fd, text.data(), text.size()) == (ssize_t)text.size();
		if (close(fd) != 0 || !ok || rename(tmp.c_str(), Path().c_str()) != 0)
			unlink(tmp.c_str());
	}

	Serials book;
	bool read = false;
};
static SerialBook g_serials;

//! The only place where a controller's pairing can change.
class Backend
{
public:
	virtual ~Backend() {}
	virtual const char *Name() const = 0;
	//! Pairing mode starts: begin looking for controllers that are in their pairing mode.
	virtual void StartScan(int timeoutSeconds) = 0;
	//! userLeft: Steam's page asked (the user left it); otherwise the window timed out.
	virtual void StopScan(bool userLeft) = 0;
	//! The HAL holds the controllers' input stopped right now (a burst): they are shown as disconnected.
	virtual bool InputStopped() const { return false; }
	//! Called every loop; fills `fake` with simulated controllers (dry run only).
	virtual void Poll(std::vector<Ctl> &fake) { (void)fake; }
	virtual void Unpair(const Ctl &c) = 0;
	virtual bool Simulated() const { return false; }
};

class DryRunBackend : public Backend
{
public:
	const char *Name() const override { return "dry-run"; }
	void StartScan(int t) override
	{
		Log("DRY RUN: would scan for controllers in pairing mode for %d s (no syncboss call)", t);
		scanStart = Now();
		scanning = true;
		simDone = false;
	}
	void StopScan(bool) override
	{
		if (scanning)
			Log("DRY RUN: would stop the scan");
		scanning = false;
	}
	void Poll(std::vector<Ctl> &fake) override
	{
		if (!sim || !scanning || simDone || Now() - scanStart < 4.0)
			return;
		simDone = true;
		Ctl c;
		c.hexId = "0000000000000000";
		c.left = true;
		c.connected = true;
		fake.push_back(c);
		Log("DRY RUN: simulated: the left controller answered the scan and 'paired'");
	}
	void Unpair(const Ctl &c) override { Log("DRY RUN: would unpair the %s controller (no syncboss call)", c.left ? "left" : "right"); }
	bool Simulated() const override { return sim; }
	bool sim = false;

private:
	double scanStart = 0;
	bool scanning = false, simDone = false;
};

class RealBackend : public Backend
{
public:
	~RealBackend() override { StopScan(false); }
	const char *Name() const override { return "real"; }
	// Pairing mode looks for controllers in short bursts (`q1-pair-hal watch`), only when PairTrigger says one is worth
	// it: holding the HAL's management client stops both controllers' input (q1pair_trigger.h, 2026-12-18).
	void StartScan(int t) override
	{
		windowOpen = true;
		trig.WindowStarted();
		Log("REAL: pairing mode for %d s: bursts when a controller drops or a slot is free", t);
	}
	void StopScan(bool userLeft) override
	{
		windowOpen = false;
		if (userLeft)
			trig.UserLeft();
		EndBurst(true);
	}
	bool InputStopped() const override { return child > 0; }
	void Poll(std::vector<Ctl> &) override
	{
		ReadHelper();
		std::vector<PairTrigger::Seen> seen; // a forgotten controller leaves its place free
		for (auto &c : g_paired.Filter(ReadControllers()))
			seen.push_back({c.hexId, c.connected});
		if (trig.Update(Now(), seen, windowOpen, child > 0))
			StartBurst();
	}
	void Unpair(const Ctl &c) override
	{
		int rc = system((std::string(PairCmd()) + " unpair " + c.hexId + " >/dev/null 2>&1").c_str());
		Log("REAL: unpair the %s controller -> %d", c.left ? "left" : "right", rc);
	}

private:
	static constexpr int k_burstSeconds = 12; //!< long enough to catch a controller whose buttons are being held

	void StartBurst()
	{
		int fds[2];
		if (pipe(fds) != 0)
			return;
		const std::string sec = std::to_string(k_burstSeconds);
		pid_t pid = fork();
		if (pid == 0) {
			dup2(fds[1], 1);
			close(fds[0]);
			close(fds[1]);
			execl(PairCmd(), PairCmd(), "watch", sec.c_str(), (char *)nullptr);
			_exit(127);
		}
		close(fds[1]);
		if (pid < 0) {
			close(fds[0]);
			Log("REAL: cannot start %s", PairCmd());
			trig.BurstEnded(Now());
			return;
		}
		fcntl(fds[0], F_SETFL, O_NONBLOCK);
		child = pid;
		out = fds[0];
		Log("REAL: looking for a controller in pairing mode (up to %d s)", k_burstSeconds);
	}
	void ReadHelper()
	{
		if (out < 0)
			return;
		char b[256];
		ssize_t n;
		while ((n = read(out, b, sizeof(b))) > 0)
			pending.append(b, (size_t)n);
		size_t nl;
		while ((nl = pending.find('\n')) != std::string::npos) {
			Log("REAL: %s", pending.substr(0, nl).c_str()); // "pair: result N": no controller id
			pending.erase(0, nl + 1);
		}
		if (n == 0)
			EndBurst(false);
	}
	// stop: the page closed (SIGTERM: the helper disposes of the HAL's client first); otherwise it ended by itself
	void EndBurst(bool stop)
	{
		if (child > 0) {
			if (stop)
				kill(child, SIGTERM);
			int st = 0;
			waitpid(child, &st, 0);
			Log("REAL: burst ended (%d)", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
			child = -1;
			trig.BurstEnded(Now());
			g_paired.Forget(); // it may have paired one again
		}
		if (out >= 0) {
			close(out);
			out = -1;
		}
		pending.clear();
	}

	PairTrigger trig;
	bool windowOpen = false;
	pid_t child = -1;
	int out = -1;
	std::string pending;
};

static std::map<std::string, int> ReadCharge()
{
	std::map<std::string, int> charge;
	if (FILE *f = fopen(k_chargeFile, "r")) {
		char line[64];
		while (fgets(line, sizeof(line), f))
			ParseCharge(line, charge);
		fclose(f);
	}
	return charge;
}

static std::map<std::string, std::string> ReadOldFirmware()
{
	std::map<std::string, std::string> old;
	if (FILE *f = fopen(k_firmwareFile, "r")) {
		char line[64];
		while (fgets(line, sizeof(line), f))
			ParseFirmware(line, old);
		fclose(f);
	}
	return old;
}

static Keys &PageKeys()
{
	static Keys keys = [] {
		unsigned r[2] = {(unsigned)getpid(), (unsigned)time(nullptr)};
		if (FILE *f = fopen("/dev/urandom", "r")) {
			if (fread(r, sizeof(r), 1, f) != 1)
				r[0] ^= 1;
			fclose(f);
		}
		char word[24];
		snprintf(word, sizeof(word), "%08x%08x", r[0], r[1]);
		return Keys(word);
	}();
	return keys;
}

static std::string Esc(const std::string &s)
{
	std::string o;
	for (char c : s) {
		if (c == '"' || c == '\\')
			o += '\\';
		if ((unsigned char)c >= 0x20)
			o += c;
	}
	return o;
}

static bool VrServerUp()
{
	// The process found last time first: its name read in /proc, no program started for it (2026-12-22: a shell and pgrep
	// every 3 s). pgrep only to find another one: exact process name, not a pattern that could match its command line.
	static int pid = 0;
	auto is = [](int p) {
		char path[32], name[32] = "";
		snprintf(path, sizeof(path), "/proc/%d/comm", p);
		FILE *f = fopen(path, "r");
		if (!f)
			return false;
		const bool ok = fgets(name, sizeof(name), f) && !strcmp(name, "vrserver\n");
		fclose(f);
		return ok;
	};
	if (pid && is(pid))
		return true;
	pid = 0;
	if (FILE *f = popen("pgrep -x vrserver", "r")) {
		if (fscanf(f, "%d", &pid) != 1)
			pid = 0;
		pclose(f);
	}
	return pid != 0;
}

struct Pairing
{
	IVRMailbox_001 *mb = nullptr;
	uint64_t handle = 0;
	Backend *be = nullptr;
	bool pairing = false;
	double pairingUntil = 0;
	std::vector<Ctl> fake; //!< dry-run simulated controllers
	std::string lastState;
	double lastSend = 0, lastAlive = 0;

	std::vector<Ctl> All()
	{
		auto v = g_paired.Filter(ReadControllers());
		for (auto &c : fake)
			v.push_back(c);
		return v;
	}

	std::string StateJson()
	{
		const auto v = Shown();
		std::string s = "{\"type\":\"pairing_state\",\"num_controller_slots\":" + std::to_string(k_slots) +
				",\"is_pairing\":" + (pairing ? "true" : "false") + ",\"connected_controllers\":[";
		bool first = true;
		for (auto &c : v) {
			if (!c.connected)
				continue;
			s += std::string(first ? "" : ",") + "{\"serial_number\":\"" + Esc(c.Serial()) + "\",\"role\":\"" +
			     (c.left ? "left" : "right") + "\"}";
			first = false;
		}
		s += "],\"paired_controllers\":[";
		first = true;
		for (auto &c : v) {
			s += std::string(first ? "" : ",") + "{\"serial_number\":\"" + Esc(c.Serial()) + "\"}";
			first = false;
		}
		return s + "]}";
	}

	//! During a burst the HAL has both controllers' input stopped but reports it only once the burst ends: say so.
	std::vector<Ctl> Shown()
	{
		auto v = All();
		if (be && be->InputStopped())
			for (auto &c : v)
				c.connected = false;
		return v;
	}

	//! Our own settings page: the list, after forgetting the one it names. Asked every 2 s while that page is open: only
	//! a forget is logged.
	void AnswerPage(const std::string &type, const std::string &key, const std::string &address)
	{
		if (!PlainMailbox(address))
			return;
		if (type == "forget_touch_controller") {
			for (auto &c : All())
				if (PageKeys().Of(c) == key) {
					Log("request: %s", type.c_str());
					be->Unpair(c);
					g_paired.Forget();
					SendState(true);
					break;
				}
		}
		const auto shown = Shown();
		const Serials serials = g_serials.Of(shown, g_paired);
		// (one just connected may not have its serial number or its firmware's version in the HAL's list yet: asked again at the page's next look)
		for (auto &c : shown)
			if (c.connected && (serials.at(LowerHex(c.hexId)).empty() || !g_paired.Versions().count(LowerHex(c.hexId))))
				g_paired.Forget();
		mb->SendMessage(handle, address.c_str(), TouchControllersJson(shown, ReadCharge(), serials, PageKeys(), ReadOldFirmware(), g_paired.Versions()).c_str());
	}

	void SendState(bool force)
	{
		std::string s = StateJson();
		if (!force && s == lastState && Now() - lastSend < 5.0)
			return;
		const bool changed = force || s != lastState;
		lastState = s;
		lastSend = Now();
		int r = mb->SendMessage(handle, k_stateMailbox, s.c_str());
		// the same state sent again every 5 s is not logged (it filled the journal with 12 lines a minute)
		if (changed || r != 0)
			Log("state -> %s (send %d)", s.c_str(), r);
	}

	void Handle(const std::string &msg)
	{
		q1json::Json j;
		q1json::JsonParser jp{msg.data(), msg.data() + msg.size()};
		if (!jp.Value(j) || j.type != q1json::Json::Obj) {
			Log("unreadable message: %.120s", msg.c_str());
			return;
		}
		auto text = [&j](const char *name) {
			const q1json::Json *v = j.Get(name);
			return v && v->type == q1json::Json::Str ? v->str : std::string();
		};
		const std::string type = text("type"), serial = text("serial_number");
		if (type == "touch_controllers" || type == "forget_touch_controller")
			return AnswerPage(type, text("key"), text("returnAddress"));
		Log("request: %s", type.c_str()); // never the serial: logs are on for everybody and get sent for help
		if (type == "update_pairing_state") {
			SendState(true);
		} else if (type == "start_pairing") {
			const q1json::Json *to = j.Get("timeout_seconds");
			int sec = to && to->type == q1json::Json::Num ? (int)to->num : 30;
			if (sec < 5)
				sec = 5;
			if (sec > 120)
				sec = 120;
			pairing = true;
			pairingUntil = Now() + sec;
			be->StartScan(sec);
			SendState(true);
		} else if (type == "stop_pairing") {
			StopPairing(true);
		} else if (type == "unpair_controller" || type == "unpair_all_controllers" ||
			   type == "unpair_disconnected_controllers") {
			for (auto &c : UnpairTargets(All(), type, serial))
				be->Unpair(c);
			g_paired.Forget();
			SendState(true);
		} else if (type == "identify_controller") {
			// a buzz through the driver (controllers.cpp, PollRequests): it reads this file and unlinks it
			const char *side = serial == "QUEST1-Touch-Left" ? "left" : serial == "QUEST1-Touch-Right" ? "right" : nullptr;
			FILE *f = side ? fopen("/run/q1pairing/identify", "w") : nullptr;
			if (f) {
				fputs(side, f);
				fclose(f);
			} else {
				Log("identify: cannot ask the driver (%s)", side ? "/run/q1pairing missing" : "unknown serial");
			}
		} else if (type == "disconnect_controller" || type == "disconnect_all_controllers") {
			// making a controller sleep needs the sensors HAL (syncboss_input_sleep): not wired up yet
			Log("%s: not implemented yet (needs the sensors HAL)", type.c_str());
			SendState(true);
		} else {
			Log("ignored request type '%s'", type.c_str());
		}
	}

	void StopPairing(bool userLeft)
	{
		if (!pairing)
			return;
		pairing = false;
		be->StopScan(userLeft);
		SendState(true);
	}

	//! SteamVR is gone, and with it who would have closed the window: the backend lives on, and with a slot free it went on looking for
	//! controllers, at the price of the others' input. Nobody is there to be told.
	void Ended()
	{
		if (pairing)
			be->StopScan(true);
		pairing = false;
	}

	void Loop()
	{
		static char buf[65536];
		while (!g_quit) {
			uint32_t n = 0;
			while (mb->ReadMessage(handle, buf, sizeof(buf) - 1, &n) == 0 && n) {
				buf[n < sizeof(buf) ? n : sizeof(buf) - 1] = 0;
				Handle(buf);
				n = 0;
			}
			be->Poll(fake);
			if (pairing && Now() > pairingUntil) {
				Log("pairing mode timed out");
				StopPairing(false);
			}
			SendState(false);
			if (Now() - lastAlive > 3.0) {
				lastAlive = Now();
				if (!VrServerUp()) {
					Log("vrserver is gone");
					return;
				}
			}
			// 10 rounds a second: a round reads the mailbox through SteamVR's IPC (~0.27 ms of CPU, 2026-12-05);
			// at 20 it took 6 ms of CPU a second for requests that come a few times a session
			usleep(100000);
		}
	}
};

int main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	signal(SIGTERM, [](int) { g_quit = 1; });
	signal(SIGINT, [](int) { g_quit = 1; });
	const char *dry = getenv("QUEST1_PAIR_DRYRUN");
	const bool real = !(dry && !strcmp(dry, "1"));
	DryRunBackend dryBackend;
	RealBackend realBackend;
	const char *sim = getenv("QUEST1_PAIR_SIM");
	dryBackend.sim = sim && !strcmp(sim, "1");
	Backend *be = real ? (Backend *)&realBackend : (Backend *)&dryBackend;
	Log("backend: %s%s", be->Name(), be->Simulated() ? " (simulated controller)" : "");

	while (!g_quit) {
		if (!VrServerUp()) {
			sleep(3);
			continue;
		}
		EVRInitError e = VRInitError_None;
		VR_Init(&e, VRApplication_Utility);
		if (e != VRInitError_None) {
			Log("VR_Init: %d, retrying", (int)e);
			sleep(5);
			continue;
		}
		auto *mb = (IVRMailbox_001 *)VR_GetGenericInterface("IVRMailbox_001", &e);
		if (!mb) {
			Log("no IVRMailbox_001: %d", (int)e);
			VR_Shutdown();
			sleep(5);
			continue;
		}
		Pairing p;
		p.mb = mb;
		p.be = be;
		int r = mb->RegisterMailbox(k_requestMailbox, &p.handle);
		Log("registered mailbox %s: %d", k_requestMailbox, r);
		p.SendState(true);
		p.Loop();
		p.Ended();
		mb->UndoRegisterMailbox(p.handle);
		VR_Shutdown();
	}
	return 0;
}
