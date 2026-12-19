// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "msiclawrgb.h"
#include <SDL_hidapi.h>
#include <SDL_hints.h>
#include <string>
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
// Lighting offset depends on firmware, same thresholds as Linux hid-msi.c:
// 0x024A on newer firmware, 0x01FA on older firmware. The byte layout of the
// first 32 bytes is the same at both offsets; Valid() rejects anything else.
constexpr unsigned ProfileOffsetNew = 0x024a;
constexpr unsigned ProfileOffsetOld = 0x01fa;
// Profile slot: ClawConfigurator used 0 (Claw 8 EX), Linux hid-msi uses 1.
// Probe in this order and use the first slot holding a valid lighting block.
constexpr uint8_t ProfilePages[] = {0, 1, 2};
constexpr unsigned Vendor = 0x0db0;

// Vendor config interfaces per controller mode (the Claw changes PID by mode).
struct Interface { unsigned product, usage_page, usage; const char *mode; };
constexpr Interface Interfaces[] = {
	{0x1901, 0xffa0, 0x0001, "XInput"},
	{0x1902, 0xfff0, 0x0040, "DirectInput"},
};
constexpr auto ReadTimeout = milliseconds(500);
constexpr auto ColorInterval = milliseconds(100);

unsigned LightingOffset(unsigned version)
{
	const unsigned major = version >> 8;
	const unsigned minor = version & 0xff;
	const bool is_new = (major == 1 && minor >= 0x66)
		|| (major == 2 && minor >= 0x17)
		|| major >= 3;
	return is_new ? ProfileOffsetNew : ProfileOffsetOld;
}

using HidHandle = std::unique_ptr<SDL_hid_device, decltype(&SDL_hid_close)>;

// SDL3 (used through sdl2-compat) only enumerates game controllers by default,
// which hides the Claw's vendor-defined config interface. Lift that filter for
// this one enumeration only, then put the previous value back.
constexpr const char *OnlyControllersHint = "SDL_HIDAPI_ENUMERATE_ONLY_CONTROLLERS";

SDL_hid_device_info *EnumerateAll(unsigned short vendor)
{
	const char *old_value = SDL_GetHint(OnlyControllersHint);
	const bool had_value = old_value != nullptr;
	const std::string saved = had_value ? old_value : "";
	SDL_SetHint(OnlyControllersHint, "0");
	auto *devices = SDL_hid_enumerate(vendor, 0);
	if(had_value)
		SDL_SetHint(OnlyControllersHint, saved.c_str());
	else
		SDL_ResetHint(OnlyControllersHint);
	return devices;
}

HidHandle Open(ChiakiLog *log, unsigned &offset)
{
	auto *devices = EnumerateAll(Vendor);
	if(!devices)
		CHIAKI_LOGW(log, "MSI Claw RGB: no HID interfaces with vendor 0x%04x were listed", Vendor);
	HidHandle result(nullptr, SDL_hid_close);
	for(auto *dev = devices; dev; dev = dev->next)
		CHIAKI_LOGI(log, "MSI Claw RGB: found HID %04x:%04x fw 0x%04x usage %04x:%04x",
			unsigned(dev->vendor_id), unsigned(dev->product_id), unsigned(dev->release_number),
			unsigned(dev->usage_page), unsigned(dev->usage));
	for(const auto &want : Interfaces)
	{
		for(auto *dev = devices; dev && !result; dev = dev->next)
		{
			if(dev->product_id != want.product || dev->usage_page != want.usage_page
				|| dev->usage != want.usage || !dev->path)
				continue;
			result.reset(SDL_hid_open_path(dev->path, 0));
			if(result)
			{
				offset = LightingOffset(dev->release_number);
				CHIAKI_LOGI(log, "MSI Claw RGB: opened %s config HID, firmware 0x%04x, lighting at 0x%04x",
					want.mode, unsigned(dev->release_number), offset);
			}
		}
		if(result)
			break;
	}
	SDL_hid_free_enumeration(devices);
	return result;
}

Report MakeReport(uint8_t opcode, uint8_t page, unsigned offset)
{
	Report report{};
	report[0] = 0x0f;
	report[3] = 0x3c;
	report[4] = opcode;
	report[5] = page;
	report[6] = offset >> 8;
	report[7] = offset & 0xff;
	report[8] = Lighting{}.size();
	return report;
}

bool Read(SDL_hid_device *dev, uint8_t page, unsigned offset, Lighting &lighting)
{
	const auto request = MakeReport(0x04, page, offset);
	if(SDL_hid_write(dev, request.data(), request.size()) != int(request.size()))
		return false;
	const auto deadline = steady_clock::now() + ReadTimeout;
	while(steady_clock::now() < deadline)
	{
		Report reply{};
		const int count = SDL_hid_read_timeout(dev, reply.data(), reply.size(), 50);
		if(count < 0)
			return false;
		if(count < int(9 + lighting.size()) || reply[0] != 0x10 || reply[3] != 0x3c || reply[4] != 0x05
			|| reply[5] != request[5] || reply[6] != request[6]
			|| reply[7] != request[7] || reply[8] != request[8])
			continue;
		std::copy_n(reply.begin() + 9, lighting.size(), lighting.begin());
		return true;
	}
	return false;
}

