// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_MSICLAWRGB_H
#define CHIAKI_MSICLAWRGB_H

#include <chiaki/log.h>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

struct MsiClawRgbConfig
{
	bool sync_sticks = false;          // stick rings follow the DualSense light bar
	unsigned stick_brightness = 100;   // 0-100, applied to the mirrored colour
	bool buttons_custom = false;       // ABXY uses its own colour, not the light bar
	std::array<uint8_t, 3> buttons_color{255, 255, 255};
	unsigned buttons_brightness = 100; // 0-100
};

// Session-scoped, opt-in Windows HID lighting for the MSI Claw.
// Restores the original RAM lighting when destroyed.
class MsiClawRgb
{
public:
	MsiClawRgb(ChiakiLog *log, const MsiClawRgbConfig &config);
	~MsiClawRgb();
	void SetColor(const uint8_t rgb[3]);

private:
	void Run();
	ChiakiLog *log;
	const MsiClawRgbConfig config;
	std::mutex mutex;
	std::condition_variable changed;
	std::array<uint8_t, 3> color{};
	bool pending = false;
	bool stopping = false;
	std::thread worker;
};

#endif
