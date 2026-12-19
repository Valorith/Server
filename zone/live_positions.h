#pragma once

#include "common/json/json.h"
#include "fmt/format.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <unordered_map>

namespace Spire {
enum class Kind { Player, NPC, Pet };

// The model sent to game clients includes illusions and use_model overrides.
struct Appearance {
	uint16_t model;
	uint8_t gender, texture;
	float size, z_offset;
	uint8_t level = 0;
	bool operator==(const Appearance &) const = default;
};

struct Source {
	uint32_t zone, instance, version;
	bool operator==(const Source &) const = default;
};

// Only called by the zone API on its event loop. No entity pointers, tick
// hooks, timers, or per-viewer copies. Spire shares one cursor per instance.
class Positions {
	using Clock = std::chrono::steady_clock;
	struct Point {
		Kind kind;
		float x, y, z, heading;
		std::string name;
		uint32_t npc_type_id, spawn_id, seen;
		Appearance appearance;
	};
	std::unordered_map<uint16_t, Point> points;
	Source baseline{};
	Clock::time_point next_sample{};
	uint32_t sequence = 0;

public:
	template<typename Visit>
	Json::Value Sample(bool enabled, Source source, uint32_t since, Clock::time_point now, Visit visit)
	{
		Json::Value result;
		if (!enabled) {
			result["status"] = "disabled";
			return result;
		}
		// Bound total scans even if multiple local clients race to request them.
		if (now < next_sample) {
			result["status"] = "busy";
			return result;
		}
		next_sample = now + std::chrono::milliseconds(180);

		// A recycled process keeps its socket and rate limit. Never let a
		// matching cursor carry a baseline into another zone or instance.
		const bool full = source != baseline || !since || since != sequence || sequence == UINT32_MAX;
		baseline = source;
		if (++sequence == 0) {
			sequence = 1;
		}
		if (full) {
			points.clear();
		}
		result["status"] = "ok";
		result["seq"] = sequence;
		result["full"] = full;
		// The websocket wrapper deep-copies and pretty-prints its JSON tree.
		// Encode the hot array once, avoiding per-field allocations per moving
		// actor. The relay validates and embeds this as JSON in its browser frame.
		std::string rows = "[";
		auto &removed = result["removed"] = Json::Value(Json::arrayValue);

		visit([&](uint16_t id, Kind kind, float x, float y, float z, float heading,
			const char *name, uint32_t npc_type_id, uint32_t spawn_id, Appearance appearance) {
			if (!id || !name || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
				!std::isfinite(heading) || !std::isfinite(appearance.size) || !std::isfinite(appearance.z_offset)) {
				return;
			}
			auto [it, added] = points.try_emplace(id);
			auto &p = it->second;
			const bool same_actor = !added && p.kind == kind && p.npc_type_id == npc_type_id &&
				p.spawn_id == spawn_id && p.appearance == appearance && p.name == name;
			p.seen = sequence;
			if (same_actor && p.x == x && p.y == y && p.z == z && p.heading == heading) {
				return;
			}
			if (rows.size() > 1) {
				rows += ',';
			}
			if (same_actor) {
				p.x = x;
				p.y = y;
				p.z = z;
				p.heading = heading;
				fmt::format_to(std::back_inserter(rows), "[{},{},{},{},{}]", id, x, y, z, heading);
				return;
			}
			p = {kind, x, y, z, heading, name, npc_type_id, spawn_id, sequence, appearance};
			fmt::format_to(std::back_inserter(rows), "[{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}]",
				id, static_cast<int>(kind), x, y, z, heading, Json::valueToQuotedString(name), npc_type_id, spawn_id,
				appearance.model, appearance.gender, appearance.texture, appearance.size, appearance.z_offset, appearance.level);
		});

		rows += ']';
		result["rows"] = rows;
		for (auto it = points.begin(); it != points.end();) {
			if (it->second.seen != sequence) {
				removed.append(it->first);
				it = points.erase(it);
			} else {
				++it;
			}
		}
		return result;
	}
};
}
