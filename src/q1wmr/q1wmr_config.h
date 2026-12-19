// q1wmr_config.h: what q1wmrd takes from a WMR controller's configuration block (the JSON of block 2, once
// de-obfuscated): the IMU calibration and the LEDs (positions and normals, metres, in the controller's WMR axes:
// x right, y down, z forward). As Monado's wmr_config.c (BSL-1.0, see q1wmr_proto.h): the constant terms of the
// temperature models.
#pragma once

#include <string>
#include <vector>

#include "../steamvr-quest1/q1json.h"
#include "q1wmr_proto.h"

namespace q1wmr {

struct Led
{
	double pos[3], normal[3];
};

struct Config
{
	ImuCal imu;
	bool hasAcc = false, hasGyro = false;
	std::vector<Led> leds;
};

inline bool ParseSensor(const q1json::Json &s, SensorCal &c)
{
	const q1json::Json *rt = s.Get("Rt"), *mix = s.Get("MixingMatrixTemperatureModel"), *bias = s.Get("BiasTemperatureModel");
	const q1json::Json *rot = rt ? rt->Get("Rotation") : nullptr, *t = rt ? rt->Get("Translation") : nullptr;
	double m[36], b[12];
	if (!rot || !mix || !bias || !rot->Numbers(c.rot, 9) || !mix->Numbers(m, 36) || !bias->Numbers(b, 12))
		return false;
	for (int i = 0; i < 9; i++)
		c.mix[i] = m[4 * i];
	for (int i = 0; i < 3; i++)
		c.bias[i] = b[4 * i];
	if (!t || !t->Numbers(c.t, 3))
		c.t[0] = c.t[1] = c.t[2] = 0;
	return true;
}

//! The configuration's JSON (trailing NULs allowed). False when it has no usable IMU calibration.
inline bool ParseConfig(const char *json, size_t n, Config &out)
{
	while (n && json[n - 1] == 0)
		n--;
	q1json::Json root;
	q1json::JsonParser jp{json, json + n};
	if (!jp.Value(root))
		return false;
	const q1json::Json *ci = root.Get("CalibrationInformation");
	const q1json::Json *sensors = ci ? ci->Get("InertialSensors") : nullptr;
	if (!sensors || sensors->type != q1json::Json::Arr)
		return false;
	for (const q1json::Json &s : sensors->arr) {
		const q1json::Json *type = s.Get("SensorType");
		if (!type || type->type != q1json::Json::Str)
			continue;
		if (type->str == "CALIBRATION_InertialSensorType_Accelerometer")
			out.hasAcc = ParseSensor(s, out.imu.acc);
		else if (type->str == "CALIBRATION_InertialSensorType_Gyro")
			out.hasGyro = ParseSensor(s, out.imu.gyro);
	}
	if (const q1json::Json *leds = ci->Get("ControllerLeds"))
		if (leds->type == q1json::Json::Arr)
			for (const q1json::Json &l : leds->arr) {
				Led led;
				const q1json::Json *p = l.Get("Position"), *nm = l.Get("Normal");
				if (p && nm && p->Numbers(led.pos, 3) && nm->Numbers(led.normal, 3))
					out.leds.push_back(led);
			}
	return out.hasAcc && out.hasGyro;
}

} // namespace q1wmr
