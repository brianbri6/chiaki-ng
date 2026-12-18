// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "msiclawrgb.h"
#include <SDL_hidapi.h>
#include <algorithm>
#include <chrono>
#include <memory>

namespace
{
using namespace std::chrono;
using Report = std::array<uint8_t, 64>;
using Lighting = std::array<uint8_t, 32>;
using Color = std::array<uint8_t, 3>;

// Windows RAM profile layout (not the persistent profile used by Linux):
// https://github.com/Stev3FrencH/ClawConfigurator/blob/main/docs/hardware-notes.md
// Firmware layout threshold independently documented in Linux hid-msi.c.
// Only the newer layout is enabled in this experimental implementation.
constexpr unsigned ProfileOffset = 0x024a;
constexpr unsigned ProfilePage = 0;
constexpr unsigned Vendor = 0x0db0;
constexpr unsigned Product = 0x1901;
constexpr unsigned UsagePage = 0xffa0;
constexpr unsigned Usage = 1;
constexpr auto ReadTimeout = milliseconds(500);
constexpr auto ColorInterval = milliseconds(100);

bool HasNewLayout(unsigned version)
{
	const unsigned major = version >> 8;
	const unsigned minor = version & 0xff;
	return (major == 1 && minor >= 0x66)
		|| (major == 2 && minor >= 0x17)
		|| major == 3;
}

using HidHandle = std::unique_ptr<SDL_hid_device, decltype(&SDL_hid_close)>;

HidHandle Open(ChiakiLog *log)
{
	auto *devices = SDL_hid_enumerate(Vendor, Product);
	HidHandle result(nullptr, SDL_hid_close);
	for(auto *dev = devices; dev; dev = dev->next)
	{
		if(dev->usage_page != UsagePage || dev->usage != Usage || !dev->path)
			continue;
		if(!HasNewLayout(dev->release_number))
		{
			CHIAKI_LOGW(log, "MSI Claw RGB: unverified HID firmware 0x%04x, skipping", unsigned(dev->release_number));
			continue;
		}
		result.reset(SDL_hid_open_path(dev->path, 0));
		if(result)
		{
			CHIAKI_LOGI(log, "MSI Claw RGB: opened vendor HID firmware 0x%04x", unsigned(dev->release_number));
			break;
		}
	}
	SDL_hid_free_enumeration(devices);
	return result;
}

Report MakeReport(uint8_t opcode)
{
	Report report{};
	report[0] = 0x0f;
	report[3] = 0x3c;
	report[4] = opcode;
	report[5] = ProfilePage;
	report[6] = ProfileOffset >> 8;
	report[7] = ProfileOffset & 0xff;
	report[8] = Lighting{}.size();
	return report;
}

bool Read(SDL_hid_device *dev, Lighting &lighting)
{
	const auto request = MakeReport(0x04);
	if(SDL_hid_write(dev, request.data(), request.size()) != int(request.size()))
		return false;
	const auto deadline = steady_clock::now() + ReadTimeout;
	while(steady_clock::now() < deadline)
	{
		Report reply{};
		const int count = SDL_hid_read_timeout(dev, reply.data(), reply.size(), 50);
		if(count < 0)
			return false;
		if(count < int(9 + lighting.size()) || reply[0] != 0x10 || reply[4] != 0x05
			|| reply[5] != request[5] || reply[6] != request[6]
			|| reply[7] != request[7] || reply[8] != request[8])
			continue;
		std::copy_n(reply.begin() + 9, lighting.size(), lighting.begin());
		return true;
	}
	return false;
}

bool Write(SDL_hid_device *dev, const Lighting &lighting)
{
	// 0x21 writes RAM only. Never send the flash/ROM commit opcode 0x22.
	auto report = MakeReport(0x21);
	std::copy(lighting.begin(), lighting.end(), report.begin() + 9);
	return SDL_hid_write(dev, report.data(), report.size()) == int(report.size());
}

bool Valid(const Lighting &lighting)
{
	// Active animation index, frame count, 9 zones, inverted speed, brightness.
	// Reject any unknown layout before sending a write.
	return lighting[0] <= 3 && lighting[1] >= 1 && lighting[1] <= 8
		&& lighting[2] == 9 && lighting[3] <= 20 && lighting[4] <= 100;
}

Lighting Solid(const Lighting &original, const Color &color)
{
	auto lighting = original;
	lighting[0] = 0; // animation 0
	lighting[1] = 1; // static, single frame
	// Keep factory speed and brightness (honor the user's LED brightness).
	for(size_t zone = 0; zone < 9; ++zone)
		std::copy(color.begin(), color.end(), lighting.begin() + 5 + zone * 3);
	return lighting;
}
}

MsiClawRgb::MsiClawRgb(ChiakiLog *log) : log(log), worker(&MsiClawRgb::Run, this)
{
}

MsiClawRgb::~MsiClawRgb()
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		stopping = true;
	}
	changed.notify_one();
	worker.join();
}

void MsiClawRgb::SetColor(const uint8_t rgb[3])
{
	const Color next{rgb[0], rgb[1], rgb[2]};
	{
		std::lock_guard<std::mutex> lock(mutex);
		color = next;
		pending = true;
	}
	changed.notify_one();
}

void MsiClawRgb::Run()
{
	auto dev = Open(log);
	if(!dev)
	{
		CHIAKI_LOGW(log, "MSI Claw RGB: compatible vendor HID not found");
		return;
	}
	Lighting original{};
	if(!Read(dev.get(), original) || !Valid(original))
	{
		CHIAKI_LOGW(log, "MSI Claw RGB: unknown RAM lighting profile; no writes made");
		return;
	}
	Lighting expected = original;
	bool modified = false;
	auto next_update = steady_clock::now();
	for(;;)
	{
		Color rgb;
		{
			std::unique_lock<std::mutex> lock(mutex);
			changed.wait(lock, [this] { return stopping || pending; });
			changed.wait_until(lock, next_update, [this] { return stopping; });
			if(stopping)
				break;
			rgb = color;
			pending = false;
		}
		const auto desired = Solid(original, rgb);
		if(desired == expected)
			continue;
		// Do not fight MSI Center M or overwrite a profile changed externally.
		Lighting current{};
		if(!Read(dev.get(), current) || current != expected)
		{
			CHIAKI_LOGW(log, "MSI Claw RGB: profile changed or unreadable; stopping mirror");
			break;
		}
		if(!Write(dev.get(), desired))
		{
			CHIAKI_LOGW(log, "MSI Claw RGB: failed to send RAM lighting report");
			break;
		}
		expected = desired;
		modified = true;
		if(!Read(dev.get(), current) || current != desired)
		{
			CHIAKI_LOGW(log, "MSI Claw RGB: lighting write did not verify");
			break;
		}
		next_update = steady_clock::now() + ColorInterval;
	}
	if(modified)
	{
		Lighting current{};
		// Only restore if the firmware is still displaying our last written profile.
		if(Read(dev.get(), current) && current == expected && current != original)
		{
			if(!Write(dev.get(), original) || !Read(dev.get(), current) || current != original)
				CHIAKI_LOGW(log, "MSI Claw RGB: original lighting restore failed");
			else
				CHIAKI_LOGI(log, "MSI Claw RGB: original lighting restored");
		}
	}
}
