// q1wmr_shm.h: Windows Mixed Reality controllers, from q1wmrd (src/q1wmr) to driver_quest1 (wmr.cpp).
//
// q1wmrd reads each controller over Bluetooth (hidraw), applies its factory IMU calibration and fuses its IMU into an
// orientation; it writes one slot per hand here. driver_quest1 tracks the controllers (their LEDs in the cameras, these
// samples between) and gives them to SteamVR, and writes the haptic requests back (the file is 0666: vrserver runs as
// steamos, q1wmrd as root). Plain C: both sides include it.
#pragma once
#include <stdint.h>

#ifndef Q1WMR_SHM_PATH /* a test sets its own (tools/headset-dev/wmr_sandbox.cpp) */
#define Q1WMR_SHM_PATH "/dev/shm/quest1-wmr"
#endif
#define Q1WMR_SHM_MAGIC 0x31524d57u /* "WMR1" */
#define Q1WMR_SHM_VERSION 8
#define Q1WMR_MAX_LEDS 32
#define Q1WMR_IMU_RING 32 /* ~280 ms of samples at the controller's ~115 a second */
#define Q1WMR_LED_RING 4

//! the controller models (USB product ids, vendor 0x045e but for the last)
enum q1wmr_kind
{
	Q1WMR_KIND_NONE = 0,
	Q1WMR_KIND_REFERENCE = 1, //!< 0x065b: Microsoft's reference design (Acer, Dell, HP G1, Lenovo...)
	Q1WMR_KIND_ODYSSEY = 2,   //!< 0x065d: Samsung Odyssey
	Q1WMR_KIND_G2 = 3,        //!< 0x066a: HP Reverb G2 (no trackpad; A/B or X/Y, analog grip)
	Q1WMR_KIND_SENSE = 4,     //!< Sony's 0x0e45 / 0x0e46: PlayStation VR2 Sense (src/q1sense)
	Q1WMR_KINDS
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
	// the Sense: its lower and upper face buttons are PRIMARY and SECONDARY, Create / Options MENU; and what is touched
	Q1WMR_BTN_PRIMARY_TOUCH = 0x400,
	Q1WMR_BTN_SECONDARY_TOUCH = 0x800,
	Q1WMR_BTN_TRIGGER_TOUCH = 0x1000,
	Q1WMR_BTN_SQUEEZE_TOUCH = 0x2000,
	Q1WMR_BTN_STICK_TOUCH = 0x4000,
};

//! One IMU sample
struct q1wmr_imu_sample
{
	//! CLOCK_MONOTONIC time of the sample: the controller's clock mapped with the Bluetooth link's smallest delay
	//! (q1wmr_ledsync.h, TimeSync), not the report's arrival (a few ms later, and jittery)
	int64_t time_ns;
	float q[4];       //!< orientation, as q1wmr_controller::q
	float lin_acc[3]; //!< acceleration without gravity, m/s^2, in the orientation's frame (y up, yaw arbitrary)
	float gyro[3];    //!< rad/s, controller axes, bias removed
};

//! One LED control packet q1wmrd sent: for which exposure, its flash time against it (q1wmrd's measured phase plus
//! adj_us) and its pulse. For diagnostics (tools/headset-dev/wmrrec.c).
struct q1wmr_led_sent
{
	int64_t exposure_ns; //!< CLOCK_MONOTONIC
	int32_t offset_us; //!< the phase used, from the exposure (kLedPhaseNs)
	uint32_t pulse;
};

struct q1wmr_controller
{
	uint32_t seq;       //!< odd while the writer fills the slot
	uint32_t connected; //!< 1 while the controller is connected and its calibration read
	uint32_t kind;      //!< enum q1wmr_kind
	uint32_t buttons;   //!< enum q1wmr_button bits
	int64_t time_ns;    //!< CLOCK_MONOTONIC time of the last IMU sample (as q1wmr_imu_sample::time_ns)
	//! orientation w, x, y, z: the controller (OpenXR axes: x right, y up, z back, origin at its IMU) in a frame whose
	//! y is up (gravity) and whose yaw is arbitrary (the IMU alone does not see it)
	float q[4];
	float ang_vel[3]; //!< rad/s, in that same gravity-aligned frame
	float trigger;    //!< 0..1
	float squeeze;    //!< 0..1 (G2: analog; others: the click; Sense: how close the fingers are, 0.7 and more just held)
	float stick[2];   //!< -1..1, y up
	float pad[2];     //!< -1..1, y up; 0 when not touched. Sense: [0] how close the index finger is to the trigger, 0..1
	//! the battery strength, 0..255 (report 0x01's HID usage Battery Strength, page 6 usage 0x20). It sags while the
	//! controller works: 189 at rest, 156 after 20 s of use (2026-12-18); the driver smooths it.
	uint32_t battery;
	uint32_t samples; //!< IMU samples since connection
	//! written by driver_quest1: a vibration of haptic_amplitude (0..1) for haptic_seconds, each time haptic_seq changes
	uint32_t haptic_seq;
	float haptic_amplitude;
	float haptic_seconds;
	//! 1 while the controller's firmware rests (put down: a report every 50 ms, its LEDs off; q1wmr_ledsync.h,
	//! RestDetector)
	uint32_t asleep;
	//! the LEDs, from the configuration (q1wmrd): OpenXR axes, origin at the IMU, metres; normals unit
	uint32_t led_count;
	//! written by driver_quest1 while SteamVR runs: the brightness (1..399) q1wmrd asks the controller to
	//! flash on each CONTROLLER exposure (docs/wmr-controllers.md, "Optical tracking"); 0: no LED control sent
	uint32_t led_pulse;
	//! written by driver_quest1: 1 while this controller has the place of its hand's Touch controller. Nothing reads it:
	//! src/q1track/q1wmrhal.c puts the Touch controller to sleep from q1vtouch_shm.h's `on`. Until 2026-12-20 this was `hidden`, a WMR controller kept from Meta's tracking.
	uint32_t touch_off;
	float led_pos[Q1WMR_MAX_LEDS][3];
	float led_normal[Q1WMR_MAX_LEDS][3];
	//! the centre of the LED ring (the configuration's origin) in that frame, m: ~11 cm in front of the IMU, which is
	//! in the handle (q1wmr_proto.h, SensorPosition)
	float ring_pos[3];
	//! q1wmrd: CLOCK_MONOTONIC time of the exposure its last LED control packet was for (0: none sent)
	int64_t led_exposure_ns;
	//! q1wmrd: the last packets sent, led_sent[(led_sent_count - 1) % Q1WMR_LED_RING] the newest
	uint32_t led_sent_count;
	uint32_t imu_count; //!< q1wmrd: IMU samples written to imu[], imu[(imu_count - 1) % Q1WMR_IMU_RING] the newest
	struct q1wmr_led_sent led_sent[Q1WMR_LED_RING];
	struct q1wmr_imu_sample imu[Q1WMR_IMU_RING];
};

struct q1wmr_shm
{
	uint32_t magic;   //!< Q1WMR_SHM_MAGIC, written last at creation
	uint32_t version; //!< Q1WMR_SHM_VERSION
	uint32_t pid;     //!< q1wmrd's process id
	//! written by driver_quest1: when each hand's LEDs flash, us from the exposure, found from what the cameras see
	//! (wmr_leds.h, Phase); 0: q1wmrd's own (kLedPhaseNs). In the padding that was there (2026-12-20): the layout and
	//! its readers are unchanged.
	int16_t led_phase_us[2];
	struct q1wmr_controller hand[2]; //!< [0] left, [1] right
};
