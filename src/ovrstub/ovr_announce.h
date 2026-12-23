/* When a controller may be announced to trackingservice, asked once a second (ovrstub.c, remote_announce).
 *
 * trackingservice looks for the controller's factory calibration at the first onStatus only. The sensors HAL reads it over the
 * radio, about a second after the controller connected, and keeps it in a file: on a headset that has met its controllers
 * before, it is there from the start. At the first start of a new installation (2026-12-23) the left controller was announced
 * 1.1 s before its file was written: "Could not load factory calibration for controller", and it never had a pose nor a button
 * in that start, battery out and in included. The right one, announced a second later, worked.
 *
 * So: once the file has been there for a second (it is complete), or after OVR_CAL_WAIT_S without one, as before. */
#pragma once

#define OVR_CAL_WAIT_S 20

static inline int ovr_announce_due(int there, int *seen, int *waited)
{
	if (there && ++*seen >= (*waited ? 2 : 1))
		return 1;
	if (!there)
		*seen = 0;
	return ++*waited >= OVR_CAL_WAIT_S;
}

/* A line of /run/q1track/controllers (fakelogd): "<id> <1 left|2 right> <1 connected|0 not> ..." */
struct ovr_ctl {
	char id[17];
	int sub, conn;
};

/* The controller of a hand, among the lines: -1 without one. Two can be paired for one hand (a Quest 2 controller beside the Quest 1
 * one, 2026-12-23: Steam pairs the new one and unpairs nothing). Each line then threw the other out, once a second, and neither was
 * ever announced. The connected one is it; with both or none connected the one there is already, else the last. */
static inline int ovr_pick(const struct ovr_ctl *l, int n, int sub, const char *current)
{
	int best = -1, rank = -1;
	for (int i = 0; i < n; i++) {
		if (l[i].sub != sub)
			continue;
		const char *a = l[i].id, *b = current;
		while (*a && *a == *b)
			a++, b++;
		const int r = (l[i].conn ? 2 : 0) + (*a == *b);
		if (r >= rank)
			best = i, rank = r;
	}
	return best;
}

/* A client of vrpowermanager died. trackingservice finds ovrstub's OVRRemoteService as it starts, registers its callback there, and then
 * puts a service of its own under the same name ("ALREADY REGISTERED, OVERRIDE"), for libossdk. When it ends the name is gone with it:
 * the next one found nobody, and no controller was announced to it until the headset was restarted: no pose of Meta's for any (2026-12-23,
 * worn: BR_DEAD_REPLY at each onStatus). So ovrstub registers its own again, once servicemanager has dropped the dead one's (its notice
 * of the death takes away whatever has the name) and long before a new trackingservice looks (2 s at the least).
 * `died`: the client's pid, `remote`: who had registered the callback, 0 nobody. */
#define OVR_REMOTE_BACK_LOOKS 5

static inline int ovr_remote_gone(int died, int remote)
{
	return !remote || died == remote;
}
