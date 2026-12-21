// ovr_power.h: when ovrstub tells a client of vrpowermanager RUNNING before STANDBY. Plain C, tested by test_ovr_power.c.
//
// trackingservice powers the cameras on only when it is told RUNNING, as at the boot. One that started again by itself
// was told STANDBY alone, and the head stayed without a position until the next sleep (2026-12-22, seen by restarting it:
// status 85, rotation only). But with the panels off the cameras have no frame sync: a trackingservice told RUNNING then
// waits for them, and its own watchdog ends it 16 s later. So RUNNING is owed until the panels are on.
#pragma once

#define OVR_RUNNING 1
#define OVR_SLEEP 3

/* A client came while ovrstub is in `state` (`then`: the state it goes to a second after RUNNING, 0 none). 1: RUNNING
 * first, for this client; 0: `state` as it is, RUNNING maybe owed. In SLEEP nothing changes: the wake says RUNNING. */
static inline int ovr_client_came(int state, int then, int panels_off, int *owed)
{
	if (!then || state == OVR_SLEEP)
		return 0;
	if (state != OVR_RUNNING && panels_off) {
		*owed = 1;
		return 0;
	}
	*owed = 0;
	return 1;
}

/* Once a second: 1 when the RUNNING owed is due (then `then` again a second later). */
static inline int ovr_running_due(int state, int panels_off, int *owed)
{
	if (!*owed || panels_off || state == OVR_SLEEP)
		return 0;
	*owed = 0;
	return state != OVR_RUNNING;
}
