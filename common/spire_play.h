#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace Spire {

// World already sends the administrative boot origin in ServerOP_ZoneBootup.
// This reserved value cannot be a character name. It never grants access.
inline constexpr char PlayBoot[] = "#Spire:Play";
inline constexpr std::string_view TrackedBoot = "#Spire:Play:";

// A tracked boot fits the existing admin_name field, so normal zoning and
// legacy Spire boots keep their packet layout. Never trust a partial marker.
inline std::string_view PlayBootToken(std::string_view origin)
{
	if (origin.size() != TrackedBoot.size() + 36 || !origin.starts_with(TrackedBoot)) {
		return {};
	}
	const auto token = origin.substr(TrackedBoot.size());
	for (size_t i = 0; i < token.size(); ++i) {
		const char c = token[i];
		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (c != '-') {
				return {};
			}
		} else if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) {
			return {};
		}
	}
	return token;
}

// Per Zone, never per worker. Only an explicit Spire boot or hold opens the window.
// Both override reasons share the existing single check in MobProcess.
class ZoneActivity {
public:
	using Clock = std::chrono::steady_clock;

	void SetQuestOverride(bool value) { reasons = value ? reasons | Quest : reasons & ~Quest; }
	bool ProcessMobs() const { return reasons != 0; }
	bool InPlay() const { return (reasons & Play) != 0; }
	bool Tracked() const { return tracked; }
	bool PlayActive(Clock::time_point now) const { return InPlay() && now < until; }

	// The worker can reload the same zone at the same address. Assign a
	// process-local identity on first use by the Live API, never at boot.
	uint64_t LiveBoot()
	{
		static uint64_t next = 0;
		if (!live_boot) {
			live_boot = ++next;
		}
		return live_boot;
	}

	void BeginPlay(Clock::time_point now, bool bind_boot = false)
	{
		tracked = bind_boot;
		reasons |= Play;
		until = now + std::chrono::seconds(20);
	}

	bool RenewPlay(Clock::time_point now)
	{
		if (!PlayActive(now)) {
			return false;
		}
		BeginPlay(now, tracked);
		return true;
	}

	void ExpirePlay(Clock::time_point now, bool allowed)
	{
		if (!allowed || now >= until) {
			reasons &= ~Play;
		}
	}

private:
	enum : uint8_t { Quest = 1, Play = 2 };
	uint8_t reasons = 0;
	bool tracked = false;
	Clock::time_point until{};
	uint64_t live_boot = 0;
};

} // namespace Spire
