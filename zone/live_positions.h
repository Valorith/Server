#pragma once

#include "common/bodytypes.h"
#include "common/json/json.h"
#include "fmt/format.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Spire {
enum class Kind { Player, NPC, Pet, NPCCorpse, PlayerCorpse };

// Sent with actor metadata. Combat is separate from this permission mask.
// The zone rechecks every condition when an action is requested.
enum Action : uint32_t {
	Move = 1, Heal = 2, Kill = 4, Depop = 8, Kick = 16, Ban = 32,
	Summon = 64, Restore = 128, Remove = 256,
	EditLoot = 512, EditInventory = 1024
};

constexpr uint32_t PlayerActions(int status, bool gm)
{
	if (gm || (status != 0 && status != -1)) {
		return 0;
	}
	// A temporary suspension can be escalated while the disconnect
	// is still in flight. Don't offer other actions on that client.
	return status == -1 ? static_cast<uint32_t>(Ban) : Move | Heal | Kill | Kick | Ban | Summon | EditInventory;
}

constexpr uint32_t SavedCorpseActions(bool owner_available, bool can_restore)
{
	if (!owner_available) {
		return Move;
	}
	return can_restore ? Move | Summon | Restore : Move | Summon;
}

// Offline buyers and traders are connected Client clones without a game
// stream. They must never be selected as a live player or recovery owner.
template<typename Client>
bool IsVisibleClient(Client *c)
{
	return c && c->GetID() && c->Connected() && !c->IsOffline() && !c->GetHideMe() && !c->IsDead() && !c->IsZoning();
}

template<typename NPC>
bool IsVisibleNpc(NPC *n)
{
	// Trap::CreateHiddenTrigger keeps a raw pointer to its type 500
	// helper. As in zone state saving, exclude engine-owned entities.
	if (!n || n->GetDepop() || n->IsZoneController() || n->GetNPCTypeID() == 500 || !n->IsTargetable()) {
		return false;
	}
	const auto body = n->GetBodyType();
	return body != BodyType::NoTarget && body != BodyType::NoTarget2 && body < BodyType::InvisibleMan &&
		!n->IsAura() && !n->IsHorse() && !n->IsTrap() && !n->IsBot() && !n->IsMerc();
}

// ClearHover changes the client ID while the client list retains the
// original key. Only fall back to a scan on an explicit player command.
template<typename Client>
Client *FindClient(const std::unordered_map<uint16_t, Client *> &clients, uint16_t id)
{
	const auto it = clients.find(id);
	if (it != clients.end() && it->second && it->second->GetID() == id) {
		return it->second;
	}
	for (const auto &[key, client] : clients) {
		if (client && client->GetID() == id) {
			return client;
		}
	}
	return nullptr;
}

struct NpcAccess {
	Kind kind;
	uint32_t owner, actions;
};

constexpr NpcAccess DescribeNpc(uint32_t owner, uint32_t swarm_owner, bool manage)
{
	const auto id = owner ? owner : swarm_owner;
	const auto allowed = id ? Move | Heal : Move | Heal | Kill | Depop | EditLoot;
	return {id ? Kind::Pet : Kind::NPC, id, manage ? allowed : 0u};
}

constexpr bool ValidLiveLootOp(std::string_view op)
{
	return op == "add" || op == "update" || op == "remove" || op == "clear" || op == "coin";
}

constexpr bool ValidLiveInventoryOp(std::string_view op)
{
	return op == "set_item" || op == "update_item" || op == "remove_item" || op == "move_item" || op == "set_coin";
}

constexpr bool CanEquipInSlot(int16_t slot_id, uint32_t item_slots_mask)
{
	return slot_id >= 0 && slot_id <= 22 && (item_slots_mask & (1u << static_cast<uint32_t>(slot_id))) != 0;
}

