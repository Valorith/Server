#pragma once

#include "common/spire_play.h"
#include <charconv>
#include <cstdint>
#include <string_view>

namespace Spire {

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
const char *StartBaseZone(ZoneList &zones, uint16_t id, LocalPort local_port)
{
	if (!id) {
		return "invalid";
	}
	if (zones.IsZoneLocked(id)) {
		return "locked";
	}
	if (auto *existing = zones.FindByZoneID(id)) {
		if (!existing->IsConnected() || !local_port(existing)) {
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
		if (!idle && !worker->GetZoneID() && !worker->GetInstanceID() &&
			!worker->IsBootingUp() && !worker->IsStaticZone() && !worker->NumPlayers() &&
			local_port(worker.get())) {
			idle = worker.get();
		}
	}
	if (!idle) {
		return "no_capacity";
	}
	idle->TriggerBootup(id, 0, PlayBoot, false);
	return "starting";
}

} // namespace Spire
