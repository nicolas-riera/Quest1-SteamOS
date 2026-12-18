// q1wmr_shm.h: Windows Mixed Reality controllers, from q1wmrd (src/q1wmr) to driver_quest1 (wmr.cpp).
//
// q1wmrd reads each controller over Bluetooth (hidraw), applies its factory IMU calibration and fuses its IMU into an
// orientation; it writes one slot per hand here. driver_quest1 places the controllers (arm model, then optical
// tracking) and gives them to SteamVR, and writes the haptic requests back (the file is 0666: vrserver runs as
// steamos, q1wmrd as root). Plain C: both sides include it.
#pragma once
#include <stdint.h>

#define Q1WMR_SHM_PATH "/dev/shm/quest1-wmr"
#define Q1WMR_SHM_MAGIC 0x31524d57u /* "WMR1" */
#define Q1WMR_SHM_VERSION 3
#define Q1WMR_MAX_LEDS 32

//! the controller models (USB product ids, vendor 0x045e)
enum q1wmr_kind
{
	Q1WMR_KIND_NONE = 0,
	Q1WMR_KIND_REFERENCE = 1, //!< 0x065b: Microsoft's reference design (Acer, Dell, HP G1, Lenovo...)
	Q1WMR_KIND_ODYSSEY = 2,   //!< 0x065d: Samsung Odyssey
	Q1WMR_KIND_G2 = 3,        //!< 0x066a: HP Reverb G2 (no trackpad; A/B or X/Y, analog grip)
};

//! q1wmr_controller::buttons
enum q1wmr_button
{
	Q1WMR_BTN_STICK = 0x001,     //!< thumbstick click
	Q1WMR_BTN_HOME = 0x002,      //!< the Windows button
	Q1WMR_BTN_MENU = 0x004,      //!< the menu button
	Q1WMR_BTN_SQUEEZE = 0x008,   //!< grip click
	Q1WMR_BTN_PAD_CLICK = 0x010, //!< trackpad click (reference, Odyssey)
	Q1WMR_BTN_PAD_TOUCH = 0x040, //!< trackpad touch (reference, Odyssey)
	Q1WMR_BTN_PRIMARY = 0x100,   //!< A (right) / X (left), G2
	Q1WMR_BTN_SECONDARY = 0x200, //!< B (right) / Y (left), G2
};

struct q1wmr_controller
{
	uint32_t seq;       //!< odd while the writer fills the slot
	uint32_t connected; //!< 1 while the controller is connected and its calibration read
	uint32_t kind;      //!< enum q1wmr_kind
	uint32_t buttons;   //!< enum q1wmr_button bits
	int64_t time_ns;    //!< CLOCK_MONOTONIC time of the last IMU sample (when its report arrived)
	//! orientation w, x, y, z: the controller (OpenXR axes: x right, y up, z back, origin at its IMU) in a frame whose
	//! y is up (gravity) and whose yaw is arbitrary (the IMU alone does not see it)
	float q[4];
	float ang_vel[3]; //!< rad/s, in that same gravity-aligned frame
	float trigger;    //!< 0..1
	float squeeze;    //!< 0..1 (G2: analog; others: the click)
	float stick[2];   //!< -1..1, y up
	float pad[2];     //!< -1..1, y up; 0 when not touched
	//! the battery strength, 0..255 (report 0x01's HID usage Battery Strength, page 6 usage 0x20). It sags while the
	//! controller works: 189 at rest, 156 after 20 s of use (2026-12-18); the driver smooths it.
	uint32_t battery;
	uint32_t samples; //!< IMU samples since connection
	//! written by driver_quest1: a vibration of haptic_amplitude (0..1) for haptic_seconds, each time haptic_seq changes
	uint32_t haptic_seq;
	float haptic_amplitude;
	float haptic_seconds;
	uint32_t _pad2;
	//! the LEDs, from the configuration (q1wmrd): body frame (OpenXR axes, origin at the IMU), metres; normals unit
	uint32_t led_count;
	//! written by driver_quest1 while it looks for the LEDs: the pulse length (1..399) q1wmrd asks the controller to
	//! flash on each CONTROLLER exposure (docs/wmr-controllers.md, "Optical tracking"); 0: no LED control sent
	uint32_t led_pulse;
	float led_pos[Q1WMR_MAX_LEDS][3];
	float led_normal[Q1WMR_MAX_LEDS][3];
	//! q1wmrd: CLOCK_MONOTONIC time of the exposure its last LED control packet was for (0: none sent)
	int64_t led_exposure_ns;
};

struct q1wmr_shm
{
	uint32_t magic;   //!< Q1WMR_SHM_MAGIC, written last at creation
	uint32_t version; //!< Q1WMR_SHM_VERSION
	uint32_t pid;     //!< q1wmrd's process id
	uint32_t _pad;
	struct q1wmr_controller hand[2]; //!< [0] left, [1] right
};
