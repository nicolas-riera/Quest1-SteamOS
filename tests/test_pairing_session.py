"""src/q1pairing/q1pairing.cpp: SteamVR ends while Steam's page of controllers is open."""
import subprocess
from pathlib import Path

CPP = r"""
#include "q1pair_trigger.h"
#include <cstdio>
struct Backend {
	PairTrigger trig;
	bool windowOpen = false;
	void StartScan(int) { windowOpen = true; trig.WindowStarted(); }
	void StopScan(bool left) { windowOpen = false; if (left) trig.UserLeft(); }
};
struct Pairing {
	Backend *be;
	bool pairing = false;
@CODE@
};
int main()
{
	const std::vector<PairTrigger::Seen> one{{"L", true}}; // the other slot is free: it is looked for now and then
	Backend be;
	{
		Pairing p{&be};
		p.pairing = true;
		be.StartScan(30);
		if (!be.trig.Update(0, one, be.windowOpen, false))
			return printf("a page that opens does not look\n"), 1;
		be.trig.BurstEnded(12);
		p.Ended();
	}
	for (double t = 12; t < 600; t += 0.1) // SteamVR again, and nobody opened the page
		if (be.trig.Update(t, one, be.windowOpen, false))
			return printf("it looks for controllers at %.0f s\n", t), 1;
	Pairing p{&be};
	p.pairing = true;
	be.StartScan(30);
	return be.trig.Update(600, one, be.windowOpen, false) ? 0 : (printf("the next visit does not look\n"), 1);
}
"""


def test_nothing_is_looked_for_after_steamvr_ended(root, build_native):
    s = (Path(root) / "src/q1pairing/q1pairing.cpp").read_text(encoding="utf-8")
    main = s[s.index("int main("):]
    assert main.index("p.Loop();") < main.index("p.Ended();")
    at = s.index("	void Ended()")
    code = s[at:s.index("\n	}\n", at) + 4]
    exe = build_native(CPP.replace("@CODE@", code), flags=["-I", str(Path(root) / "src/q1pairing")])
    r = subprocess.run([exe], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
