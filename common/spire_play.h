#pragma once

#include <chrono>
#include <cstdint>

namespace Spire {

// World already sends the administrative boot origin in ServerOP_ZoneBootup.
// This reserved value cannot be a character name. It never grants access.
inline constexpr char PlayBoot[] = "#Spire:Play";

// Per Zone, never per worker. Only an explicit World boot opens the window.
// Both override reasons share the existing single check in MobProcess.
class ZoneActivity {
public:
	using Clock = std::chrono::steady_clock;

	void SetQuestOverride(bool value) { reasons = value ? reasons | Quest : reasons & ~Quest; }
	bool ProcessMobs() const { return reasons != 0; }
	bool InPlay() const { return (reasons & Play) != 0; }

	void BeginPlay(Clock::time_point now)
	{
		reasons |= Play;
		until = now + std::chrono::seconds(20);
	}

	bool RenewPlay(Clock::time_point now)
	{
		if (!InPlay() || now >= until) {
			return false;
		}
		until = now + std::chrono::seconds(20);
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
	Clock::time_point until{};
};

} // namespace Spire