// Database value 32767 is decoded as -1 on login. Permit that sentinel
// only when retaining an existing unlimited, non-stackable item.
constexpr bool ValidInventoryCharges(int charges, bool stackable, int stack_size, int previous = 0)
{
	if (charges < 0) {
		return !stackable && charges == -1 && previous == -1;
	}
	return charges < INT16_MAX && (!stackable || (charges >= 1 && charges <= stack_size));
}

constexpr bool CanPlaceInContainer(bool item_is_bag, uint8_t item_size, uint8_t bag_size)
{
	return !item_is_bag && item_size <= bag_size;
}

constexpr bool IsLivePossessionsSlot(int16_t slot_id, uint64_t possessions_mask)
{
	return slot_id >= 0 && slot_id <= 33 && ((uint64_t(1) << static_cast<uint32_t>(slot_id)) & possessions_mask) != 0;
}

// As in #zoneshard, -1 explicitly selects the base zone. Zero means
// automatic routing and could transfer a player to another instance.
constexpr uint32_t SummonInstance(uint32_t instance_id)
{
	return instance_id ? instance_id : UINT32_MAX;
}

inline uint32_t ParseAction(std::string_view name)
{
	if (name == "move") return Move;
	if (name == "heal") return Heal;
	if (name == "kill") return Kill;
	if (name == "depop") return Depop;
	if (name == "kick") return Kick;
	if (name == "ban") return Ban;
	if (name == "summon") return Summon;
	if (name == "restore") return Restore;
	if (name == "remove") return Remove;
	return 0;
}

struct Destination {
	float x, y, z;
};

// Teleport already supplies EQ Z. Play sends the local model's feet, so
// apply the summoned player's current offset even if their race changed.
inline std::optional<Destination> ReadDestination(const Json::Value &point, float z_offset = 0)
{
	if (!point.isObject() || point.size() != 3) {
		return std::nullopt;
	}
	for (const auto *axis : {"x", "y", "z"}) {
		if (!point[axis].isNumeric() || !std::isfinite(point[axis].asDouble()) || std::abs(point[axis].asDouble()) > 100000) {
			return std::nullopt;
		}
	}
	const auto z = point["z"].asDouble() + z_offset;
	if (!std::isfinite(z) || std::abs(z) > 100000) {
		return std::nullopt;
	}
	return Destination{point["x"].asFloat(), point["y"].asFloat(), static_cast<float>(z)};
}

// Only the observation token goes on the wire. Keep the lifetime, character,
// account and saved corpse IDs inside the zone.
struct Identity {
	uint32_t incarnation, subject, owner;
	bool operator==(const Identity &) const = default;
};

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
	uint64_t boot = 0;
	bool operator==(const Source &) const = default;
};

// Match the client-versus-client rules without calling IsAttackAllowed,
// which can change owner state. Both endpoints must be in the visible set.
template<typename Client>
bool LivePvpPair(const Client *a, const Client *b)
{
	return a && b && a != b && ((a->GetPVP() && b->GetPVP()) ||
		(a->IsDueling() && b->IsDueling() &&
			a->GetDuelTarget() == b->GetID() && b->GetDuelTarget() == a->GetID()));
}

// The same engagement checks used by raid members. Players appear on an
// attacker's hate list even when they don't have one of their own. Both
// checks are constant time and neither requires walking another mob list.
template<typename Actor>
bool InLiveCombat(Actor *actor, Kind kind)
{
	switch (kind) {
	case Kind::Player:
		return actor->CastToClient()->GetAggroCount() || actor->IsEngaged();
	case Kind::NPC:
	case Kind::Pet:
		return actor->IsEngaged();
	default:
		return false;
	}
}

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
		Identity identity;
		uint32_t token, actions;
		bool combat;
	};
	std::unordered_map<uint16_t, Point> points;
	std::string rows_buf;
	Source baseline{};
	Clock::time_point next_sample{};
	uint32_t sequence = 0;
	uint32_t serial = static_cast<uint32_t>(Clock::now().time_since_epoch().count());

