#pragma once

#include "common/json/json.h"
#include "common/spire_play.h"
#include "common/util/uuid.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Spire {

// A successful zone-to-zone request precedes World's normal client auth.
// Retire reservations on arrival or timeout, without a gameplay timer.
class ZoneTransfers {
	using Clock = ZoneActivity::Clock;
	struct Transfer {
		std::string name;
		Clock::time_point until;
	};
	std::vector<Transfer> pending;

public:
	bool Empty() const { return pending.empty(); }

	void Expect(std::string_view name, Clock::time_point now, std::chrono::seconds timeout)
	{
		std::erase_if(pending, [&](const auto &p) { return p.until <= now || p.name == name; });
		pending.push_back({std::string(name), now + timeout});
	}

	void Arrived(std::string_view name)
	{
		std::erase_if(pending, [&](const auto &p) { return p.name == name; });
	}

	bool InTransit(Clock::time_point now) const
	{
		return std::any_of(pending.begin(), pending.end(), [&](const auto &p) { return now < p.until; });
	}
};

inline Json::Value ZoneControlResult(const char *status)
{
	Json::Value result;
	result["status"] = status;
	return result;
}

// One outstanding request per worker. Its acknowledgement must remain
// readable on the same socket even after the Zone object is destroyed.
struct StopRequest {
	using Clock = ZoneActivity::Clock;
	uint32_t zone_id = 0;
	std::string socket, boot, id;
	Clock::time_point until;
	const char *result = nullptr;
	Clock::time_point keep_until{};

	bool Waiting(Clock::time_point now) const { return !result && now < until; }

	Json::Value Read(std::string_view client, uint32_t zone, std::string_view request, Clock::time_point now) const
	{
		const auto expiry = result && keep_until != Clock::time_point{}
			? keep_until
			: until + std::chrono::seconds(6);
		if (id.empty() || socket != client || zone_id != zone || id != request || now > expiry) {
			return ZoneControlResult("unknown");
		}
		if (!Waiting(now)) {
			return ZoneControlResult(result ? result : "unknown");
		}
		auto response = ZoneControlResult("pending");
		response["token"] = id;
		return response;
	}

	template<class Target>
	void Finish(Target *target, const char *denied, Clock::time_point now, Clock::time_point finished = Clock::time_point{})
	{
		if (!Waiting(now)) {
			return;
		}
		if (denied) {
			result = denied;
		} else if (!target || target->GetZoneID() != zone_id || !target->MatchesSpireBoot(boot)) {
			result = "stale";
		} else if (target->IsSpireOccupied()) {
			result = "occupied";
		} else {
			// Success destroys target. Never read it again.
			result = target->StopForSpire(boot) ? "stopped" : "unavailable";
		}
		const auto done = finished != Clock::time_point{} ? finished : std::max(now, Clock::now());
		keep_until = done + std::chrono::seconds(6);
	}
};

inline StopRequest &WorkerStop()
{
	static StopRequest request;
	return request;
}

// The socket handler has already authenticated the full source.
template<class Target, class Prepare>
Json::Value ControlBaseZone(Target &target, const Json::Value &params, Prepare prepare)
{
	if (!target.GetZoneID() || target.GetZoneID() > UINT16_MAX || target.GetInstanceID() ||
		target.GetInstanceVersion() || !params["op"].isString()) {
		return ZoneControlResult("invalid");
	}
	const auto op = params["op"].asString();
	if (op == "status") {
		if (params.size() != 4) {
			return ZoneControlResult("invalid");
		}
	} else {
		if ((op != "hold" && op != "keep" && op != "stop") || params.size() != 5 || !params["token"].isString()) {
			return ZoneControlResult("invalid");
		}
		const auto token = params["token"].asString();
		if (token.size() != 36) {
			return ZoneControlResult("invalid");
		}
		if (!target.MatchesSpireBoot(token)) {
			return ZoneControlResult("stale");
		}
		if (target.IsStaticZone()) {
			return ZoneControlResult("static");
		}
		if (op == "stop") {
			if (target.IsSpireOccupied()) {
				return ZoneControlResult("occupied");
			}
			return prepare(token);
		}
		if (op == "hold") {
			target.BeginSpirePlay(token);
		} else if (!target.RenewSpirePlay()) {
			return ZoneControlResult("inactive");
		}
	}

	auto result = ZoneControlResult("ok");
	result["token"] = target.GetSpireBootToken();
	result["active"] = target.IsSpirePlayActive();
	result["occupied"] = target.IsSpireOccupied();
	result["static"] = target.IsStaticZone();
	return result;
}

} // namespace Spire
