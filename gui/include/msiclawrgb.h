// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_MSICLAWRGB_H
#define CHIAKI_MSICLAWRGB_H

#include <chiaki/log.h>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

// Session-scoped, opt-in Windows HID light-bar mirror.
class MsiClawRgb
{
public:
	explicit MsiClawRgb(ChiakiLog *log);
	~MsiClawRgb();
	void SetColor(const uint8_t rgb[3]);

private:
	void Run();
	ChiakiLog *log;
	std::mutex mutex;
	std::condition_variable changed;
	std::array<uint8_t, 3> color{};
	bool pending = false;
	bool stopping = false;
	std::thread worker;
};

#endif