public:
	// No pointer from a previous tick is ever dereferenced. The caller
	// resolves the live entity again and supplies its current identity.
	bool CanAct(Source source, uint16_t id, Kind kind, Identity identity, uint32_t token,
		uint32_t action, Clock::time_point now) const
	{
		if (source != baseline || !token || now > next_sample + std::chrono::seconds(2)) {
			return false;
		}
		const auto it = points.find(id);
		return it != points.end() && it->second.kind == kind && it->second.token == token &&
			it->second.identity == identity && (it->second.actions & action) != 0;
	}

	bool CanInspect(Source source, uint16_t id, Kind kind, Identity identity, uint32_t token,
		Clock::time_point now) const
	{
		if (source != baseline || !token || now > next_sample + std::chrono::seconds(2)) {
			return false;
		}
		const auto it = points.find(id);
		return it != points.end() && it->second.kind == kind && it->second.token == token &&
			it->second.identity == identity;
	}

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
		// A recycled process keeps its socket and rate limit. Never let a
		// matching cursor carry a baseline into another zone, instance or boot.
		const bool reset = source != baseline || sequence == UINT32_MAX ||
			now > next_sample + std::chrono::seconds(2);
		next_sample = now + std::chrono::milliseconds(180);
		const bool full = reset || !since || since != sequence;
		baseline = source;
		if (++sequence == 0) {
			sequence = 1;
		}
		if (reset) {
			points.clear();
		}
		result["status"] = "ok";
		result["seq"] = sequence;
		result["full"] = full;
		// The websocket wrapper deep-copies and pretty-prints its JSON tree.
		// Encode the hot array once, avoiding per-field allocations per moving
		// actor. The relay validates and embeds this as JSON in its browser frame.
		rows_buf.clear();
		rows_buf.push_back('[');
		auto &rows = rows_buf;
		auto &removed = result["removed"] = Json::Value(Json::arrayValue);

		visit([&](uint16_t id, Kind kind, float x, float y, float z, float heading,
			const char *name, uint32_t npc_type_id, uint32_t spawn_id, Appearance appearance,
			Identity identity = {}, uint32_t actions = 0, bool combat = false) {
			if (!id || !name || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
				!std::isfinite(heading) || !std::isfinite(appearance.size) || !std::isfinite(appearance.z_offset)) {
				return;
			}
			auto [it, added] = points.try_emplace(id);
			auto &p = it->second;
			const bool same_actor = !added && p.kind == kind && p.identity == identity &&
				p.npc_type_id == npc_type_id && p.spawn_id == spawn_id && p.name == name;
			const bool motion_only = !full && same_actor && p.appearance == appearance &&
				p.actions == actions && p.combat == combat;
			p.seen = sequence;
			if (motion_only && p.x == x && p.y == y && p.z == z && p.heading == heading) {
				return;
			}
			if (rows.size() > 1) {
				rows += ',';
			}
			if (motion_only) {
				p.x = x;
				p.y = y;
				p.z = z;
				p.heading = heading;
				fmt::format_to(std::back_inserter(rows), "[{},{},{},{},{}]", id, x, y, z, heading);
				return;
			}
			if (!same_actor && ++serial == 0) {
				++serial;
			}
			const auto token = same_actor ? p.token : serial;
			p = {kind, x, y, z, heading, name, npc_type_id, spawn_id, sequence, appearance, identity, token, actions, combat};
			// Keep all idle rows and five-field motion deltas byte-compatible.
			// A normal metadata row clears the previous combat flag.
			fmt::format_to(std::back_inserter(rows), "[{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}{}]",
				id, static_cast<int>(kind), x, y, z, heading, Json::valueToQuotedString(name), npc_type_id, spawn_id,
				appearance.model, appearance.gender, appearance.texture, appearance.size, appearance.z_offset,
				appearance.level, token, actions, combat ? ",1" : "");
		});

		rows += ']';
		result["rows"] = rows;
		for (auto it = points.begin(); it != points.end();) {
			if (it->second.seen != sequence) {
				if (!full) {
					removed.append(it->first);
				}
				it = points.erase(it);
			} else {
				++it;
			}
		}
		return result;
	}
};
}
