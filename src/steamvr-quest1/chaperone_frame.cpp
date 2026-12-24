// See chaperone_frame.h.
#include "chaperone_frame.h"
#include "chaperone_anchor.h"
#include "chaperone_show.h"
#include "floor_height.h"
#include "stereo_dense.h"
#include "q1json.h"
#include "../q1track/q1track_shm.h"

#include <fcntl.h>
#include <math.h>
#include <cmath>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <string>

namespace
{
std::mutex mtx;
float eyeHeight = 1.65f;
bool anchored = false;   //!< the frame below is valid for the current wearing
bool wasWorn = false;
double lastWornS = 0;    //!< monotonic seconds of the last time the headset was worn
double offSinceS = 0;    //!< when it was taken off (0 = worn)
double yaw = 0;          //!< raw yaw correction: raw = Ry(yaw) * local + t
double t[3] = {0, 0, 0};
bool carried = false;    //!< in the static state: the engine is in another frame than the saved one, yaw and t lead back
chaperone::FrameWatch frames;
double lastRaw[3] = {0, 0, 0}, lastRawHeading = 0; //!< the head, the last time its position was tracked
bool haveRaw = false;
bool reanchor = false;   //!< put on again where nothing is known of: the head goes to the room's centre
bool lostOff = false;    //!< not worn: the tracking was lost since, so where the head comes back is not known
bool useStatic = false;  //!< /run/q1track/frame-state says "static": use Meta's world frame as is
bool mapTracking = false; //!< map-state says "tracking": the engine is in the saved map
double stateCheckS = 0;
chaperone::EyeHeight eyes;   //!< this user's, measured while worn, for the next time the room is not recognized
double eyesS = 0, eyesSavedS = 0;
chaperone::Settle settle;
chaperone::Standing settleRoom;
double settleEyes = 0;
bool roomShown = true;   //!< the chaperone is visible (collisionBounds alpha as the user has it)
bool restoredAlpha = false;
chaperone::Show showRule;
// The floor while no playspace is saved (floor_height.h). baseY: the height of the tracking's origin above the raw floor
// while the frame is not moved (Moved(); else t[1] is it). It was always eyeHeight: on a fresh install the tracking
// starts at the head, the floor was drawn there and the user stood in it.
double baseY = 1.65, baseStored = NAN;
floorheight::Gate gate;
floorheight::StandingHeight standing; //!< the head's height before a floor is seen
floorheight::Why floorWhy;            //!< the finder's last answer, for the log
unsigned floorUpdates = 0;            //!< depth updates it was given
double floorWornS = 0;                //!< worn without a floor
int floorReports = 0;
timespec savedMtime = {-1, 0};
bool wasMoved = false; //!< Moved() at the end of the last pose
bool baseRead = false, placed = false, floorSet = false, floorFinished = false, dashboardUp = false, trackedNow = false;

constexpr double kReanchorOffS = 20.0;
//! After this many updates (some minutes), the depth is no longer computed for the floor alone, the room view not shown
constexpr unsigned kFloorUpdatesMax = 3000;
constexpr double kStateStaleS = 15.0; //!< q1anchord rewrites map-state every 3 s: older = q1anchord is not running

// SteamVR draws the chaperone (the boundary walls) from collisionBounds settings. To hide it while Meta's frame can't
// be trusted its alpha is set to 0 and the user's value is kept in a setting of ours, so that a vrserver that dies
// while the room is hidden does not leave the walls invisible for good: the next start restores it.
const char *kBounds = "collisionBounds", *kAlpha = "CollisionBoundsColorGammaA";
const char *kOurs = "driver_quest1", *kSaved = "chaperoneAlphaSaved";
const char *kEyes = "eyeHeight"; //!< metres above the room's floor, in kOurs
const char *kBase = "floorBase"; //!< baseY, in kOurs: what a saved playspace was measured against

void Log(const char *msg)
{
	if (vr::VRDriverLog())
		vr::VRDriverLog()->Log(msg);
}

void RestoreAlphaOnce()
{
	if (restoredAlpha || !vr::VRSettings())
		return;
	restoredAlpha = true;
	vr::EVRSettingsError err = vr::VRSettingsError_None;
	int saved = vr::VRSettings()->GetInt32(kOurs, kSaved, &err);
	if (err == vr::VRSettingsError_None && saved >= 0) {
		vr::VRSettings()->SetInt32(kBounds, kAlpha, saved, &err);
		vr::VRSettings()->SetInt32(kOurs, kSaved, -1, &err);
		Log("quest1: chaperone alpha restored after an interrupted hide\n");
	}
}

void ShowRoom(bool show)
{
	if (show == roomShown || !vr::VRSettings())
		return;
	vr::EVRSettingsError err = vr::VRSettingsError_None;
	if (!show) {
		int cur = vr::VRSettings()->GetInt32(kBounds, kAlpha, &err);
		if (err != vr::VRSettingsError_None)
			cur = 153; // SteamVR's default
		vr::VRSettings()->SetInt32(kOurs, kSaved, cur, &err);
		vr::VRSettings()->SetInt32(kBounds, kAlpha, 0, &err);
	} else {
		int saved = vr::VRSettings()->GetInt32(kOurs, kSaved, &err);
		if (err == vr::VRSettingsError_None && saved >= 0)
			vr::VRSettings()->SetInt32(kBounds, kAlpha, saved, &err);
		vr::VRSettings()->SetInt32(kOurs, kSaved, -1, &err);
	}
	roomShown = show;
	Log(show ? "quest1: chaperone shown (map tracking good)\n" : "quest1: chaperone hidden (map not tracking)\n");
}

//! Whether q1trackd's anchors hold the room in place right now (q1room.h), from its shared memory
bool RoomHeldByAnchors(double now)
{
	int fd = open(Q1TRACK_SHM_PATH, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool held = false;
	for (int i = 0; i < 5; i++) { // a seqlock: a copy made during an update is dropped
		q1track_shm m;
		uint32_t seq = 1;
		if (pread(fd, &m, sizeof(m), 0) != (ssize_t)sizeof(m) || m.magic != Q1TRACK_MAGIC || m.version != Q1TRACK_VERSION)
			break;
		if ((m.seq & 1) || pread(fd, &seq, sizeof(seq), offsetof(q1track_shm, seq)) != (ssize_t)sizeof(seq) || seq != m.seq)
			continue;
		held = fabs(now - m.update_ns * 1e-9) < 1.0 &&
		       chaperone::RoomConfirmed(m.room_state, m.room_anchors, m.room_err_m, m.room_err_deg);
		break;
	}
	close(fd);
	return held;
}

//! q1anchord's state and q1trackd's anchors decide (chaperone_show.h); no q1anchord or a stale file shows the room.
bool MapTrusted(double now)
{
	char buf[16] = {};
	struct stat st;
	FILE *f = fopen("/run/q1track/map-state", "r");
	if (f) {
		size_t n = fread(buf, 1, sizeof(buf) - 1, f);
		(void)n;
		fclose(f);
	}
	if (stat("/run/q1track/map-state", &st) != 0 || time(nullptr) - st.st_mtime > kStateStaleS)
		buf[0] = 0;
	mapTracking = strncmp(buf, "tracking", 8) == 0;
	return showRule.Update(buf, strncmp(buf, "bad", 3) == 0 && RoomHeldByAnchors(now), now);
}

double Now()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

double carryCheckS = 0;

//! A carry-over ends as soon as the engine is in the saved frame again (chaperone_anchor.h CarryEnds): looked at 10 times
//! a second while one holds, so the room comes back as soon as q1trackd's anchors confirm it.
void EndCarry(double now)
{
	if (!carried || now - carryCheckS < 0.1)
		return;
	carryCheckS = now;
	const bool confirmed = RoomHeldByAnchors(now);
	if (!chaperone::CarryEnds(mapTracking, confirmed))
		return;
	carried = false;
	Log(confirmed ? "quest1: the anchors confirm the room: back in the saved frame\n"
	              : "quest1: the saved map tracks: back in the saved frame\n");
}

std::string ChaperonePath()
{
	const char *home = getenv("HOME");
	return std::string(home ? home : "/home/steamos") + "/.local/share/Steam/config/chaperone_info.vrchap";
}

//! Once a second: whether a playspace is saved (floor_height.h), and the offset kept for the next start.
void CheckSaved()
{
	if (!vr::VRSettings())
		return;
	vr::EVRSettingsError err = vr::VRSettingsError_None;
	if (!baseRead) {
		const double v = vr::VRSettings()->GetFloat(kOurs, kBase, &err);
		if (err == vr::VRSettingsError_None && fabs(v) < 10)
			baseStored = v;
	}
	// before the new state: the second a playspace is committed in still writes the offset it was drawn with
	if (!gate.saved && (placed || floorSet) && !(fabs(baseY - baseStored) <= 0.005)) {
		baseStored = baseY;
		vr::VRSettings()->SetFloat(kOurs, kBase, (float)baseY, &err);
	}
	struct stat st = {};
	const std::string path = ChaperonePath();
	if (stat(path.c_str(), &st) != 0) {
		// a file that goes away for a moment while it is written again: what was saved stays saved ("Clear playspace"
		// writes one), and nothing may move the floor
		if (baseRead && gate.saved)
			return;
		st.st_mtim = {0, 0};
	}
	if (baseRead && st.st_mtim.tv_sec == savedMtime.tv_sec && st.st_mtim.tv_nsec == savedMtime.tv_nsec)
		return;
	savedMtime = st.st_mtim;
	q1json::Json root;
	const bool saved = st.st_mtim.tv_sec != 0 && !(q1json::ParseJsonFile(path.c_str(), root) && floorheight::NothingSaved(root));
	if (!baseRead && saved && !std::isnan(baseStored))
		baseY = baseStored;
	if (!baseRead || saved != gate.saved)
		Log(saved ? "quest1 floor: a playspace is saved: the floor is its own\n"
		          : "quest1 floor: no playspace saved: looking for the floor when the room view is shown\n");
	// cleared again: looked for again, from the height there is
	if (baseRead && !saved && gate.saved)
		placed = true, floorSet = floorFinished = false, floorUpdates = floorReports = 0, floorWornS = 0, standing.Stop();
	baseRead = true;
	gate.Saved(saved);
}

//! q1anchord (device/q1anchord.py) writes frame-state "static" once the saved map was the current one in this engine
//! session (or no map is saved yet), "unknown" until then, "anchor" when a map is saved but a worn wait of two
//! minutes found no relocalization. Meta's frame is used as is in static only. In unknown too until 2026-12-19, to wait
//! for the saved frame without putting the room on the head; but that frame's height is not the room's (chaperone_anchor.h),
//! for two minutes and then a jump (issue #131): the head is put in the room in both, at once, and going from unknown to
//! anchor moves nothing. map-state decides if the room is shown.
void CheckState(double now)
{
	if (now - stateCheckS < 1.0)
		return;
	stateCheckS = now;
	RestoreAlphaOnce();
	CheckSaved();
	ShowRoom(MapTrusted(now));
	char buf[16] = {};
	FILE *f = fopen("/run/q1track/frame-state", "r");
	if (f) {
		size_t n = fread(buf, 1, sizeof(buf) - 1, f);
		(void)n;
		fclose(f);
	}
	EndCarry(now);
	bool st = strncmp(buf, "static", 6) == 0;
	if (st != useStatic) {
		useStatic = st;
		if (useStatic && !mapTracking)
			carried = anchored; // the saved map was seen, but the engine is not in it now
		else if (!useStatic)
			anchored = carried; // else: anchored at the next valid worn pose
	}
}

//! The room setup's transform from the raw space (chaperone_anchor.h), from the file SteamVR keeps it in: universe 2,
//! the driver's. The identity without one.
chaperone::Standing ReadStanding()
{
	chaperone::Standing s;
	const std::string path = ChaperonePath();
	q1json::Json root;
	if (!q1json::ParseJsonFile(path.c_str(), root))
		return s;
	const q1json::Json *list = root.Get("universes");
	if (!list)
		return s;
	for (const q1json::Json &u : list->arr) {
		const q1json::Json *id = u.Get("universeID"), *st = u.Get("standing");
		if (!id || id->str != "2" || !st)
			continue;
		chaperone::Standing r;
		const q1json::Json *t = st->Get("translation"), *yawJ = st->Get("yaw");
		if (t && t->Numbers(r.t, 3) && yawJ && yawJ->type == q1json::Json::Num) {
			r.yaw = yawJ->num;
			r.known = true;
			return r;
		}
	}
	return s;
}

//! The eye height to anchor at: the user's last one in the room, or the default until one is known
double UserEyeHeight()
{
	vr::EVRSettingsError err = vr::VRSettingsError_None;
	const double h = vr::VRSettings() ? vr::VRSettings()->GetFloat(kOurs, kEyes, &err) : 0;
	return err == vr::VRSettingsError_None && chaperone::EyeHeight::Plausible(h) ? h : eyeHeight;
}

void SaveEyeHeight(double now)
{
	eyesSavedS = now;
	const chaperone::Standing s = ReadStanding();
	const double h = s.known ? eyes.AboveFloor(s) : 0;
	if (h == 0 || !vr::VRSettings() || fabs(h - UserEyeHeight()) < 0.03)
		return;
	vr::EVRSettingsError err = vr::VRSettingsError_None;
	vr::VRSettings()->SetFloat(kOurs, kEyes, (float)h, &err);
}

//! The raw space is not the tracking's frame: yaw and t lead to it
bool Moved() { return useStatic ? carried : anchored; }

//! Panels off = headset not worn (Monado creates the file before blanking, removes it at unblank).
bool Worn() { return access("/tmp/quest1-panels-off", F_OK) != 0; }

//! Really on a head: the panels' flag alone is absent before the panels were ever off (a first start: the headset still
//! on the table or in the hands, 2026-12-23), so the proximity sensor's too (Monado keeps it while uncovered).
bool OnHead() { return Worn() && access("/tmp/quest1-unworn", F_OK) != 0; }

//! Why there is no floor, a few times per start at most: after 20 s, 1, 3 and 10 minutes worn without one
void ReportNoFloor(double dt)
{
	static const double at[] = {20, 60, 180, 600};
	floorWornS += dt > 0 ? std::min(dt, 0.5) : 0;
	if (floorReports >= 4 || floorWornS < at[floorReports])
		return;
	floorReports++;
	char msg[280];
	if (!floorUpdates)
		snprintf(msg, sizeof(msg), "quest1 floor: none after %.0f s worn: no depth update (room view depth off, or no camera pictures)\n", floorWornS);
	else
		snprintf(msg, sizeof(msg), "quest1 floor: none after %.0f s worn: %u depth updates, %d counted (head moved): %s; best level %.1f m2 "
		         "on %d sides, %.2f m under the head, %.0f %% as many points under it\n",
		         floorWornS, floorUpdates, floorWhy.views, floorWhy.Text(), floorWhy.area, floorWhy.sides, floorWhy.head, 100 * floorWhy.below);
	Log(msg);
}

void Rot(const XrQuaternionf &q, double x, double y, double z, double out[3])
{
	// v + 2w(u x v) + 2 u x (u x v)
	double ux = q.x, uy = q.y, uz = q.z, w = q.w;
	double cx = uy * z - uz * y, cy = uz * x - ux * z, cz = ux * y - uy * x;
	out[0] = x + 2 * (w * cx + uy * cz - uz * cy);
	out[1] = y + 2 * (w * cy + uz * cx - ux * cz);
	out[2] = z + 2 * (w * cz + ux * cy - uy * cx);
}
} // namespace

void Quest1FrameInit(float h)
{
	std::lock_guard<std::mutex> l(mtx);
	eyeHeight = h;
	baseY = h;
}

void Quest1FrameUpdate(const XrPosef &head, bool positionTracked)
{
	std::lock_guard<std::mutex> l(mtx);
	double now = Now();
	CheckState(now);
	EndCarry(now);
	if (wasMoved && !Moved() && baseRead) {
		const double base = floorheight::BaseAfterCarry(gate.saved, baseY, t[1]);
		if (fabs(base - baseY) > 0.01) {
			char msg[120];
			snprintf(msg, sizeof(msg), "quest1 floor: Meta's frame again: its origin %.2f m above the floor, not %.2f\n", base, baseY);
			Log(msg);
		}
		baseY = base;
	}
	wasMoved = Moved();
	// where the head looks on the floor plane, also when looking up or down (then the up vector points forward /
	// backward)
	double f[3], u[3];
	Rot(head.orientation, 0, 0, -1, f);
	Rot(head.orientation, 0, 1, 0, u);
	const double s = f[1] < 0 ? 1 : -1;
	const double hx = f[0] + s * u[0], hz = f[2] + s * u[2];
	const double pos[3] = {head.position.x, head.position.y, head.position.z};
	const double heading = chaperone::Heading(head.orientation.w, head.orientation.y);
	if (frames.NewFrame(pos, heading, positionTracked, now) && haveRaw && (anchored || useStatic)) {
		const chaperone::Anchor a = chaperone::CarryOver(lastRaw, lastRawHeading, pos, heading);
		char msg[160];
		snprintf(msg, sizeof(msg), "quest1: the tracking changed its frame: the room stays (the frame moved %.2f %.2f %.2f m, "
		         "%.0f deg)\n", a.t[0] - (Moved() ? t[0] : 0), a.t[1] - (Moved() ? t[1] : baseY),
		         a.t[2] - (Moved() ? t[2] : 0), remainder(a.yaw - (Moved() ? yaw : 0), 2 * M_PI) * 180 / M_PI);
		Log(msg);
		yaw = a.yaw;
		memcpy(t, a.t, sizeof(t));
		if (useStatic)
			carried = true;
		wasMoved = Moved();
		// what was seen is in the old frame; a floor already used stays where the carry keeps it
		gate.Stale();
		floorFinished = floorFinished || floorSet;
	}
	bool worn = Worn();
	if (worn) {
		// put on again: where it is in the room is known as long as the tracking went on
		if (!wasWorn && offSinceS != 0 && now - offSinceS > kReanchorOffS && lostOff)
			reanchor = true;
		lostOff = false;
		offSinceS = 0;
		lastWornS = now;
	} else if (wasWorn || offSinceS == 0) {
		offSinceS = now;
		SaveEyeHeight(now);
		eyes.Reset();
	}
	wasWorn = worn;
	lostOff = lostOff || (!worn && !positionTracked);
	trackedNow = positionTracked;
	if (worn && positionTracked && Moved())
		t[1] += settle.Update(head.position.y + t[1], settleEyes, settleRoom, now - eyesS);
	// no playspace, no floor seen yet: a standing height for the head, rather than wherever the tracking started
	if (gate.Open() && !Moved() && !floorSet) {
		const bool onHead = OnHead();
		if ((!onHead || positionTracked) && standing.Update(onHead, head.position.y, UserEyeHeight(), now, baseY) && !placed) {
			placed = true;
			Log("quest1 floor: not seen yet: the head put at a standing height\n");
		}
	}
	if (gate.Open() && !floorSet && OnHead())
		ReportNoFloor(now - eyesS);
	double to;
	double &offset = Moved() ? t[1] : baseY;
	bool guess = false;
	if (gate.Take(offset, dashboardUp, worn, now, to, &guess)) {
		char msg[120];
		snprintf(msg, sizeof(msg), "quest1 floor: %s: the view moved %+.2f m up\n", guess ? "guessed" : "set", to - offset);
		Log(msg);
		offset = to;
		floorSet = !guess; // a guess: looked for on
		settle.Stop(), standing.Stop();
	}
	// the eye height: in the saved frame, while the engine is in it, nowhere else (chaperone_anchor.h)
	// (only above a floor that is one: the head put at a standing height would teach that height back)
	if (worn && positionTracked && useStatic && !carried && mapTracking && (gate.saved || floorSet)) {
		eyes.Update(head.position.y + baseY, now - eyesS, OnHead());
		if (now - eyesSavedS > 60)
			SaveEyeHeight(now); // vrserver may end while the headset is worn
	}
	eyesS = now;
	if (positionTracked) {
		const double c = Moved() ? cos(yaw) : 1, n = Moved() ? sin(yaw) : 0;
		lastRaw[0] = c * pos[0] + n * pos[2] + (Moved() ? t[0] : 0);
		lastRaw[1] = pos[1] + (Moved() ? t[1] : baseY);
		lastRaw[2] = -n * pos[0] + c * pos[2] + (Moved() ? t[2] : 0);
		haveRaw = true;
	}
	lastRawHeading = heading + (Moved() ? yaw : 0);
	const bool known = useStatic ? !carried || !reanchor : anchored && !reanchor;
	// (with no playspace saved, only on a head that is really there: StandingHeight's reason, floor_height.h)
	if (known || !positionTracked || !worn || (gate.Open() && !OnHead()) || access("/tmp/quest1-no-anchor", F_OK) == 0)
		return;

	if (hx * hx + hz * hz < 1e-4)
		return;
	settleRoom = ReadStanding();
	settleEyes = UserEyeHeight();
	const chaperone::Anchor a = chaperone::PutInRoom(pos, hx, hz, settleEyes, settleRoom);
	settle.Start();
	yaw = a.yaw;
	memcpy(t, a.t, sizeof(t));
	anchored = true;
	reanchor = false;
	wasMoved = Moved();
	// a frame the floor was not seen in
	gate.Stale();
	floorSet = floorFinished = false;
	char msg[120];
	snprintf(msg, sizeof(msg), "quest1: saved room not recognized: the head put at its centre, %.2f m up in the raw space\n",
	         pos[1] + t[1]);
	Log(msg);
}

void Quest1FrameApply(vr::DriverPose_t &pose)
{
	std::lock_guard<std::mutex> l(mtx);
	const bool anch = Moved();
	double a = anch ? yaw : 0;
	pose.qWorldFromDriverRotation.w = cos(a / 2);
	pose.qWorldFromDriverRotation.x = 0;
	pose.qWorldFromDriverRotation.y = sin(a / 2);
	pose.qWorldFromDriverRotation.z = 0;
	if (anch) {
		for (int i = 0; i < 3; i++)
			pose.vecWorldFromDriverTranslation[i] = t[i];
	} else {
		pose.vecWorldFromDriverTranslation[0] = pose.vecWorldFromDriverTranslation[2] = 0;
		pose.vecWorldFromDriverTranslation[1] = baseY;
	}
}

bool Quest1FrameFloorWanted()
{
	std::lock_guard<std::mutex> l(mtx);
	return gate.Open() && !floorSet && !floorFinished && trackedNow && floorUpdates < kFloorUpdatesMax && OnHead();
}

double Quest1FrameOffset()
{
	std::lock_guard<std::mutex> l(mtx);
	return Moved() ? t[1] : baseY;
}

void Quest1FrameFloorDepth(const float rawPose[12], double offset, const StereoDense &grid)
{
	// the finder is this thread's (the camera's): the lock is not held while it works, the pose thread wants it
	static floorheight::Finder finder;
	static unsigned generation = 0;
	static double since = 0;
	double pose[12];
	for (int i = 0; i < 12; i++)
		pose[i] = rawPose[i];
	const double now = Now();
	{
		std::lock_guard<std::mutex> l(mtx);
		if (generation != gate.generation)
			finder.Reset(), generation = gate.generation, since = 0;
		if (!gate.Open() || floorFinished || finder.Done() || !trackedNow || !OnHead())
			return;
		pose[7] -= offset; // the tracking's own heights: ours move
	}
	if (since == 0)
		since = now;
	floorheight::Result r;
	const bool found = finder.Add(pose, grid, r);
	std::lock_guard<std::mutex> l(mtx);
	floorUpdates++, floorWhy = finder.LastWhy();
	if (!found || generation != gate.generation || !gate.Open())
		return;
	gate.Decide(-r.y, now, r.guess);
	char msg[200];
	snprintf(msg, sizeof(msg), "quest1 floor: %s: %.2f m under the head at its highest, %.1f m2 seen, %d depth updates, %.0f s\n",
	         r.guess ? "not sure yet, a guess" : r.refined ? "a lower floor showed" : "found", r.head, r.area, r.views, now - since);
	Log(msg);
}

void Quest1FrameDashboard(bool up)
{
	std::lock_guard<std::mutex> l(mtx);
	dashboardUp = up;
}

void Quest1FrameRoomSetup(bool committed)
{
	std::lock_guard<std::mutex> l(mtx);
	if (committed) {
		stateCheckS = 0;
		return;
	}
	if (!gate.held && !gate.saved)
		Log("quest1 floor: a room setup starts: the floor stays as it is\n");
	gate.RoomSetup();
}
