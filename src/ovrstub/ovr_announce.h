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
