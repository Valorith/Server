#pragma once

#include "common/spire_play.h"
#include "common/util/uuid.h"
#include <charconv>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace Spire {

// The worker has a deadline for accepting approval. Once accepted, saving
// can take arbitrarily long. World must wait for a matching completion,
// SetZone(0) or disconnect, never admit a player on a timer.
class AdmissionGate {
	struct Pending {
		std::string request;
		std::unordered_map<std::string, std::function<void()>> transfers;
	};
	std::unique_ptr<Pending> pending;

public:
	bool Active() const { return pending != nullptr; }
	void Begin(std::string_view id) {
		pending = std::make_unique<Pending>();
		pending->request = id;
	}
	void Defer(std::string name, std::function<void()> resume) {
		pending->transfers.insert_or_assign(std::move(name), std::move(resume));
	}
	void Complete(std::string_view id) {
		if (pending && pending->request == id) {
			Reset();
		}
	}
	void Reset() {
		if (auto ready = std::move(pending)) {
			for (auto &[name, resume] : ready->transfers) {
				resume();
			}
		}
	}
};

// The console capability covers all workers. During a rolling upgrade use
// the original boot marker until every connected worker understands holds.
template<class ZoneList>
bool SupportsZoneControl(const ZoneList &zones)
{
	for (const auto &worker : zones.getZoneServerList()) {
		if (worker && worker->IsConnected() && !worker->SupportsSpireControl()) {
			return false;
		}
	}
	return true;
}

inline uint16_t ParseBaseZone(std::string_view value)
{
	if (value.empty() || value.size() > 5 || value.front() == '0') {
		return 0;
	}
	uint16_t id{};
	const auto end = value.data() + value.size();
	const auto [ptr, error] = std::from_chars(value.data(), end, id);
	return error == std::errc{} && ptr == end ? id : 0;
}

// Run synchronously in World's console callback. TriggerBootup records the
// assignment immediately, before the packet goes out or another client runs.
template<class ZoneList, class LocalPort>
const char *StartBaseZone(ZoneList &zones, uint16_t id, LocalPort local_port, std::string *token = nullptr)
{
	if (token) {
		token->clear();
	}
	if (!id) {
		return "invalid";
	}
	if (zones.IsZoneLocked(id)) {
		return "locked";
	}
	if (auto *existing = zones.FindByZoneID(id)) {
		if (!existing->IsConnected() || !local_port(existing) || existing->IsSpireStopping()) {
			return "unavailable";
		}
		return existing->IsBootingUp() ? "starting" : "running";
	}

	decltype(zones.FindByZoneID(id)) idle = nullptr;
	for (auto &worker : zones.getZoneServerList()) {
		if (!worker || !worker->IsConnected()) {
			continue;
		}
		// World receives the port before SetZone. LSZoneBoot is the final
		// handshake message, after even a reconnecting static zone identifies
		// itself. Until then it could already be serving the requested zone.
		if (!worker->GetCompileTime()[0]) {
			return "unavailable";
		}
		if (!idle && (!token || worker->SupportsSpireControl()) && !worker->GetZoneID() && !worker->GetInstanceID() &&
			!worker->IsBootingUp() && !worker->IsStaticZone() && !worker->NumPlayers() &&
			local_port(worker.get())) {
			idle = worker.get();
		}
	}
	if (!idle) {
		return "no_capacity";
	}
	// Only the operator who dispatched a new boot can inherit its hold.
	// An existing reservation reports starting without returning an ID.
	if (token) {
		*token = EQ::Util::UUID::Generate().ToString();
		const auto origin = std::string(TrackedBoot) + *token;
		idle->TriggerBootup(id, 0, origin.c_str(), false);
	} else {
		idle->TriggerBootup(id, 0, PlayBoot, false);
	}
	return "starting";
}

} // namespace Spire
