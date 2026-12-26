"""src/steamvr-quest1/battery.cpp: what comes while the thread reads the batteries is seen at once, SteamVR's end first."""
import subprocess
from pathlib import Path

CPP = r"""
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#define pthread_setname_np(t, n) ((void)0)
enum Quest1BatteryDevice { Quest1Battery_Head, Quest1Battery_Left, Quest1Battery_Right, Quest1Battery_Count };
typedef uint64_t PropertyContainerHandle_t;
static const PropertyContainerHandle_t k_ulInvalidPropertyContainer = 0;
enum { Prop_DeviceBatteryPercentage_Float, Prop_DeviceIsCharging_Bool, Prop_DeviceProvidesBatteryStatus_Bool };
static std::atomic<int> told[4];
struct CVRPropertyHelpers {
	void SetFloatProperty(PropertyContainerHandle_t, int, float) {}
	void SetBoolProperty(PropertyContainerHandle_t c, int, bool) { told[c]++; }
};
static CVRPropertyHelpers *VRProperties() { static CVRPropertyHelpers p; return &p; }
static void BLog(const char *, ...) {}
struct Status {
	bool present = false, charging = false;
	float charge = 0;
	bool operator==(const Status &o) const { return present == o.present; }
};
static std::atomic<bool> reading, go_on;
static Status ReadHeadset() // slow, as the kernel can be: the test acts meanwhile
{
	reading = true;
	while (!go_on)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	go_on = false;
	return {};
}
struct Monado { bool Query(const char *, Status &, double) { return true; } void Disconnect() {} };
@CODE@
static void wait_reading() { while (!reading) std::this_thread::sleep_for(std::chrono::milliseconds(1)); reading = false; }
int main()
{
	const auto t0 = std::chrono::steady_clock::now();
	Poller p;
	p.Attach(Quest1Battery_Head, 1);
	wait_reading();
	p.Hand(Quest1Battery_Left, true); // while it reads: it looks again, without the 10 s
	go_on = true;
	wait_reading();
	std::thread end([&] { p.Shutdown(); });
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	go_on = true;
	end.join();
	const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	printf("%.1f s, told %d\n", s, (int)told[1]);
	return s < 5 && told[1] == 1 ? 0 : 1;
}
"""


def test_nothing_that_comes_during_a_look_waits_for_the_next(root, build_native):
    s = (Path(root) / "src/steamvr-quest1/battery.cpp").read_text(encoding="utf-8")
    code = s[s.index("class Poller"):s.index("Poller &ThePoller()")]
    r = subprocess.run([build_native(CPP.replace("@CODE@", code), flags=["-pthread"])], capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout
