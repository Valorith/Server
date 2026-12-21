#pragma once

#include "common/repositories/base/base_character_corpses_repository.h"
#include "common/rulesys.h"

#include "common/database.h"
#include "common/strings.h"

#include "glm/vec4.hpp"

class CharacterCorpsesRepository: public BaseCharacterCorpsesRepository {
public:

    /**
     * This file was auto generated and can be modified and extended upon
     *
     * Base repository methods are automatically
     * generated in the "base" version of this repository. The base repository
     * is immutable and to be left untouched, while methods in this class
     * are used as extension methods for more specific persistence-layer
     * accessors or mutators.
     *
     * Base Methods (Subject to be expanded upon in time)
     *
     * Note: Not all tables are designed appropriately to fit functionality with all base methods
     *
     * InsertOne
     * UpdateOne
     * DeleteOne
     * FindOne
     * GetWhere(std::string where_filter)
     * DeleteWhere(std::string where_filter)
     * InsertMany
     * All
     *
     * Example custom methods in a repository
     *
     * CharacterCorpsesRepository::GetByZoneAndVersion(int zone_id, int zone_version)
     * CharacterCorpsesRepository::GetWhereNeverExpires()
     * CharacterCorpsesRepository::GetWhereXAndY()
     * CharacterCorpsesRepository::DeleteWhereXAndY()
     *
     * Most of the above could be covered by base methods, but if you as a developer
     * find yourself re-using logic for other parts of the code, its best to just make a
     * method that can be re-used easily elsewhere especially if it can use a base repository
     * method and encapsulate filters there
     */