bool Write(SDL_hid_device *dev, uint8_t page, unsigned offset, const Lighting &lighting)
{
	// 0x21 writes RAM only. Never send the flash/ROM commit opcode 0x22.
	auto report = MakeReport(0x21, page, offset);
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

// Zones: 0-3 left stick ring, 4-7 right stick ring, 8 ABXY cluster.
constexpr size_t StickZones = 8;
constexpr size_t ButtonZone = 8;

Color ZoneColor(const Lighting &lighting, size_t zone)
{
	const size_t at = 5 + zone * 3;
	return {lighting[at], lighting[at + 1], lighting[at + 2]};
}

void PutZone(Lighting &lighting, size_t zone, const Color &color, unsigned percent)
{
	for(size_t k = 0; k < 3; ++k)
		lighting[5 + zone * 3 + k] = uint8_t(unsigned(color[k]) * percent / 100);
}

// The firmware has one brightness byte for all zones, so per-group brightness
// is applied by scaling each zone's RGB with the hardware brightness at 100.
// Zones not driven by us keep their original look (scaled by the original
// brightness, so they don't get brighter).
Lighting Compose(const Lighting &original, const Color *stick, const MsiClawRgbConfig &cfg)
{
	auto lighting = original;
	const unsigned original_brightness = original[4];
	lighting[0] = 0; // animation 0
	lighting[1] = 1; // static, single frame
	lighting[4] = 100;
	for(size_t zone = 0; zone < StickZones; ++zone)
	{
		if(stick)
			PutZone(lighting, zone, *stick, cfg.stick_brightness);
		else
			PutZone(lighting, zone, ZoneColor(original, zone), original_brightness);
	}
	if(cfg.buttons_custom)
		PutZone(lighting, ButtonZone, cfg.buttons_color, cfg.buttons_brightness);
	else if(stick)
		PutZone(lighting, ButtonZone, *stick, cfg.stick_brightness);
	else
		PutZone(lighting, ButtonZone, ZoneColor(original, ButtonZone), original_brightness);
	return lighting;
}
}

MsiClawRgb::MsiClawRgb(ChiakiLog *log, const MsiClawRgbConfig &config)
	: log(log), config(config), worker(&MsiClawRgb::Run, this)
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
	unsigned offset = ProfileOffsetNew;
	auto dev = Open(log, offset);
	if(!dev)
	{
		CHIAKI_LOGW(log, "MSI Claw RGB: compatible vendor HID not found");
		return;
	}
	Lighting original{};
	uint8_t page = 0;
	bool found = false;
	for(uint8_t candidate : ProfilePages)
	{
		Lighting probe{};
		if(!Read(dev.get(), candidate, offset, probe))
		{
			CHIAKI_LOGW(log, "MSI Claw RGB: no read reply for slot %u at 0x%04x", unsigned(candidate), offset);
			continue;
		}
		CHIAKI_LOGI(log, "MSI Claw RGB: slot %u at 0x%04x: %02x %02x %02x %02x %02x | %02x %02x %02x",
			unsigned(candidate), offset, probe[0], probe[1], probe[2], probe[3], probe[4],
			probe[5], probe[6], probe[7]);
		if(Valid(probe))
		{
			original = probe;
			page = candidate;
			found = true;
			break;
		}
	}
	if(!found)
	{
		CHIAKI_LOGW(log, "MSI Claw RGB: no profile slot held a known lighting layout; no writes made");
		return;
	}
	CHIAKI_LOGI(log, "MSI Claw RGB: using profile slot %u", unsigned(page));
	Lighting expected = original;
	bool modified = false;
	bool have_stick = false;
	Color stick{};
	// Custom button colour is applied right away, without waiting for a
	// light-bar event from the console.
	bool initial = config.buttons_custom;
	auto next_update = steady_clock::now();
	for(;;)
	{
		{
			std::unique_lock<std::mutex> lock(mutex);
			if(!initial)
				changed.wait(lock, [this] { return stopping || pending; });
			changed.wait_until(lock, next_update, [this] { return stopping; });
			if(stopping)
				break;
			if(pending && config.sync_sticks)
			{
				stick = color;
				have_stick = true;
			}
			pending = false;
			initial = false;
		}
		const auto desired = Compose(original, have_stick ? &stick : nullptr, config);
		if(desired == expected)
			continue;
		// Do not fight MSI Center M or overwrite a profile changed externally.
		Lighting current{};
		if(!Read(dev.get(), page, offset, current) || current != expected)
		{
			CHIAKI_LOGW(log, "MSI Claw RGB: profile changed or unreadable; stopping mirror");
			break;
		}
		if(!Write(dev.get(), page, offset, desired))
		{
			CHIAKI_LOGW(log, "MSI Claw RGB: failed to send RAM lighting report");
			break;
		}
		expected = desired;
		modified = true;
		if(!Read(dev.get(), page, offset, current) || current != desired)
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
		if(Read(dev.get(), page, offset, current) && current == expected && current != original)
		{
			if(!Write(dev.get(), page, offset, original) || !Read(dev.get(), page, offset, current) || current != original)
				CHIAKI_LOGW(log, "MSI Claw RGB: original lighting restore failed");
			else
				CHIAKI_LOGI(log, "MSI Claw RGB: original lighting restored");
		}
	}
}
