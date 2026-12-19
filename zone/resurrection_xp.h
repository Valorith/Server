#pragma once

#include <cstddef>
#include <cstdint>

namespace ResurrectionXP {

// World forwards the request verbatim. Only an explicit GM reserve offer appends this byte.
inline constexpr std::uint8_t GMReserve = 1;

inline bool HasGMReserve(const std::uint8_t *packet, std::size_t size, std::size_t base_size)
{
	return size == base_size + 1 && packet[base_size] == GMReserve;
}

// World broadcasts completions. A display name contains a zone-local entity ID
// and can also identify a different corpse in another zone or instance.
template <typename Entities>
auto FindCorpse(Entities &entities, std::uint32_t id)
{
	auto *corpse = id ? entities.GetCorpseByDBID(id) : nullptr;
	return corpse && corpse->IsPlayerCorpse() && !corpse->IsDepopping() ? corpse : nullptr;
}

template <typename Corpse>
bool CanDeleteAfterLoot(Corpse *corpse, std::uint32_t id, std::uint32_t owner)
{
	return corpse && id && corpse->IsPlayerCorpse() && !corpse->IsDepopping() &&
		corpse->GetCorpseDBID() == id && corpse->GetCharID() == owner &&
		!corpse->IsBeingLooted() && corpse->IsEmpty();
}

enum class Status { Skipped, Unavailable, Error, Claimed };

struct Result {
	Status status;
	std::uint32_t experience = 0;
};

template <typename Database>
Result Claim(
	Database &db,
	std::uint32_t corpse_id,
	std::uint32_t character_id,
	std::int64_t offered_exp,
	int percent,
	bool gm_exp,
	bool summon_only
)
{
	if (summon_only || !corpse_id || !character_id || offered_exp < 0) {
		return {Status::Skipped};
	}

	const auto claim = db.ClaimCorpseResurrectionXP(corpse_id, character_id, offered_exp, gm_exp);
	if (!claim.Success()) {
		return {Status::Error};
	}
	if (claim.RowsAffected() != 1) {
		return {Status::Unavailable};
	}

	// A zero-XP resurrection can still complete. Preserve the spell's integer rounding for partial returns.
	if (percent <= 0 || percent > 100) {
		return {Status::Claimed};
	}
	const auto restored = percent == 100 ? offered_exp : (offered_exp / 100) * percent;
	return {Status::Claimed, static_cast<std::uint32_t>(restored)};
}

}