	// Custom extended repository methods here
	static int BuryCorpse(Database& db, uint32 corpse_id)
	{
		auto results = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET `is_buried` = 1 WHERE `{}` = {}",
				TableName(),
				PrimaryKey(),
				corpse_id
			)
		);

		return results.Success() ? results.RowsAffected() : 0;
	}

	static int BuryDecayedCorpses(Database& db)
	{
		auto results = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET `is_buried` = 1 WHERE `is_buried` = 0 AND (UNIX_TIMESTAMP() - UNIX_TIMESTAMP(time_of_death)) > {} AND time_of_death != 0",
				TableName(),
				RuleI(Character, CorpseDecayTime) / 1000
			)
		);

		return results.Success() ? results.RowsAffected() : 0;
	}

	static int BuryInstance(Database& db, uint16 instance_id)
	{
		auto results = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET is_buried = 1, instance_id = 0 WHERE instance_id = {}",
				TableName(),
				instance_id
			)
		);

		return results.Success() ? results.RowsAffected() : 0;
	}

	static int BuryInstances(Database& db, const std::string& joined_instance_ids)
	{
		auto results = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET is_buried = 1, instance_id = 0 WHERE instance_id IN ({})",
				TableName(),
				joined_instance_ids
			)
		);

		return results.Success() ? results.RowsAffected() : 0;
	}

	static uint32 GetDecayTimer(Database& db, uint32 corpse_id)
	{
		auto results = db.QueryDatabase(
			fmt::format(
				"SELECT (UNIX_TIMESTAMP() - UNIX_TIMESTAMP(time_of_death)) FROM `{}` WHERE `{}` = {} AND `time_of_death` != 0",
				TableName(),
				PrimaryKey(),
				corpse_id
			)
		);

		if (!results.Success() || !results.RowCount()) {
			return 0;
		}

		auto row = results.begin();

		return Strings::ToUnsignedInt(row[0]);
	}

	static MySQLRequestResult ClaimResurrectionXP(
		Database& db,
		uint32 corpse_id,
		uint32 character_id,
		uint64 exp,
		bool gm_exp
	)
	{
		// CLIENT_FOUND_ROWS counts matches, so the WHERE clause must exclude a second claim.
		// A GM can explicitly offer the separate reserve on an already resurrected corpse.
		// Never replay a claim after losing the reply. A committed write would then look
		// like a zero-row match and the caller could silently skip the award.
		if (gm_exp) {
			return db.QueryDatabase(fmt::format(
				"UPDATE `{}` SET `gm_exp` = 0 "
				"WHERE `id` = {} AND `charid` = {} AND `is_rezzed` = 1 AND `gm_exp` > 0 AND `gm_exp` = {}",
				TableName(), corpse_id, character_id, exp
			), false);
		}

		return db.QueryDatabase(fmt::format(
			"UPDATE `{}` SET `is_rezzed` = 1, `exp` = 0 "
			"WHERE `id` = {} AND `charid` = {} AND COALESCE(`is_rezzed`, 0) = 0 AND COALESCE(`exp`, 0) = {}",
			TableName(), corpse_id, character_id, exp
		), false);
	}

	static void SendAdventureCorpsesToGraveyard(
		Database& db,
		uint32 graveyard_zone_id,
		uint16 instance_id,
		const glm::vec4& position
	)
	{
		db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET `zone_id` = {}, `instance_id` = 0, `x` = {:.2f}, `y` = {:.2f}, `z` = {:.2f}, `heading` = {:.2f}, `was_at_graveyard` = 1 WHERE `instance_id` = {}",
				TableName(),
				graveyard_zone_id,
				position.x,
				position.y,
				position.z,
				position.w,
				instance_id
			)
		);
	}

	static bool SendToGraveyard(
		Database& db,
		uint32 corpse_id,
		uint32 source_zone_id,
		uint16 source_instance_id,
		uint32 zone_id,
		uint16 instance_id,
		const glm::vec4& position
	)
	{
		const auto moved = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET `zone_id` = {}, `instance_id` = {}, `x` = {:.2f}, `y` = {:.2f}, `z` = {:.2f}, `heading` = {:.2f}, `was_at_graveyard` = 1 "
				"WHERE `{}` = {} AND `zone_id` = {} AND `instance_id` = {}",
				TableName(),
				zone_id,
				instance_id,
				position.x,
				position.y,
				position.z,
				position.w,
				PrimaryKey(),
				corpse_id,
				source_zone_id,
				source_instance_id
			)
		);

		return moved.Success() && moved.RowsAffected() == 1;
	}

	static bool SendToNonInstance(Database& db, uint32 corpse_id, uint32 zone_id, uint16 instance_id)
	{
		const auto moved = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET `instance_id` = 0 WHERE `{}` = {} AND `zone_id` = {} AND `instance_id` = {}",
				TableName(),
				PrimaryKey(),
				corpse_id,
				zone_id,
				instance_id
			)
		);
		return moved.Success() && moved.RowsAffected() == 1;
	}

	static uint32 SetGuildConsentID(Database& db, uint32 character_id, uint32 guild_consent_id)
	{
		auto results = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET `guild_consent_id` = {} WHERE `charid` = {}",
				TableName(),
				guild_consent_id,
				character_id
			)
		);

		return results.Success() ? results.RowsAffected() : 0;
	}

	static int UnburyCorpse(
		Database& db,
		uint32 corpse_id,
		uint32 zone_id,
		uint16 instance_id,
		const glm::vec4& position
	)
	{
		// Move only the corpse. A full-row update could overwrite a concurrent XP claim.
		const auto results = db.QueryDatabase(fmt::format(
			"UPDATE `{}` SET `is_buried` = 0, `was_at_graveyard` = 0, `zone_id` = {}, `instance_id` = {}, "
			"`x` = {}, `y` = {}, `z` = {}, `heading` = {}, `time_of_death` = FROM_UNIXTIME({}) WHERE `id` = {}",
			TableName(), zone_id, instance_id, position.x, position.y, position.z, position.w, time(nullptr), corpse_id
		));
		return results.Success() ? results.RowsAffected() : 0;
	}

	static int UpdateEntityVariables(Database& db, uint32 corpse_id, const std::string& json_string)
	{
		auto results = db.QueryDatabase(
			fmt::format(
				"UPDATE `{}` SET `entity_variables` = '{}' WHERE `{}` = {}",
				TableName(),
				Strings::Escape(json_string),
				PrimaryKey(),
				corpse_id
			)
		);

		return results.Success() ? results.RowsAffected() : 0;
	}
};
