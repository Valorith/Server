/**
 * EQEmulator: Everquest Server Emulator
 * Copyright (C) 2001-2019 EQEmulator Development Team (https://github.com/EQEmu/Server)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY except by those people which sell it, which
 * are required to give you total support for your newly bought product;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR
 * A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
 */

#include "api_service.h"

#include "common/deity.h"
#include "common/eqemu_logsys.h"
#include "common/mysql_stmt.h"
#include "common/net/websocket_server.h"
#include "common/spdat.h"
#include "common/zone_store.h"
#include "zone/client.h"
#include "zone/corpse.h"
#include "zone/doors.h"
#include "zone/entity.h"
#include "zone/live_positions.h"
#include "zone/object.h"
#include "zone/spire_zone_control.h"
#include "zone/task_manager.h"
#include "zone/worldserver.h"
#include "zone/zone.h"
#include "zone/zonedb.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

extern Zone *zone;
extern WorldServer worldserver;

// The worker keeps its WebSocket server between zone lifetimes.
static void RequireLoadedZone()
{
	if (!zone || !zone->IsLoaded() || !zone->GetZoneID()) {
		throw EQ::Net::WebsocketException("Zone must be loaded to invoke this call");
	}
}

/**
 * @param connection
 * @param username
 * @param password
 * @return
 */
EQ::Net::WebsocketLoginStatus CheckLogin(
	EQ::Net::WebsocketServerConnection *connection,
	const std::string &username,
	const std::string &password
)
{
	EQ::Net::WebsocketLoginStatus ret;
	ret.logged_in = false;


	std::string prefix = "eqemu";

	ret.account_id = database.CheckLogin(username.c_str(), password.c_str(), prefix.c_str());

	if (ret.account_id == 0) {
		return ret;
	}

	ret.account_name = database.GetAccountName(static_cast<uint32>(ret.account_id));
	ret.logged_in    = true;
	ret.status       = database.GetAccountStatus(ret.account_id).status;
	return ret;
}

/**
 * @param connection
 * @param params
 * @return
 */
Json::Value ApiGetPacketStatistics(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	auto        &list = entity_list.GetClientList();

	for (auto &iter : list) {
		auto client                = iter.second;
		auto connection            = client->Connection();
		auto opts                  = connection->GetManager()->GetOptions();
		auto eqs_stats             = connection->GetStats();
		auto &stats                = eqs_stats.ReliableStreamStats;
		auto now                   = EQ::Net::Clock::now();
		auto sec_since_stats_reset = std::chrono::duration_cast<std::chrono::duration<double>>(
			now - stats.created
		).count();

		Json::Value row;

		row["client_id"]                = client->GetID();
		row["client_name"]              = client->GetCleanName();
		row["seconds_since_reset"]      = sec_since_stats_reset;
		row["sent_bytes"]               = stats.sent_bytes;
		row["receive_bytes"]            = stats.recv_bytes;
		row["min_ping"]                 = stats.min_ping;
		row["max_ping"]                 = stats.max_ping;
		row["last_ping"]                = stats.last_ping;
		row["average_ping"]             = stats.avg_ping;
		row["realtime_receive_packets"] = stats.recv_packets;
		row["realtime_sent_packets"]    = stats.sent_packets;
		row["sync_recv_packets"]        = stats.sync_recv_packets;
		row["sync_sent_packets"]        = stats.sync_sent_packets;
		row["sync_remote_recv_packets"] = stats.sync_remote_recv_packets;
		row["sync_remote_sent_packets"] = stats.sync_remote_sent_packets;
		row["packet_loss_in"]           = (100.0 * (1.0 - static_cast<double>(stats.sync_recv_packets) /
														  static_cast<double>(stats.sync_remote_sent_packets)));
		row["packet_loss_out"]          = (100.0 * (1.0 - static_cast<double>(stats.sync_remote_recv_packets) /
														  static_cast<double>(stats.sync_sent_packets)));
		row["resent_packets"]           = stats.resent_packets;
		row["resent_fragments"]         = stats.resent_fragments;
		row["resent_non_fragments"]     = stats.resent_full;
		row["dropped_datarate_packets"] = stats.dropped_datarate_packets;

		Json::Value sent_packet_types;

		for (auto i = 0; i < _maxEmuOpcode; ++i) {
			auto count = eqs_stats.SentCount[i];
			if (count > 0) {
				sent_packet_types[OpcodeNames[i]] = count;
			}
		}

		Json::Value receive_packet_types;

		for (auto i = 0; i < _maxEmuOpcode; ++i) {
			auto count = eqs_stats.RecvCount[i];
			if (count > 0) {
				receive_packet_types[OpcodeNames[i]] = count;
			}
		}

		row["sent_packet_types"]    = sent_packet_types;
		row["receive_packet_types"] = receive_packet_types;

		response.append(row);
	}

	return response;
}

Json::Value ApiGetOpcodeList(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	for (auto   i = 0; i < _maxEmuOpcode; ++i) {
		Json::Value row = OpcodeNames[i];

		response.append(row);
	}

	return response;
}

Json::Value ApiGetNpcListDetail(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	auto        &list = entity_list.GetNPCList();

	for (auto &iter : list) {
		auto        npc = iter.second;
		Json::Value row;

		/**
		 * Main
		 */
		row["id"]         = npc->GetID();
		row["clean_name"] = npc->GetCleanName();
		row["x"]          = npc->GetX();
		row["y"]          = npc->GetY();
		row["z"]          = npc->GetZ();
		row["heading"]    = npc->GetHeading();

		/**
		 * Rest
		 */
		row["accuracy_rating"]               = npc->GetAccuracyRating();
		row["ai_has_spells"]                 = npc->AI_HasSpells();
		row["ai_has_spells_effects"]         = npc->AI_HasSpellsEffects();
		row["ammo_id_file"]                  = npc->GetAmmoIDfile();
		row["attack_delay"]                  = npc->GetAttackDelay();
		row["attack_speed"]                  = npc->GetAttackSpeed();
		row["avoidance_rating"]              = npc->GetAvoidanceRating();
		row["base_damage"]                   = npc->GetBaseDamage();
		row["combat_event"]                  = npc->GetCombatEvent();
		row["copper"]                        = npc->GetCopper();
		row["count_loot"]                    = npc->CountLoot();
		row["drops_global_loot"]             = npc->DropsGlobalLoot();
		row["gold"]                          = npc->GetGold();
		row["grid"]                          = npc->GetGrid();
		row["has_private_corpse"]            = npc->HasPrivateCorpse();
		row["is_animal"]                     = npc->IsAnimal();
		row["is_guarding"]                   = npc->IsGuarding();
		row["is_ldon_locked"]                = npc->IsLDoNLocked();
		row["is_ldon_trap_detected"]         = npc->IsLDoNTrapDetected();
		row["is_ldon_trapped"]               = npc->IsLDoNTrapped();
		row["is_merchant_open"]              = npc->IsMerchantOpen();
		row["is_not_targetable_with_hotkey"] = npc->IsNotTargetableWithHotkey();
		row["is_proximity_set"]              = npc->IsProximitySet();
		row["is_taunting"]                   = npc->IsTaunting();
		row["ldon_locked_skill"]             = npc->GetLDoNLockedSkill();
		row["ldon_trap_spell_id"]            = npc->GetLDoNTrapSpellID();
		row["ldon_trap_type"]                = npc->GetLDoNTrapType();
		row["loottable_id"]                  = npc->GetLoottableID();
		row["max_dmg"]                       = npc->GetMaxDMG();
		row["max_wp"]                        = npc->GetMaxWp();
		row["min_damage"]                    = npc->GetMinDamage();
		row["min_dmg"]                       = npc->GetMinDMG();
		row["npc_spells_effects_id"]         = npc->GetNPCSpellsEffectsID();
		row["npc_spells_id"]                 = npc->GetNPCSpellsID();
		row["npchp_regen"]                   = npc->GetNPCHPRegen();
		row["num_merc_types"]                = npc->GetNumMercenaryTypes();
		row["num_mercs"]                     = npc->GetNumberOfMercenaries();
		row["number_of_attacks"]             = npc->GetNumberOfAttacks();
		row["pet_spell_id"]                  = npc->GetPetSpellID();
		row["platinum"]                      = npc->GetPlatinum();
		row["prim_skill"]                    = npc->GetPrimSkill();

		if (npc->IsProximitySet()) {
			row["proximity_max_x"] = npc->GetProximityMaxX();
			row["proximity_max_y"] = npc->GetProximityMaxY();
			row["proximity_max_z"] = npc->GetProximityMaxZ();
			row["proximity_min_x"] = npc->GetProximityMinX();
			row["proximity_min_y"] = npc->GetProximityMinY();
			row["proximity_min_z"] = npc->GetProximityMinZ();
		}

		row["ranged_skill"]    = npc->GetRangedSkill();
		row["raw_ac"]          = npc->GetRawAC();
		row["sec_skill"]       = npc->GetSecSkill();
		row["silver"]          = npc->GetSilver();
		row["slow_mitigation"] = npc->GetSlowMitigation();
		row["spawn_group_id"]  = npc->GetSpawnGroupId();
		row["swarm_owner"]     = npc->GetSwarmOwner();
		row["swarm_target"]    = npc->GetSwarmTarget();
		row["waypoint_max"]    = npc->GetWaypointMax();
		row["npc_aggro"]       = npc->GetNPCAggro();

		response.append(row);
	}

	return response;
}

Json::Value ApiGetDoorListDetail(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	auto        &door_list = entity_list.GetDoorsList();

	for (auto itr : door_list) {
		Doors *door = itr.second;

		Json::Value row;

		row["door_name"]           = door->GetDoorName();
		row["client_version_mask"] = door->GetClientVersionMask();
		row["disable_timer"]       = door->GetDisableTimer();
		row["door_db_id"]          = door->GetDoorDBID();
		row["door_id"]             = door->GetDoorID();
		row["door_param"]          = door->GetDoorParam();
		row["entity_id"]           = door->GetEntityID();
		row["guild_id"]            = door->GetGuildID();
		row["incline"]             = door->GetIncline();
		row["invert_state"]        = door->GetInvertState();
		row["is_door"]             = door->IsDoor();
		row["is_door_open"]        = door->IsDoorOpen();
		row["is_ldon_door"]        = door->IsLDoNDoor();
		row["key_item"]            = door->GetKeyItem();
		row["lockpick"]            = door->GetLockpick();
		row["no_keyring"]          = door->GetNoKeyring();
		row["open_type"]           = door->GetOpenType();
		row["size"]                = door->GetSize();
		row["trigger_door_id"]     = door->GetTriggerDoorID();
		row["trigger_type"]        = door->GetTriggerType();
		row["x"]                   = door->GetX();
		row["y"]                   = door->GetY();
		row["z"]                   = door->GetZ();

		response.append(row);
	}

	return response;
}

Json::Value ApiGetCorpseListDetail(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	auto        &corpse_list = entity_list.GetCorpseList();

	for (auto itr : corpse_list) {
		auto corpse = itr.second;

		Json::Value row;

		row["char_id"]              = corpse->GetCharID();
		row["copper"]               = corpse->GetCopper();
		row["corpse_dbid"]          = corpse->GetCorpseDBID();
		row["count_items"]          = corpse->CountItems();
		row["decay_time"]           = corpse->GetDecayTime();
		row["gold"]                 = corpse->GetGold();
		row["is_become_npc_corpse"] = corpse->IsBecomeNPCCorpse();
		row["is_being_looted"]      = corpse->IsBeingLooted();
		row["is_corpse"]            = corpse->IsCorpse();
		row["is_locked"]            = corpse->IsLocked();
		row["is_npc_corpse"]        = corpse->IsNPCCorpse();
		row["is_player_corpse"]     = corpse->IsPlayerCorpse();
		row["is_rezzed"]            = corpse->IsRezzed();
		row["owner_name"]           = corpse->GetOwnerName();
		row["platinum"]             = corpse->GetPlatinum();
		row["player_kill_item"]     = corpse->GetPlayerKillItem();
		row["rez_exp"]              = corpse->GetRezExp();
		row["rez_time"]             = corpse->GetRezTime();
		row["silver"]               = corpse->GetSilver();

		response.append(row);
	}

	return response;
}

Json::Value ApiGetObjectListDetail(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	auto        &list = entity_list.GetObjectList();

	for (auto &iter : list) {
		auto object = iter.second;

		Json::Value row;

		row["display_name"]    = object->GetDisplayName();
		row["dbid"]            = object->GetDBID();
		row["heading_data"]    = object->GetHeadingData();
		row["icon"]            = object->GetIcon();
		row["is_ground_spawn"] = object->IsGroundSpawn();
		row["item_id"]         = object->GetItemID();
		row["model_name"]      = object->GetModelName();
		row["size"]            = object->GetSize();
		row["solid_type"]      = object->GetSolidType();
		row["tilt_x"]          = object->GetTiltX();
		row["tilt_y"]          = object->GetTiltY();
		row["type"]            = object->GetType();
		row["x"]               = object->GetX();
		row["y"]               = object->GetY();
		row["z"]               = object->GetZ();

		response.append(row);
	}

	return response;
}

Json::Value ApiGetMobListDetail(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	auto        &list = entity_list.GetMobList();

	for (auto &iter : list) {
		auto mob = iter.second;

		Json::Value row;

		/**
		 * Main
		 */
		row["id"]         = mob->GetID();
		row["clean_name"] = mob->GetCleanName();
		row["x"]          = mob->GetX();
		row["y"]          = mob->GetY();
		row["z"]          = mob->GetZ();
		row["heading"]    = mob->GetHeading();

		/**
		 * Rest
		 */
		row["ac"]                          = mob->GetAC();
		row["ac_softcap"]                  = mob->GetACSoftcap();
		row["ac_sum"]                      = mob->ACSum();
		row["active_light_type"]           = mob->GetActiveLightType();
		row["aggro_range"]                 = mob->GetAggroRange();
		row["allow_beneficial"]            = mob->GetAllowBeneficial();
		row["animation"]                   = mob->GetAnimation();
		row["assist_range"]                = mob->GetAssistRange();
		row["aura_slots"]                  = mob->GetAuraSlots();
		row["base_fear_speed"]             = mob->GetBaseFearSpeed();
		row["base_runspeed"]               = mob->GetBaseRunspeed();
		row["base_size"]                   = mob->GetBaseSize();
		row["base_walkspeed"]              = mob->GetBaseWalkspeed();
		row["beard"]                       = mob->GetBeard();
		row["beard_color"]                 = mob->GetBeardColor();
		row["best_melee_skill"]            = mob->GetBestMeleeSkill();
		row["calc_fear_resist_chance"]     = mob->CalcFearResistChance();
		row["calc_resist_chance_bonus"]    = mob->CalcResistChanceBonus();
		row["can_block_spell"]             = mob->CanBlockSpell();
		row["can_facestab"]                = mob->CanFacestab();
		row["casted_spell_inv_slot"]       = mob->GetCastedSpellInvSlot();
		row["casting_spell_id"]            = mob->CastingSpellID();
		row["charmed"]                     = mob->Charmed();
		row["check_last_los_state"]        = mob->CheckLastLosState();
		row["class"]                       = mob->GetClass();
		row["class_level_factor"]          = mob->GetClassLevelFactor();
		row["class_race_ac_bonus"]         = mob->GetClassRaceACBonus();
		row["compute_defense"]             = mob->compute_defense();
		row["count_dispellable_buffs"]     = mob->CountDispellableBuffs();
		row["cripp_blow_chance"]           = mob->GetCrippBlowChance();
		row["cur_wp"]                      = mob->GetCurWp();
		row["cwp"]                         = mob->GetCWP();
		row["cwpp"]                        = mob->GetCWPP();
		row["divine_aura"]                 = mob->DivineAura();
		row["dont_buff_me_before"]         = mob->DontBuffMeBefore();
		row["dont_cure_me_before"]         = mob->DontCureMeBefore();
		row["dont_dot_me_before"]          = mob->DontDotMeBefore();
		row["dont_heal_me_before"]         = mob->DontHealMeBefore();
		row["dont_root_me_before"]         = mob->DontRootMeBefore();
		row["dont_snare_me_before"]        = mob->DontSnareMeBefore();
		row["drakkin_details"]             = mob->GetDrakkinDetails();
		row["drakkin_heritage"]            = mob->GetDrakkinHeritage();
		row["drakkin_tattoo"]              = mob->GetDrakkinTattoo();
		row["emote_id"]                    = mob->GetEmoteID();
		row["equipment_light_type"]        = mob->GetEquipmentLightType();
		row["eye_color1"]                  = mob->GetEyeColor1();
		row["eye_color2"]                  = mob->GetEyeColor2();
		row["fear_speed"]                  = mob->GetFearSpeed();
		row["flurry_chance"]               = mob->GetFlurryChance();
		row["follow_can_run"]              = mob->GetFollowCanRun();
		row["follow_distance"]             = mob->GetFollowDistance();
		row["follow_id"]                   = mob->GetFollowID();
		row["gender"]                      = mob->GetGender();
		row["hair_color"]                  = mob->GetHairColor();
		row["hair_style"]                  = mob->GetHairStyle();
		row["has_active_song"]             = mob->HasActiveSong();
		row["has_assist_aggro"]            = mob->HasAssistAggro();
		row["has_died"]                    = mob->HasDied();
		row["has_disc_buff"]               = mob->HasDiscBuff();
		row["has_endur_upkeep"]            = mob->HasEndurUpkeep();
		row["has_free_aura_slots"]         = mob->HasFreeAuraSlots();
		row["has_free_trap_slots"]         = mob->HasFreeTrapSlots();
		row["has_mgb"]                     = mob->HasMGB();
		row["has_numhits"]                 = mob->HasNumhits();
		row["has_pet"]                     = mob->HasPet();
		row["has_pet_affinity"]            = mob->HasPetAffinity();
		row["has_primary_aggro"]           = mob->HasPrimaryAggro();
		row["has_project_illusion"]        = mob->HasProjectIllusion();
		row["has_projectile_attack"]       = mob->HasProjectileAttack();
		row["has_shield_equipped"]         = mob->HasShieldEquipped();
		row["has_special_abilities"]       = mob->HasSpecialAbilities();
		row["has_tar_reflection"]          = mob->HasTargetReflection();
		row["has_temp_pets_active"]        = mob->HasTempPetsActive();
		row["has_two_hand_blunt_equipped"] = mob->HasTwoHandBluntEquipped();
		row["has_two_hander_equipped"]     = mob->HasTwoHanderEquipped();
		row["hate_summon"]                 = mob->HateSummon();
		row["helm_texture"]                = mob->GetHelmTexture();
		row["hp"]                          = mob->GetHP();
		row["improved_taunt"]              = mob->ImprovedTaunt();
		row["innate_light_type"]           = mob->GetInnateLightType();
		row["is_ai_controlled"]            = mob->IsAIControlled();
		row["is_amnesiad"]                 = mob->IsAmnesiad();
		row["is_animation"]                = mob->IsAnimation();
		row["is_blind"]                    = mob->IsBlind();
		row["is_casting"]                  = mob->IsCasting();
		row["is_charmed"]                  = mob->IsCharmed();
		row["is_destructible_object"]      = mob->IsDestructibleObject();
		row["is_engaged"]                  = mob->IsEngaged();
		row["is_enraged"]                  = mob->IsEnraged();
		row["is_familiar"]                 = mob->IsFamiliar();
		row["is_feared"]                   = mob->IsFeared();
		row["is_findable"]                 = mob->IsFindable();
		row["is_focused"]                  = mob->IsFocused();
		row["is_g_held"]                   = mob->IsGHeld();
		row["is_grouped"]                  = mob->IsGrouped();
		row["is_held"]                     = mob->IsHeld();
		row["is_looting"]                  = mob->IsLooting();
		row["is_melee_disabled"]           = mob->IsMeleeDisabled();
		row["is_mezzed"]                   = mob->IsMezzed();
		row["is_moved"]                    = mob->IsMoved();
		row["is_moving"]                   = mob->IsMoving();
		row["is_no_cast"]                  = mob->IsNoCast();
		row["is_off_hand_atk"]             = mob->IsOffHandAtk();
		row["is_pet_owner_client"]         = mob->IsPetOwnerClient();
		row["is_pet_regroup"]              = mob->IsPetRegroup();
		row["is_pet_stop"]                 = mob->IsPetStop();
		row["is_pseudo_rooted"]            = mob->IsPseudoRooted();
		row["is_raid_grouped"]             = mob->IsRaidGrouped();
		row["is_rare_spawn"]               = mob->IsRareSpawn();
		row["is_roamer"]                   = mob->IsRoamer();
		row["is_rooted"]                   = mob->IsRooted();
		row["is_running"]                  = mob->IsRunning();
		row["is_silenced"]                 = mob->IsSilenced();
		row["is_stunned"]                  = mob->IsStunned();
		row["is_tar_lock_pet"]             = mob->IsTargetLockPet();
		row["is_tarable"]                  = mob->IsTargetable();
		row["is_tared"]                    = mob->IsTargeted();
		row["is_temp_pet"]                 = mob->IsTempPet();
		row["is_trackable"]                = mob->IsTrackable();
		row["item_hp_bonuses"]             = mob->GetItemHPBonuses();
		row["last_name"]                   = mob->GetLastName();
		row["level"]                       = mob->GetLevel();
		row["luclin_face"]                 = mob->GetLuclinFace();
		row["mana"]                        = mob->GetMana();
		row["mana_percent"]                = mob->GetManaPercent();
		row["mana_ratio"]                  = mob->GetManaRatio();
		row["max_hp"]                      = mob->GetMaxHP();
		row["max_mana"]                    = mob->GetMaxMana();
		row["melee_mitigation"]            = mob->GetMeleeMitigation();
		row["mitigation_ac"]               = mob->GetMitigationAC();
		row["movespeed"]                   = mob->GetMovespeed();
		row["name"]                        = mob->GetName();
		row["next_hp_event"]               = mob->GetNextHPEvent();
		row["next_inc_hp_event"]           = mob->GetNextIncHPEvent();
		row["npc_assist_cap"]              = mob->NPCAssistCap();
		row["npc_type_id"]                 = mob->GetNPCTypeID();
		row["orig_level"]                  = mob->GetOrigLevel();
		row["orig_name"]                   = mob->GetOrigName();
		row["owner_id"]                    = mob->GetOwnerID();
		row["pet_id"]                      = mob->GetPetID();
		row["pet_power"]                   = mob->GetPetPower();
		row["pet_tar_lock_id"]             = mob->GetPetTargetLockID();
		row["qglobal"]                     = mob->GetQglobal();
		row["race"]                        = mob->GetRace();
		row["run_anim_speed"]              = mob->GetRunAnimSpeed();
		row["sanctuary"]                   = mob->Sanctuary();
		row["see_hide"]                    = mob->SeeHide();
		row["see_improved_hide"]           = mob->SeeImprovedHide();
		row["see_invisible"]               = mob->SeeInvisible();
		row["see_invisible_undead"]        = mob->SeeInvisibleUndead();
		row["size"]                        = mob->GetSize();
		row["slow_mitigation"]             = mob->GetSlowMitigation();
		row["snared_amount"]               = mob->GetSnaredAmount();
		row["spawned"]                     = mob->Spawned();
		row["spell_hp_bonuses"]            = mob->GetSpellHPBonuses();
		row["spell_light_type"]            = mob->GetSpellLightType();
		row["spell_power_distance_mod"]    = mob->GetSpellPowerDistanceMod();
		row["spell_x"]                     = mob->GetSpellX();
		row["spell_y"]                     = mob->GetSpellY();
		row["spell_z"]                     = mob->GetSpellZ();
		row["tar_ring_x"]                  = mob->GetTargetRingX();
		row["tar_ring_y"]                  = mob->GetTargetRingY();
		row["tar_ring_z"]                  = mob->GetTargetRingZ();
		row["temp_pet_count"]              = mob->GetTempPetCount();
		row["texture"]                     = mob->GetTexture();
		row["trap_slots"]                  = mob->GetTrapSlots();
		row["try_death_save"]              = mob->TryDeathSave();
		row["try_divine_save"]             = mob->TryDivineSave();
		row["try_spell_on_death"]          = mob->TrySpellOnDeath();
		row["update_active_light"]         = mob->UpdateActiveLight();
		row["wander_type"]                 = mob->GetWanderType();

		response.append(row);
	}

	return response;
}

Json::Value ApiGetClientListDetail(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	auto        &list = entity_list.GetClientList();

	for (auto &iter : list) {
		auto client = iter.second;

		Json::Value row;

		/**
		 * Main
		 */
		row["id"]         = client->GetID();
		row["clean_name"] = client->GetCleanName();
		row["x"]          = client->GetX();
		row["y"]          = client->GetY();
		row["z"]          = client->GetZ();
		row["heading"]    = client->GetHeading();

		/**
		 * Rest
		 */
		row["aa_percent"]                              = client->GetAAPercent();
		row["aa_points"]                               = client->GetAAPoints();
		row["aaxp"]                                    = client->GetAAXP();
		row["account_age"]                             = client->GetAccountAge();
		row["account_creation"]                        = client->GetAccountCreation();
		row["account_id"]                              = client->AccountID();
		row["account_name"]                            = client->AccountName();
		row["act_agi"]                                 = client->GetActAGI();
		row["act_cha"]                                 = client->GetActCHA();
		row["act_dex"]                                 = client->GetActDEX();
		row["act_int"]                                 = client->GetActINT();
		row["act_sta"]                                 = client->GetActSTA();
		row["act_str"]                                 = client->GetActSTR();
		row["act_wis"]                                 = client->GetActWIS();
		row["active_task_count"]                       = client->GetActiveTaskCount();
		row["admin"]                                   = client->Admin();
		row["aggro_count"]                             = client->GetAggroCount();
		row["aggro_meter_available"]                   = client->AggroMeterAvailable();
		row["all_money"]                               = client->GetAllMoney();
		row["anon"]                                    = client->GetAnon();
		row["atk_rating"]                              = client->GetATKRating();
		row["auto_attack_enabled"]                     = client->AutoAttackEnabled();
		row["auto_fire_enabled"]                       = client->AutoFireEnabled();
		row["auto_split_enabled"]                      = client->AutoSplitEnabled();
		row["base_agi"]                                = client->GetBaseAGI();
		row["base_beard"]                              = client->GetBaseBeard();
		row["base_beard_color"]                        = client->GetBaseBeardColor();
		row["base_cha"]                                = client->GetBaseCHA();
		row["base_class"]                              = client->GetBaseClass();
		row["base_corrup"]                             = client->GetBaseCorrup();
		row["base_details"]                            = client->GetBaseDetails();
		row["base_dex"]                                = client->GetBaseDEX();
		row["base_eye_color"]                          = client->GetBaseEyeColor();
		row["base_face"]                               = client->GetBaseFace();
		row["base_gender"]                             = client->GetBaseGender();
		row["base_hair_color"]                         = client->GetBaseHairColor();
		row["base_hair_style"]                         = client->GetBaseHairStyle();
		row["base_heritage"]                           = client->GetBaseHeritage();
		row["base_hp"]                                 = client->GetBaseHP();
		row["base_int"]                                = client->GetBaseINT();
		row["base_ph_r"]                               = client->GetBasePhR();
		row["base_race"]                               = client->GetBaseRace();
		row["base_sta"]                                = client->GetBaseSTA();
		row["base_str"]                                = client->GetBaseSTR();
		row["base_tattoo"]                             = client->GetBaseTattoo();
		row["base_wis"]                                = client->GetBaseWIS();
		row["become_npc_level"]                        = client->GetBecomeNPCLevel();
		row["boat_id"]                                 = client->GetBoatID();
		row["calc_atk"]                                = client->CalcATK();
		row["calc_base_mana"]                          = client->CalcBaseMana();
		row["calc_current_weight"]                     = client->CalcCurrentWeight();
		row["calc_endurance_regen_cap"]                = client->CalcEnduranceRegenCap();
		row["calc_hp_regen_cap"]                       = client->CalcHPRegenCap();
		row["calc_mana_regen_cap"]                     = client->CalcManaRegenCap();
		row["calc_max_mana"]                           = client->CalcMaxMana();
		row["can_fast_regen"]                          = client->CanFastRegen();
		row["can_fish"]                                = client->CanFish();
		row["can_med_on_horse"]                        = client->CanMedOnHorse();
		row["carried_money"]                           = client->GetCarriedMoney();
		row["char_max_level_from_bucket"]              = client->GetCharMaxLevelFromBucket();
		row["char_max_level_from_q_global"]            = client->GetCharMaxLevelFromQGlobal();
		row["character_id"]                            = client->CharacterID();
		row["check_can_unsuspend_merc"]                = client->CheckCanUnsuspendMerc();
		row["check_double_attack"]                     = client->CheckDoubleAttack();
		row["check_double_ranged_attack"]              = client->CheckDoubleRangedAttack();
		row["check_dual_wield"]                        = client->CheckDualWield();
		row["check_trade_non_droppable"]               = client->CheckTradeNonDroppable();
		row["check_triple_attack"]                     = client->CheckTripleAttack();
		row["client_max_level"]                        = client->GetClientMaxLevel();
		row["client_version_bit"]                      = client->ClientVersionBit();
		row["connected"]                               = client->Connected();
		row["copper"]                                  = client->GetCopper();
		row["corpse_count"]                            = client->GetCorpseCount();
		row["duel_tar"]                                = client->GetDuelTarget();
		row["ebon_crystals"]                           = client->GetEbonCrystals();
		row["endurance"]                               = client->GetEndurance();
		row["endurance_percent"]                       = client->GetEndurancePercent();
		row["exp"]                                     = client->GetEXP();
		row["face"]                                    = client->GetFace();
		row["feigned"]                                 = client->GetFeigned();
		row["gm"]                                      = client->GetGM();
		row["gm_speed"]                                = client->GetGMSpeed();
		row["gold"]                                    = client->GetGold();
		row["group_exp"]                               = client->GetGroupEXP();
		row["group_leadership_aa_health_enhancement"]  = client->GroupLeadershipAAHealthEnhancement();
		row["group_leadership_aa_health_regeneration"] = client->GroupLeadershipAAHealthRegeneration();
		row["group_leadership_aa_mana_enhancement"]    = client->GroupLeadershipAAManaEnhancement();
		row["group_leadership_aa_offense_enhancement"] = client->GroupLeadershipAAOffenseEnhancement();
		row["group_points"]                            = client->GetGroupPoints();
		row["guild_id"]                                = client->GuildID();
		row["guild_rank"]                              = client->GuildRank();
		row["has_adventure_data"]                      = client->HasAdventureData();
		row["hide_me"]                                 = client->GetHideMe();
		row["horse_id"]                                = client->GetHorseId();
		row["hunger"]                                  = client->GetHunger();
		row["hungry"]                                  = client->Hungry();
		row["in_zone"]                                 = client->InZone();
		row["instance_id"]                             = client->GetInstanceID();
		row["interrogate_inv_state"]                   = client->GetInterrogateInvState();
		row["ip"]                                      = client->GetIP();
		row["is_become_npc"]                           = client->IsBecomeNPC();
		row["is_buyer"]                                = client->IsBuyer();
		row["is_dead"]                                 = client->IsDead();
		row["is_dragging_corpse"]                      = client->IsDraggingCorpse();
		row["is_dueling"]                              = client->IsDueling();
		row["is_guild_banker"]                         = client->IsGuildBanker();
		row["is_hovering_for_respawn"]                 = client->IsHoveringForRespawn();
		row["is_in_a_guild"]                           = client->IsInAGuild();
		row["is_ld"]                                   = client->IsLD();
		row["is_leadership_exp_on"]                    = client->IsLeadershipEXPOn();
		row["is_lfp"]                                  = client->IsLFP();
		row["is_medding"]                              = client->IsMedding();
		row["is_on_adventure"]                         = client->IsOnAdventure();
		row["is_rezz_pending"]                         = client->IsRezzPending();
		row["is_sitting"]                              = client->IsSitting();
		row["is_starved"]                              = client->IsStarved();
		row["is_tracking"]                             = client->IsTracking();
		row["is_trader"]                               = client->IsTrader();
		row["is_unconscious"]                          = client->IsUnconscious();
		row["ldon_losses"]                             = client->GetLDoNLosses();
		row["ldon_wins"]                               = client->GetLDoNWins();
		row["last_inv_snapshot_time"]                  = client->GetLastInvSnapshotTime();
		row["last_name"]                               = client->GetLastName();
		row["level2"]                                  = client->GetLevel2();
		row["level_regen"]                             = client->LevelRegen();
		row["ls_account_id"]                           = client->LSAccountID();
		row["max_endurance"]                           = client->GetMaxEndurance();
		row["max_x_tars"]                              = client->GetMaxXTargets();
		row["merc_id"]                                 = client->GetMercenaryID();
		row["merc_only_or_no_group"]                   = client->MercOnlyOrNoGroup();
		row["merc_slot"]                               = client->GetMercSlot();
		row["next_inv_snapshot_time"]                  = client->GetNextInvSnapshotTime();
		row["num_mercs"]                               = client->GetNumberOfMercenaries();
		row["pending_adventure_create"]                = client->GetPendingAdventureCreate();
		row["pending_adventure_door_click"]            = client->GetPendingAdventureDoorClick();
		row["pending_adventure_leave"]                 = client->GetPendingAdventureLeave();
		row["pending_adventure_request"]               = client->GetPendingAdventureRequest();
		row["pending_guild_invitation"]                = client->GetPendingGuildInvitation();
		row["platinum"]                                = client->GetPlatinum();
		row["port"]                                    = client->GetPort();
		row["primary_skill_value"]                     = client->GetPrimarySkillValue();
		row["proximity_x"]                             = client->ProximityX();
		row["proximity_y"]                             = client->ProximityY();
		row["proximity_z"]                             = client->ProximityZ();
		row["pvp_points"]                              = client->GetPVPPoints();
		row["radiant_crystals"]                        = client->GetRadiantCrystals();
		row["raid_exp"]                                = client->GetRaidEXP();
		row["raid_points"]                             = client->GetRaidPoints();
		row["raw_item_ac"]                             = client->GetRawItemAC();
		row["required_aa_experience"]                  = client->GetRequiredAAExperience();
		row["revoked"]                                 = client->GetRevoked();
		row["run_mode"]                                = client->GetRunMode();
		row["save_currency"]                           = client->SaveCurrency();
		row["save_task_state"]                         = client->SaveTaskState();
		row["silver"]                                  = client->GetSilver();
		row["skill_points"]                            = client->GetSkillPoints();
		row["spent_aa"]                                = client->GetSpentAA();
		row["tgb"]                                     = client->TGB();
		row["thirst"]                                  = client->GetThirst();
		row["thirsty"]                                 = client->Thirsty();
		row["total_atk"]                               = client->GetTotalATK();
		row["total_seconds_played"]                    = client->GetTotalSecondsPlayed();
		row["weight"]                                  = client->GetWeight();
		row["wid"]                                     = client->GetWID();
		row["x_tarting_available"]                     = client->XTargettingAvailable();

		response.append(row);
	}

	return response;
}

Json::Value ApiGetZoneAttributes(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;
	Json::Value row;

	row["aggro_limit_reached"]     = zone->AggroLimitReached();
	row["allow_mercs"]             = zone->AllowMercs();
	row["buff_timers_suspended"]   = zone->BuffTimersSuspended();
	row["can_bind"]                = zone->CanBind();
	row["can_cast_outdoor"]        = zone->CanCastOutdoor();
	row["can_do_combat"]           = zone->CanDoCombat();
	row["can_levitate"]            = zone->CanLevitate();
	row["count_auth"]              = zone->CountAuth();
	row["count_spawn2"]            = zone->CountSpawn2();
	row["file_name"]               = zone->GetFileName();
	row["graveyard_id"]            = zone->graveyard_id();
	row["graveyard_zoneid"]        = zone->graveyard_zoneid();
	row["has_graveyard"]           = zone->HasGraveyard();
	row["has_map"]                 = zone->HasMap();
	row["has_water_map"]           = zone->HasWaterMap();
	row["has_weather"]             = zone->HasWeather();
	row["instance_id"]             = zone->GetInstanceID();
	row["instance_version"]        = zone->GetInstanceVersion();
	row["instant_grids"]           = zone->InstantGrids();
	row["is_city"]                 = zone->IsCity();
	row["is_hotzone"]              = zone->IsHotzone();
	row["is_instance_persistent"]  = zone->IsInstancePersistent();
	row["is_pvp_zone"]             = zone->IsPVPZone();
	row["is_static_zone"]          = zone->IsStaticZone();
	row["is_ucs_server_available"] = zone->IsUCSServerAvailable();
	row["long_name"]               = zone->GetLongName();
	row["max_clients"]             = zone->GetMaxClients();
	row["mobs_aggro_count"]        = zone->MobsAggroCount();
	row["save_zone_cfg"]           = zone->SaveZoneCFG();
	row["short_name"]              = zone->GetShortName();
	row["total_blocked_spells"]    = zone->GetZoneTotalBlockedSpells();
	row["zone_id"]                 = zone->GetZoneID();
	row["zone_type"]               = zone->GetZoneType();

	response.append(row);
	return response;
}

Json::Value ApiGetLogsysCategories(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;

	for (int i = 1; i < Logs::LogCategory::MaxCategoryID; i++) {
		Json::Value row;

		row["log_category_id"]          = i;
		row["log_category_description"] = Logs::LogCategoryName[i];
		row["log_to_console"]           = EQEmuLogSys::Instance()->log_settings[i].log_to_console;
		row["log_to_file"]              = EQEmuLogSys::Instance()->log_settings[i].log_to_file;
		row["log_to_gmsay"]             = EQEmuLogSys::Instance()->log_settings[i].log_to_gmsay;

		response.append(row);
	}

	return response;
}

Json::Value ApiSetLoggingLevel(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	RequireLoadedZone();

	Json::Value response;

	auto logging_category = params[0].asInt();
	auto logging_level    = params[1].asInt();

	response["status"] = "Category doesn't exist";

	LogInfo("Logging category is [{}] and level is [{}]",
		logging_category,
		logging_level
	);

	if (logging_category < Logs::LogCategory::MaxCategoryID &&
		logging_category > Logs::LogCategory::None
		) {
		EQEmuLogSys::Instance()->log_settings[logging_category].log_to_console = logging_level;
		response["status"] = "Category log level updated";
	}

	if (logging_level > 0) {
		EQEmuLogSys::Instance()->log_settings[logging_category].is_category_enabled = 1;
	}
	else {
		EQEmuLogSys::Instance()->log_settings[logging_category].is_category_enabled = 0;
	}

	return response;
}

void RegisterApiLogEvent(std::unique_ptr<EQ::Net::WebsocketServer> &server)
{
	EQEmuLogSys::Instance()->SetConsoleHandler(
		[&](uint16 log_category, const std::string &msg) {
			Json::Value data;
			data["log_category"] = log_category;
			data["msg"]          = msg;
			server->DispatchEvent(EQ::Net::SubscriptionEventLog, data, 50);
		}
	);
}

static bool IsLocalAdminSocket(EQ::Net::WebsocketServerConnection *connection)
{
	const auto address = connection->RemoteIP();
	// Dual-stack listeners report IPv4 loopback as an IPv4-mapped address.
	return connection->GetAccountID() == 0 && (address == "127.0.0.1" || address == "::ffff:127.0.0.1");
}

static bool IsLocalSupportRequest(EQ::Net::WebsocketServerConnection *connection)
{
	return zone && IsLocalAdminSocket(connection);
}

static bool IsLiveSocket(EQ::Net::WebsocketServerConnection *connection)
{
	// A web page can reach a loopback listener. Require an explicit
	// server-side handshake header in addition to the support identity.
	return IsLocalAdminSocket(connection) &&
		connection->GetRequestHeader("X-Spire-Live") == "1" &&
		connection->GetRequestHeader("Sec-Fetch-Site").empty() &&
		connection->GetRequestHeader("Sec-Fetch-Mode").empty();
}

// The console may keep a socket across zone shutdown and reuse. Match the
// complete source for reads and mutations, including instance version.
static bool IsLiveSource(EQ::Net::WebsocketServerConnection *connection, const Json::Value &params)
{
	return zone && zone->IsLoaded() && IsLiveSocket(connection) && params.isObject() &&
		params["zone"].isUInt() && params["zone"].asUInt() == zone->GetZoneID() &&
		params["instance"].isUInt() && params["instance"].asUInt() == zone->GetInstanceID() &&
		params["version"].isUInt() && params["version"].asUInt() == zone->GetInstanceVersion();
}

static Spire::Source LiveSource()
{
	return {zone->GetZoneID(), zone->GetInstanceID(), zone->GetInstanceVersion(), zone->GetLiveBoot()};
}

static Spire::Positions &LivePositions()
{
	static Spire::Positions positions;
	return positions;
}

static Json::Value ApiLiveZoneControl(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	if (params.isObject() && params["op"] == "result" && params.size() == 5 &&
		params["zone"].isUInt() && params["version"].isUInt() && !params["version"].asUInt() &&
		params["instance"].isUInt() && !params["instance"].asUInt() && params["token"].isString() &&
		IsLiveSocket(connection)) {
		return Spire::WorkerStop().Read(connection->GetID(), params["zone"].asUInt(),
			params["token"].asString(), Spire::StopRequest::Clock::now());
	}
	if (!IsLiveSocket(connection)) {
		return Spire::ZoneControlResult("disabled");
	}
	if (!RuleB(Zone, EnableSpireLivePositions) || !RuleB(Zone, EnableSpireLiveActions)) {
		return Spire::ZoneControlResult("disabled");
	}
	if (!zone || !zone->IsLoaded() || !worldserver.Connected()) {
		return Spire::ZoneControlResult("unavailable");
	}
	if (!IsLiveSource(connection, params)) {
		return Spire::ZoneControlResult("stale");
	}
	return Spire::ControlBaseZone(*zone, params, [&](const std::string &token) {
		auto &stop = Spire::WorkerStop();
		const auto now = Spire::StopRequest::Clock::now();
		if (stop.Waiting(now)) {
			return Spire::ZoneControlResult("stale");
		}
		stop = {zone->GetZoneID(), connection->GetID(), token,
			EQ::Util::UUID::Generate().ToString(), now + std::chrono::seconds(2)};
		ServerPacket packet(ServerOP_SpireZoneAdmission, sizeof(SpireZoneAdmission_Struct));
		auto &msg = *reinterpret_cast<SpireZoneAdmission_Struct *>(packet.pBuffer);
		msg.zone_id = stop.zone_id;
		msg.phase = SpireZoneAdmission_Struct::Phase::Request;
		std::memcpy(msg.request, stop.id.data(), sizeof(msg.request));
		worldserver.SendPacket(&packet);
		return stop.Read(stop.socket, stop.zone_id, stop.id, now);
	});
}

// A target is resolved for this request only. Death can transfer the same
// entity ID to a corpse before the dead actor is removed from its list.
struct LiveTarget {
	Mob *mob = nullptr;
	Spire::Kind kind{};
	const char *name = nullptr;
	uint32_t npc_type = 0, spawn = 0, actions = 0;
	Client *recovery_owner = nullptr;
	uint32_t pet_owner = 0;
	bool pvp_combat = false;

	Spire::Identity Key() const
	{
		Spire::Identity key{mob->GetLiveIncarnation(), npc_type, spawn};
		if (kind == Spire::Kind::Player) {
			key.subject = mob->CastToClient()->CharacterID();
			key.owner = mob->CastToClient()->AccountID();
		} else if (kind == Spire::Kind::PlayerCorpse) {
			key.subject = mob->CastToCorpse()->GetCorpseDBID();
			key.owner = mob->CastToCorpse()->GetCharID();
		} else if (kind == Spire::Kind::Pet) {
			key.owner = pet_owner;
		}
		return key;
	}
};

static LiveTarget DescribeLive(Client *c, bool manage)
{
	if (!Spire::IsVisibleClient(c)) {
		return {};
	}
	LiveTarget target{c, Spire::Kind::Player, c->GetName()};
	if (manage && c->CharacterID() && c->AccountID()) {
		target.actions = Spire::PlayerActions(c->Admin(), c->GetGM());
	}
	return target;
}

static LiveTarget DescribeLive(NPC *n, bool manage)
{
	if (!Spire::IsVisibleNpc(n)) {
		return {};
	}
	const auto access = Spire::DescribeNpc(n->GetOwnerID(), n->GetSwarmOwner(), manage);
	return {n, access.kind, n->GetName(), n->GetNPCTypeID(), n->GetSpawnPointID(), access.actions, nullptr, access.owner};
}

using LiveOwners = std::unordered_map<uint32_t, Client *>;

static Client *FindLiveOwner(uint32_t character_id, const LiveOwners *owners)
{
	if (owners) {
		const auto it = owners->find(character_id);
		return it == owners->end() ? nullptr : it->second;
	}
	// An old zoning or disconnected client can still share a character
	// ID with the active session. Use the same order and visibility as
	// the sample's owner index, and only scan on an explicit command.
	for (const auto &[id, client] : entity_list.GetClientList()) {
		if (client && client->CharacterID() == character_id && Spire::IsVisibleClient(client) && client->AccountID()) {
			return client;
		}
	}
	return nullptr;
}

static LiveTarget DescribeLive(Corpse *corpse, bool manage, const LiveOwners *owners = nullptr)
{
	if (!corpse || corpse->IsDepopping()) {
		return {};
	}
	const auto player = corpse->IsPlayerCorpse();
	LiveTarget target{corpse, player ? Spire::Kind::PlayerCorpse : Spire::Kind::NPCCorpse,
		corpse->GetOwnerName(), corpse->GetNPCTypeID()};
	if (!manage || corpse->IsBeingLooted()) {
		return target;
	}
	if (!player) {
		target.actions = Spire::Move | Spire::Remove | Spire::EditLoot;
	} else if (corpse->GetCorpseDBID() && corpse->GetCharID()) {
		// Returning a corpse reveals its owner's current position. A
		// visible staff member can recover a corpse without being a
		// moderation target. Never expose a hidden owner's position.
		auto *owner = FindLiveOwner(corpse->GetCharID(), owners);
		target.recovery_owner = owner;
		target.actions = Spire::SavedCorpseActions(owner != nullptr,
			owner && !owner->IsRezzPending() && !corpse->IsRezzed() && corpse->GetRezExp() > 0);
	}
	return target;
}

// Ordinary players do not maintain a hate list for one another. Observe
// existing swing, cast, projectile and DoT state only during a Live sample.
// Defer the visible PvP candidates so a defender can precede its attacker.
static void MarkLivePvp(std::unordered_map<uint16_t, LiveTarget> &players)
{
	if (players.size() < 2) {
		return;
	}
	for (auto &[id, target] : players) {
		auto *client = target.mob->CastToClient();
		auto mark = [&players, client, &pvp_combat = target.pvp_combat](uint16_t other_id, const char *caster_name = nullptr) {
			auto it = players.find(other_id);
			if (it == players.end()) {
				return;
			}
			auto *other = it->second.mob->CastToClient();
			if (Spire::LivePvpPair(client, other) &&
				(!caster_name || std::strncmp(other->GetName(), caster_name, sizeof(Buffs_Struct::caster_name)) == 0)) {
				pvp_combat = it->second.pvp_combat = true;
			}
		};
		if (client->HasActiveMeleeSwing()) {
			mark(client->GetTarget()->GetID());
		}
		const auto spell = client->CastingSpellID();
		if (client->IsCasting() && IsValidSpell(spell) && IsDetrimentalSpell(spell)) {
			// Only these spells use the supplied client as the target.
			// A beam, ring, caster AE or target-of-target can hit somebody else.
			switch (spells[spell].target_type) {
			case ST_Target:
			case ST_TargetOptional:
			case ST_Tap:
			case ST_TargetAETap:
			case ST_AETarget:
				mark(client->CastingTargetID());
				break;
			default:
				break;
			}
		}
		if (client->HasProjectileAttack()) {
			for (const auto &shot : client->GetProjectileAttacks()) {
				if (shot.increment && (shot.skill == EQ::skills::SkillArchery ||
					shot.skill == EQ::skills::SkillThrowing || (shot.skill == EQ::skills::SkillConjuration &&
					IsValidSpell(shot.wpn_dmg) && IsDetrimentalSpell(shot.wpn_dmg)))) {
					mark(shot.target_id);
				}
			}
		}
		// A buff can outlive the caster's runtime ID. Check the name too.
		const auto *buffs = client->GetBuffs();
		const auto slots = client->GetMaxTotalSlots();
		for (int i = 0; buffs && i < slots; ++i) {
			const auto &buff = buffs[i];
			// Empty slots initialize spellid, but not the caster fields.
			if (buff.spellid != SPELL_UNKNOWN && buff.client && buff.casterid &&
				buff.casterid != id && IsDamageOverTimeSpell(buff.spellid)) {
				mark(buff.casterid, buff.caster_name);
			}
		}
	}
}

static Json::Value ApiGetLivePositions(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	if (!IsLiveSource(connection, params) || !params["since"].isUInt()) {
		throw EQ::Net::WebsocketException("Live zone unavailable");
	}

	if (!RuleB(Zone, EnableSpireLivePositions)) {
		Json::Value response;
		response["status"] = "disabled";
		return response;
	}
	auto result = LivePositions().Sample(true, LiveSource(),
		params["since"].asUInt(), std::chrono::steady_clock::now(), [&params](auto emit) {
			// Older Spire relays expect exactly 17 fields for a full actor.
			const bool combat = params.isMember("combat") && params["combat"].isBool() && params["combat"].asBool();
			const bool manage = RuleB(Zone, EnableSpireLiveActions);
			// GetClientByCharID scans the client list. Index visible clients
			// during the existing visit only when corpse actions are enabled.
			LiveOwners owners;
			const bool index_owners = manage && !entity_list.GetCorpseList().empty();
			if (index_owners) {
				owners.reserve(entity_list.GetClientList().size());
			}
			const bool pvp = combat && zone->CanDoCombat() && entity_list.GetClientList().size() > 1;
			std::unordered_map<uint16_t, LiveTarget> players;
			auto send = [&](const LiveTarget &target) {
				auto *mob = target.mob;
				const auto &p = mob->GetPosition();
				const uint8_t texture = target.kind == Spire::Kind::Player ? 0 : mob->GetTexture();
				emit(mob->GetID(), target.kind, p.x, p.y, p.z, p.w, target.name, target.npc_type, target.spawn,
					{mob->GetModel(), mob->GetGender(), texture, mob->GetSize(), mob->GetZOffset(), mob->GetLevel()},
					target.Key(), target.actions, combat && (target.pvp_combat || Spire::InLiveCombat(mob, target.kind)));
			};
			auto visit = [&](const auto &list, auto describe) {
				for (const auto &[key, entity] : list) {
					const auto target = describe(entity);
					auto *mob = target.mob;
					if (!mob || (target.kind != Spire::Kind::Player && key != mob->GetID())) {
						continue;
					}
					send(target);
				}
			};
			visit(entity_list.GetClientList(), [&](Client *c) {
				auto target = DescribeLive(c, manage);
				if (index_owners && target.mob && c->AccountID()) {
					owners.emplace(c->CharacterID(), c);
				}
				if (pvp && target.mob && (c->GetPVP() || c->IsDueling())) {
					players.emplace(c->GetID(), target);
					return LiveTarget{};
				}
				return target;
			});
			MarkLivePvp(players);
			for (const auto &[id, target] : players) {
				send(target);
			}
			visit(entity_list.GetNPCList(), [&](NPC *n) { return DescribeLive(n, manage); });
			visit(entity_list.GetCorpseList(), [&](Corpse *c) { return DescribeLive(c, manage, &owners); });
		});
	if (params.isMember("play") && params["play"].isBool() && params["play"].asBool() && result["status"] == "ok") {
		// An ordinary position snapshot can succeed even after Play expired.
		const bool matches = params.isMember("play_boot") ?
			params["play_boot"].isString() && zone->MatchesSpireBoot(params["play_boot"].asString()) :
			!zone->RequiresSpireBoot();
		result["play_active"] = matches && RuleB(Zone, EnableSpireLiveActions) && zone->RenewSpirePlay();
	}
	return result;
}

static Client *GetSupportClient(const Json::Value &params)
{
	if (!params["character_id"].isUInt() || !params["account_id"].isUInt()) {
		return nullptr;
	}
	auto *client = entity_list.GetClientByCharID(params["character_id"].asUInt());
	return client && client->AccountID() == params["account_id"].asUInt() && client->Connected() ? client : nullptr;
}

// Corpse moves name the character and its account; both must match.
static bool SupportCharacterOnAccount(uint32 character_id, uint32 account_id)
{
	if (!character_id || !account_id) {
		return false;
	}
	if (auto *client = entity_list.GetClientByCharID(character_id)) {
		return client->AccountID() == account_id;
	}
	const auto results = database.QueryDatabase(fmt::format(
		"SELECT id FROM character_data WHERE id = {} AND account_id = {} LIMIT 1",
		character_id,
		account_id
	));
	return results.Success() && results.RowCount() == 1;
}

static Json::Value ApiGetSupportLocation(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response;
	response["status"] = "offline";
	if (!IsLocalSupportRequest(connection) || !params.isObject()) {
		return response;
	}
	if (auto *client = GetSupportClient(params)) {
		const auto &position = client->GetPosition();
		response["status"] = "located";
		auto &location = response["location"];
		location["zone_id"] = zone->GetZoneID();
		location["instance_id"] = zone->GetInstanceID();
		location["x"] = position.x;
		location["y"] = position.y;
		location["z"] = position.z;
		location["heading"] = position.w;
	}
	return response;
}

static Json::Value ApiFinishSupportCorpseMove(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response;
	response["status"] = "stale";
	if (!IsLocalSupportRequest(connection) || !params.isObject() || !params["corpse_id"].isUInt() ||
		!params["character_id"].isUInt() || !params["account_id"].isUInt() || !params["player_position"].isObject()) {
		return response;
	}
	const auto &location = params["player_position"];
	if (!location["zone_id"].isUInt() || !location["instance_id"].isUInt() ||
		location["zone_id"].asUInt() != zone->GetZoneID() || location["instance_id"].asUInt() != zone->GetInstanceID()) {
		return response;
	}
	const auto corpse_id = params["corpse_id"].asUInt();
	const auto character_id = params["character_id"].asUInt();
	if (!corpse_id || !SupportCharacterOnAccount(character_id, params["account_id"].asUInt())) {
		return response;
	}
	auto *corpse = entity_list.GetCorpseByDBID(corpse_id);
	if (!corpse) {
		const auto owned = database.QueryDatabase(fmt::format(
			"SELECT id FROM character_corpses WHERE id = {} AND charid = {} "
			"AND zone_id = {} AND instance_id = {} AND is_buried = 0",
			corpse_id, character_id, zone->GetZoneID(), zone->GetInstanceID()
		));
		if (!owned.Success() || owned.RowCount() != 1) {
			return response;
		}
		corpse = database.LoadCharacterCorpse(corpse_id, true);
		if (corpse) {
			corpse->Spawn();
		}
	}
	if (corpse && corpse->GetCharID() == character_id) {
		response["status"] = "spawned";
		if (auto *client = GetSupportClient(params)) {
			client->Message(Chat::Yellow, "A Game Master moved your corpse to your location.");
			response["status"] = "notified";
		}
	}
	return response;
}

static Json::Value ApiMoveSupportTarget(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response;
	response["status"] = "stale";
	if (!IsLocalSupportRequest(connection) || !params.isObject()) {
		return response;
	}
	for (const auto *field : {"character_id", "account_id", "corpse_id", "source_zone", "source_instance", "destination"}) {
		if (!params[field].isUInt()) {
			return response;
		}
	}
	if (params["source_zone"].asUInt() != zone->GetZoneID() ||
		params["source_instance"].asUInt() != zone->GetInstanceID()) {
		return response;
	}
	const auto character_id = params["character_id"].asUInt();
	const auto account_id = params["account_id"].asUInt();
	const auto corpse_id = params["corpse_id"].asUInt();
	const auto destination = params["destination"].asUInt();
	const auto *target = ZoneStore::Instance()->GetZone(destination);
	if (!character_id || !account_id || !target || target->version != 0) {
		return response;
	}

	if (corpse_id) {
		auto *corpse = entity_list.GetCorpseByDBID(corpse_id);
		if (!corpse || corpse->GetCharID() != character_id || !SupportCharacterOnAccount(character_id, account_id)) {
			return response;
		}
		if (corpse->IsBeingLooted()) {
			response["status"] = "busy";
			return response;
		}
		glm::vec4 position(target->safe_x, target->safe_y, target->safe_z, target->safe_heading);
		uint16 instance = 0;
		const auto &location = params["player_position"];
		const bool to_player = !location.isNull();
		if (to_player) {
			if (!location.isObject() || !location["zone_id"].isUInt() || location["zone_id"].asUInt() != destination ||
				!location["instance_id"].isUInt() || location["instance_id"].asUInt() > UINT16_MAX) {
				return response;
			}
			instance = location["instance_id"].asUInt();
			for (const auto *field : {"x", "y", "z", "heading"}) {
				if (!location[field].isNumeric() || !std::isfinite(location[field].asFloat())) {
					return response;
				}
			}
			position = glm::vec4(location["x"].asFloat(), location["y"].asFloat(), location["z"].asFloat(), location["heading"].asFloat());
			if (destination == zone->GetZoneID() && instance == zone->GetInstanceID()) {
				auto *client = GetSupportClient(params);
				if (!client) {
					response["status"] = "offline";
					return response;
				}
				position = client->GetPosition();
			}
		}
		if (corpse->MoveForSupport(destination, instance, position, !to_player)) {
			response["status"] = "moved";
		}
	} else {
		glm::vec4 position(target->safe_x, target->safe_y, target->safe_z, target->safe_heading);
		const auto &location = params["player_position"];
		if (!location.isNull()) {
			// GM coordinates always target the base zone.
			if (!location.isObject() || !location["zone_id"].isUInt() || location["zone_id"].asUInt() != destination ||
				!location["instance_id"].isUInt() || location["instance_id"].asUInt() != 0) {
				return response;
			}
			for (const auto *field : {"x", "y", "z", "heading"}) {
				if (!location[field].isNumeric() || !std::isfinite(location[field].asFloat())) {
					return response;
				}
			}
			position = glm::vec4(location["x"].asFloat(), location["y"].asFloat(), location["z"].asFloat(), location["heading"].asFloat());
		}
		if (auto *client = GetSupportClient(params)) {
			const bool same_zone = destination == zone->GetZoneID() && zone->GetInstanceID() == 0;
			client->Message(Chat::Yellow, "You have been moved by a Game Master");
			client->MovePC(destination, 0, position.x, position.y, position.z, position.w, 3,
				same_zone ? SummonPC : ZoneSolicited);
			response["status"] = same_zone ? "moved" : "requested";
		}
	}
	return response;
}

static bool HasSupportIds(const Json::Value &params, std::initializer_list<const char *> fields)
{
	if (!params.isObject()) {
		return false;
	}
	for (const auto *field : fields) {
		if (!params[field].isUInt() || params[field].asUInt() == 0) {
			return false;
		}
	}
	return true;
}

static bool IsSupportText(const Json::Value &value, size_t max_bytes)
{
	if (!value.isString()) {
		return false;
	}
	const auto text = value.asString();
	return !text.empty() && text.size() <= max_bytes &&
		std::none_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 32; });
}

// Each caller validates access and resolves its exact client and corpse.
// Do not search by character ID again after choosing the live session.
static Json::Value RestoreSupportCorpseExp(Client *client, Corpse *corpse)
{
	Json::Value response;
	response["status"] = "stale";
	if (!client) {
		response["status"] = "offline";
		return response;
	}
	if (!corpse) {
		response["status"] = "elsewhere";
		return response;
	}
	const auto character_id = client->CharacterID();
	const auto corpse_id = corpse->GetCorpseDBID();
	if (!corpse_id || !character_id || !corpse->IsPlayerCorpse() || corpse->GetCharID() != character_id) {
		return response;
	}
	// Let the player finish an open offer. The claim below also covers offers still in transit.
	if (corpse->IsBeingLooted() || client->IsRezzPending()) {
		response["status"] = "busy";
		return response;
	}
	if (corpse->IsRezzed()) {
		response["status"] = "already";
		return response;
	}
	const auto exp = corpse->GetRezExp();
	if (exp <= 0) {
		response["status"] = "no_exp";
		return response;
	}

	const auto claimed = database.ClaimCorpseResurrectionXP(corpse_id, character_id, exp);
	if (!claimed.Success()) {
		LogError("Unconfirmed support XP claim for character [{}], corpse [{}], XP [{}]. No award applied.",
			character_id, corpse_id, exp);
		response["status"] = "unknown";
		return response;
	}
	if (claimed.RowsAffected() != 1) {
		// An accepted rez marks only the database row, so the loaded corpse can lag behind it.
		auto state = database.QueryDatabase(fmt::format(
			"SELECT is_rezzed FROM character_corpses WHERE id = {} AND charid = {}",
			corpse_id, character_id
		));
		if (state.Success() && state.RowCount() == 1) {
			auto row = state.begin();
			if (row[0] && Strings::ToInt(row[0]) != 0) {
				corpse->IsRezzed(true);
				response["status"] = "already";
			}
		}
		return response;
	}

	corpse->IsRezzed(true);
	corpse->CompleteResurrection(false);
	client->SetEXP(
		ExpSource::Resurrection,
		static_cast<uint64>(client->GetEXP()) + static_cast<uint64>(exp),
		client->GetAAXP(),
		true
	);
	// The claim above is already saved, so save the award now rather than at the next character save.
	// The award stays in memory if this fails and is saved later; the claim is kept so it cannot pay twice.
	if (!database.SaveCharacterData(client, &client->GetPP(), &client->GetEPP())) {
		LogError("Unconfirmed save after support restored [{}] XP for character [{}], corpse [{}]",
			exp, character_id, corpse_id);
		response["status"] = "unconfirmed";
		return response;
	}
	client->Message(Chat::Yellow, "A Game Master restored the experience from your corpse.");
	response["status"] = "restored";
	response["exp"] = static_cast<Json::Int64>(exp);
	return response;
}

static Json::Value ApiRestoreSupportCorpseExp(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	if (!IsLocalSupportRequest(connection) || !HasSupportIds(params, {"character_id", "account_id", "corpse_id"})) {
		Json::Value response;
		response["status"] = "stale";
		return response;
	}
	auto *client = GetSupportClient(params);
	return RestoreSupportCorpseExp(client, client ? entity_list.GetCorpseByDBID(params["corpse_id"].asUInt()) : nullptr);
}

static LiveTarget FindLiveTarget(Spire::Kind kind, uint16_t id)
{
	switch (kind) {
		case Spire::Kind::Player: return DescribeLive(Spire::FindClient(entity_list.GetClientList(), id), true);
		case Spire::Kind::NPC:
		case Spire::Kind::Pet: return DescribeLive(entity_list.GetNPCByID(id), true);
		case Spire::Kind::PlayerCorpse:
		case Spire::Kind::NPCCorpse: return DescribeLive(entity_list.GetCorpseByID(id), true);
	}
	return {};
}

// A console flag change can reach the account row before the zone learns
// about it. Recheck the current owner and privileges only on an explicit
// player action. Ban includes this guard in its own atomic update.
static const char *CheckLivePlayer(Client *client)
{
	try {
		auto check = database.Prepare(
			"SELECT 1 FROM account a JOIN character_data c ON c.account_id = a.id "
			"WHERE a.id = ? AND c.id = ? AND c.deleted_at IS NULL AND c.gm = 0 AND a.status = 0"
		);
		if (check.Execute({client->AccountID(), client->CharacterID()}).RowCount() != 1) {
			return "protected";
		}
	} catch (const std::exception &) {
		return "failed";
	}
	return nullptr;
}

static const char *BanLivePlayer(Client *client, const std::string &reason)
{
	// Match Player Operations' permanent ban. Check ownership and staff
	// status atomically, including changes since this client logged in.
	const auto account = client->AccountID();
	try {
		auto ban = database.Prepare(
			"UPDATE account a JOIN character_data c ON c.account_id = a.id "
			"SET a.status = -2, a.ban_reason = ?, a.suspend_reason = '', a.suspendeduntil = '9999-12-31 23:59:59' "
			"WHERE a.id = ? AND c.id = ? AND c.deleted_at IS NULL AND c.gm = 0 AND a.status IN (0, -1)"
		);
		if (ban.Execute({std::string_view(reason), account, client->CharacterID()}).RowsAffected() != 1) {
			return "protected";
		}
	} catch (const std::exception &) {
		return "failed";
	}
	ServerPacket packet(ServerOP_FlagUpdate, sizeof(ServerFlagUpdate_Struct));
	auto *flag = reinterpret_cast<ServerFlagUpdate_Struct *>(packet.pBuffer);
	flag->account_id = account;
	flag->admin = -2;
	worldserver.SendPacket(&packet);
	client->WorldKick();
	return "ok";
}

static const char *MoveLiveTarget(const LiveTarget &target, const Json::Value &point, float z_offset = 0)
{
	const auto destination = Spire::ReadDestination(point, z_offset);
	if (!destination) {
		return "invalid";
	}
	auto *mob = target.mob;
	const glm::vec4 p(destination->x, destination->y, destination->z, mob->GetHeading());
	if (target.kind == Spire::Kind::Player) {
		const auto instance = Spire::SummonInstance(zone->GetInstanceID());
		mob->CastToClient()->MovePC(zone->GetZoneID(), instance, p.x, p.y, p.z, p.w, 2, GMSummon);
	} else if (target.kind == Spire::Kind::PlayerCorpse) {
		if (!mob->CastToCorpse()->MoveForSupport(zone->GetZoneID(), zone->GetInstanceID(), p, false)) {
			return "failed";
		}
	} else {
		if (mob->IsNPC()) {
			mob->StopNavigation();
		}
		mob->GMMove(p, true);
	}
	return "ok";
}

static Json::Value ApiLiveAction(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response;
	auto result = [&](const char *status) {
		response["status"] = status;
		return response;
	};
	if (!IsLiveSource(connection, params) || !RuleB(Zone, EnableSpireLivePositions) || !RuleB(Zone, EnableSpireLiveActions)) {
		return result("disabled");
	}
	if (!HasSupportIds(params, {"id", "token"}) || params["id"].asUInt() > UINT16_MAX ||
		!params["kind"].isUInt() || params["kind"].asUInt() > static_cast<uint32_t>(Spire::Kind::PlayerCorpse) ||
		!params["action"].isString() || !params["name"].isString()) {
		return result("invalid");
	}

	const auto action = Spire::ParseAction(params["action"].asString());
	const auto kind = static_cast<Spire::Kind>(params["kind"].asUInt());
	if (params.isMember("position") != (action == Spire::Move) ||
		params.isMember("play_feet") != (action == Spire::Summon && kind == Spire::Kind::Player)) {
		return result("invalid");
	}
	const auto id = static_cast<uint16_t>(params["id"].asUInt());
	const auto target = FindLiveTarget(kind, id);
	auto *mob = target.mob;
	if (!action || !mob || mob->GetID() != id || kind != target.kind || params["name"].asString() != target.name ||
		!LivePositions().CanAct(LiveSource(), id, kind, target.Key(), params["token"].asUInt(), action, std::chrono::steady_clock::now())) {
		return result("stale");
	}
	if (mob->IsCorpse() && mob->CastToCorpse()->IsBeingLooted()) {
		return result("busy");
	}
	if (kind == Spire::Kind::PlayerCorpse && (action == Spire::Summon || action == Spire::Restore)) {
		if (!target.recovery_owner) {
			return result("offline");
		}
		if (action == Spire::Restore && target.recovery_owner->IsRezzPending()) {
			return result("busy");
		}
	}
	if (!(target.actions & action)) {
		return result("protected");
	}
	if (kind == Spire::Kind::Player && action != Spire::Ban) {
		if (const auto *denied = CheckLivePlayer(mob->CastToClient())) {
			return result(denied);
		}
	}

	switch (action) {
		case Spire::Move:
			return result(MoveLiveTarget(target, params["position"]));
		case Spire::Heal:
			mob->RestoreHealth();
			return result("ok");
		case Spire::Kill:
			// The same path as #kill. A quest can prevent death.
			return result(mob->Death(mob, 0, SPELL_UNKNOWN, EQ::skills::SkillHandtoHand) ? "ok" : "prevented");
		case Spire::Depop:
			mob->CastToNPC()->Depop(true);
			return result("ok");
		case Spire::Kick:
			mob->CastToClient()->Kick("GM kick from Spire");
			return result("ok");
		case Spire::Ban:
			if (!IsSupportText(params["reason"], 200) || params["reason"].asString().find_first_not_of(' ') == std::string::npos) {
				return result("invalid");
			}
			return result(BanLivePlayer(mob->CastToClient(), params["reason"].asString()));
		case Spire::Remove:
			mob->CastToCorpse()->DepopNPCCorpse();
			return result("ok");
		case Spire::Summon:
			if (kind == Spire::Kind::Player) {
				return result(MoveLiveTarget(target, params["play_feet"], mob->GetZOffset()));
			}
			[[fallthrough]];
		case Spire::Restore: {
			if (kind != Spire::Kind::PlayerCorpse) {
				return result("invalid");
			}
			auto *corpse = mob->CastToCorpse();
			auto *owner = target.recovery_owner;
			if (action == Spire::Summon) {
				return result(corpse->MoveForSupport(zone->GetZoneID(), zone->GetInstanceID(), owner->GetPosition(), false) ? "ok" : "failed");
			}
			return RestoreSupportCorpseExp(owner, corpse);
		}
	}
	return result("invalid");
}

static bool ValidateAugmentsForItem(
	const EQ::ItemData *parent_item,
	const std::array<uint32, 6> &augs,
	Client *client = nullptr
)
{
	const bool enforce_wearable = RuleB(Inventory, EnforceAugmentWear);
	const bool enforce_restrictions = RuleB(Inventory, EnforceAugmentRestriction);
	const bool enforce_usable = RuleB(Inventory, EnforceAugmentUsability);
	const bool allow_invisible = RuleB(Items, SummonItemAllowInvisibleAugments);
	uint32 classes = parent_item ? parent_item->Classes : 0;
	uint32 races = parent_item ? parent_item->Races : 0;
	uint32 slots = parent_item ? parent_item->Slots : 0;
	for (int i = 0; i < 6; ++i) {
		if (augs[i] == 0) {
			continue;
		}
		if (!parent_item || !parent_item->IsClassCommon() || parent_item->AugType > 0) {
			return false;
		}
		const auto slot_type = parent_item->AugSlotType[i];
		if (slot_type < 1 || slot_type > 32) {
			return false;
		}
		const auto *aug_data = database.GetItem(augs[i]);
		if (!aug_data || !aug_data->IsClassCommon() || aug_data->AugType == 0) {
			return false;
		}
		if (enforce_wearable) {
			if (((1u << (slot_type - 1)) & aug_data->AugType) == 0) {
				return false;
			}
			if (!allow_invisible && parent_item->AugSlotVisible[i] == 0) {
				return false;
			}
		}
		if (client && enforce_restrictions && client->IsAugmentRestricted(parent_item->ItemType, aug_data->AugRestrict)) {
			return false;
		}
		if (enforce_usable) {
			if (parent_item->Classes && !(classes &= aug_data->Classes)) {
				return false;
			}
			if (parent_item->Races && !(races &= aug_data->Races)) {
				return false;
			}
			if (parent_item->Slots && !(slots &= aug_data->Slots)) {
				return false;
			}
		}
	}
	return true;
}

static bool ReadAugmentsParam(const Json::Value &value, std::array<uint32, 6> &out)
{
	out.fill(0);
	if (value.isNull()) {
		return true;
	}
	if (!value.isArray() || value.size() > 6) {
		return false;
	}
	for (Json::ArrayIndex i = 0; i < value.size(); ++i) {
		if (!value[i].isUInt()) {
			return false;
		}
		const uint32 aug_id = value[i].asUInt();
		if (aug_id != 0 && !database.GetItem(aug_id)) {
			return false;
		}
		out[i] = aug_id;
	}
	return true;
}

static Json::Value SerializeLiveLootItem(size_t index, const LootItem *li)
{
	Json::Value row(Json::objectValue);
	row["index"] = static_cast<Json::UInt64>(index);
	row["item_id"] = li->item_id;
	row["charges"] = li->charges;
	row["equip_slot"] = li->equip_slot;
	row["equipped"] = li->equip_slot >= EQ::invslot::EQUIPMENT_BEGIN && li->equip_slot <= EQ::invslot::EQUIPMENT_END;
	row["attuned"] = li->attuned;

	Json::Value augs(Json::arrayValue);
	const uint32 aug_ids[6] = {li->aug_1, li->aug_2, li->aug_3, li->aug_4, li->aug_5, li->aug_6};
	Json::Value aug_names(Json::arrayValue);
	Json::Value aug_icons(Json::arrayValue);
	for (uint32 aug_id : aug_ids) {
		augs.append(aug_id);
		const auto *aug = aug_id ? database.GetItem(aug_id) : nullptr;
		aug_names.append(aug ? aug->Name : "");
		aug_icons.append(aug ? aug->Icon : 0);
	}
	row["augments"] = augs;
	row["augment_names"] = aug_names;
	row["augment_icons"] = aug_icons;

	if (const auto *item = database.GetItem(li->item_id)) {
		row["name"] = item->Name;
		row["icon"] = item->Icon;
		row["stackable"] = item->Stackable;
		row["stack_size"] = item->StackSize;
		row["max_charges"] = item->MaxCharges;
		row["slots"] = item->Slots;
		row["item_class"] = item->ItemClass;
		Json::Value aug_types(Json::arrayValue);
		for (int i = 0; i < 6; ++i) {
			aug_types.append(item->AugSlotType[i]);
		}
		row["aug_slot_types"] = aug_types;
	} else {
		row["name"] = fmt::format("Unknown Item #{}", li->item_id);
		row["icon"] = 0;
		row["stackable"] = false;
		row["stack_size"] = 1;
		row["max_charges"] = 0;
		row["slots"] = 0;
		row["item_class"] = 0;
	}
	return row;
}

static Json::Value SerializeLiveLoot(const LiveTarget &target, bool editable)
{
	Json::Value response(Json::objectValue);
	response["status"] = "ok";
	response["kind"] = static_cast<int>(target.kind);
	response["editable"] = editable;
	response["busy"] = false;

	Json::Value coin(Json::objectValue);
	Json::Value items(Json::arrayValue);
	if (target.kind == Spire::Kind::NPC || target.kind == Spire::Kind::Pet) {
		auto *npc = target.mob->CastToNPC();
		response["loottable_id"] = npc->GetLoottableID();
		coin["platinum"] = npc->GetPlatinum();
		coin["gold"] = npc->GetGold();
		coin["silver"] = npc->GetSilver();
		coin["copper"] = npc->GetCopper();
		size_t idx = 0;
		for (const LootItem *li : npc->GetLootItems()) {
			if (li) {
				items.append(SerializeLiveLootItem(idx, li));
			}
			++idx;
		}
	} else if (target.kind == Spire::Kind::NPCCorpse) {
		auto *corpse = target.mob->CastToCorpse();
		response["busy"] = corpse->IsBeingLooted();
		if (corpse->IsBeingLooted()) {
			response["editable"] = false;
		}
		coin["platinum"] = corpse->GetPlatinum();
		coin["gold"] = corpse->GetGold();
		coin["silver"] = corpse->GetSilver();
		coin["copper"] = corpse->GetCopper();
		size_t idx = 0;
		for (const LootItem *li : corpse->GetLootItems()) {
			if (li) {
				items.append(SerializeLiveLootItem(idx, li));
			}
			++idx;
		}
	}
	response["coin"] = coin;
	response["items"] = items;
	return response;
}

static Json::Value SerializePlayerItem(int16 slot_id, const EQ::ItemInstance *inst, int bag_index = -1)
{
	Json::Value row(Json::objectValue);
	const auto *item = inst->GetItem();
	row["slot_id"] = slot_id;
	if (bag_index >= 0) {
		row["bag_index"] = bag_index;
	}
	row["item_id"] = inst->GetID();
	row["charges"] = inst->GetCharges();
	row["attuned"] = inst->IsAttuned();
	row["color"] = inst->GetColor();

	Json::Value augs(Json::arrayValue);
	Json::Value aug_names(Json::arrayValue);
	Json::Value aug_icons(Json::arrayValue);
	for (int i = 0; i < 6; ++i) {
		const uint32 aug_id = inst->GetAugmentItemID(i);
		augs.append(aug_id);
		const auto *aug = aug_id ? database.GetItem(aug_id) : nullptr;
		aug_names.append(aug ? aug->Name : "");
		aug_icons.append(aug ? aug->Icon : 0);
	}
	row["augments"] = augs;
	row["augment_names"] = aug_names;
	row["augment_icons"] = aug_icons;

	if (item) {
		const bool is_bag = inst->IsClassBag() && item->BagSlots > 0;
		row["name"] = item->Name;
		row["icon"] = item->Icon;
		row["is_bag"] = is_bag;
		row["bag_slots"] = is_bag ? item->BagSlots : 0;
		row["bag_size"] = is_bag ? item->BagSize : 0;
		row["bag_wr"] = is_bag ? item->BagWR : 0;
		row["bag_type"] = is_bag ? item->BagType : 0;
		row["stackable"] = item->Stackable;
		row["stack_size"] = item->StackSize;
		row["max_charges"] = item->MaxCharges;
		row["item_slots"] = item->Slots;
		row["item_size"] = item->Size;
		row["no_drop"] = item->NoDrop == 0;
		row["lore"] = item->LoreFlag;
		row["attuneable"] = item->Attuneable;
		Json::Value aug_types(Json::arrayValue);
		for (int i = 0; i < 6; ++i) {
			aug_types.append(item->AugSlotType[i]);
		}
		row["aug_slot_types"] = aug_types;
		if (is_bag && EQ::InventoryProfile::SupportsContainers(slot_id)) {
			row["bag_slot_base"] = EQ::InventoryProfile::CalcSlotId(slot_id, EQ::invbag::SLOT_BEGIN);
		}
	} else {
		row["name"] = fmt::format("Unknown Item #{}", inst->GetID());
		row["icon"] = 0;
		row["is_bag"] = false;
		row["bag_slots"] = 0;
	}
	return row;
}

static bool IsClientInventoryBusy(Client *client)
{
	return !client || client->IsDead() || client->IsZoning() || client->IsLooting() ||
		client->IsTrader() || client->IsBuyer() ||
		(client->trade && client->trade->state != TradeNone);
}

static bool LiveCursorLocked(EQ::InventoryProfile &inventory)
{
	// Hidden cursor entries and the contents of a cursor bag share storage.
	// A single visible, non-container item can safely be updated in isolation.
	const auto *item = inventory.GetItem(EQ::invslot::slotCursor);
	return inventory.CursorSize() > 1 || (item && item->IsClassBag());
}

static Json::Value SerializePlayerInventory(Client *client, bool editable)
{
	Json::Value response(Json::objectValue);
	const bool busy = IsClientInventoryBusy(client);
	const bool staff = client->GetGM() || client->Admin() > 0;
	const bool restricted = staff || client->Admin() != 0;
	response["status"] = "ok";
	response["kind"] = static_cast<int>(Spire::Kind::Player);
	response["editable"] = editable && !busy && !restricted;
	response["busy"] = busy;
	response["staff"] = staff;
	response["cursor_locked"] = LiveCursorLocked(client->GetInv());

	const uint64 possessions_mask = client->GetInv().GetLookup()->PossessionsBitmask;
	int general_slots = 0;
	for (int16 s = EQ::invslot::GENERAL_BEGIN; s <= EQ::invslot::GENERAL_END; ++s) {
		if (Spire::IsLivePossessionsSlot(s, possessions_mask)) {
			++general_slots;
		}
	}

	Json::Value ch(Json::objectValue);
	ch["name"] = client->GetCleanName();
	ch["level"] = client->GetLevel();
	ch["class_id"] = client->GetClass();
	ch["race_id"] = client->GetBaseRace();
	ch["gender"] = client->GetBaseGender();
	ch["deity"] = client->GetDeity();
	ch["hp"] = static_cast<Json::Int64>(client->GetHP());
	ch["max_hp"] = static_cast<Json::Int64>(client->GetMaxHP());
	ch["mana"] = static_cast<Json::Int64>(client->GetMana());
	ch["max_mana"] = static_cast<Json::Int64>(client->GetMaxMana());
	ch["endurance"] = static_cast<Json::Int64>(client->GetEndurance());
	ch["max_endurance"] = static_cast<Json::Int64>(client->GetMaxEndurance());
	ch["ac"] = client->GetAC();
	ch["atk"] = client->GetATKRating();
	ch["weight"] = client->CalcCurrentWeight();
	ch["str"] = client->GetSTR();
	ch["sta"] = client->GetSTA();
	ch["agi"] = client->GetAGI();
	ch["dex"] = client->GetDEX();
	ch["wis"] = client->GetWIS();
	ch["int"] = client->GetINT();
	ch["cha"] = client->GetCHA();
	ch["pr"] = client->GetPR();
	ch["mr"] = client->GetMR();
	ch["dr"] = client->GetDR();
	ch["fr"] = client->GetFR();
	ch["cr"] = client->GetCR();
	ch["cor"] = client->GetCorrup();
	ch["haste"] = client->GetHaste();
	ch["max_str"] = client->GetMaxSTR();
	ch["max_sta"] = client->GetMaxSTA();
	ch["max_agi"] = client->GetMaxAGI();
	ch["max_dex"] = client->GetMaxDEX();
	ch["max_wis"] = client->GetMaxWIS();
	ch["max_int"] = client->GetMaxINT();
	ch["max_cha"] = client->GetMaxCHA();
	ch["heroic_str"] = client->GetHeroicSTR();
	ch["heroic_sta"] = client->GetHeroicSTA();
	ch["heroic_agi"] = client->GetHeroicAGI();
	ch["heroic_dex"] = client->GetHeroicDEX();
	ch["heroic_wis"] = client->GetHeroicWIS();
	ch["heroic_int"] = client->GetHeroicINT();
	ch["heroic_cha"] = client->GetHeroicCHA();
	ch["max_pr"] = client->GetMaxPR();
	ch["max_mr"] = client->GetMaxMR();
	ch["max_dr"] = client->GetMaxDR();
	ch["max_fr"] = client->GetMaxFR();
	ch["max_cr"] = client->GetMaxCR();
	ch["max_cor"] = client->GetMaxCorrup();
	ch["heroic_pr"] = client->GetHeroicPR();
	ch["heroic_mr"] = client->GetHeroicMR();
	ch["heroic_dr"] = client->GetHeroicDR();
	ch["heroic_fr"] = client->GetHeroicFR();
	ch["heroic_cr"] = client->GetHeroicCR();
	ch["heroic_cor"] = client->GetHeroicCorrup();
	Json::Value mods(Json::objectValue);
	mods["hp_regen"] = static_cast<Json::Int64>(client->GetHPRegen());
	mods["hp_regen_cap"] = static_cast<Json::Int64>(client->CalcHPRegenCap());
	mods["mana_regen"] = static_cast<Json::Int64>(client->GetManaRegen());
	mods["mana_regen_cap"] = static_cast<Json::Int64>(client->CalcManaRegenCap());
	mods["end_regen"] = static_cast<Json::Int64>(client->GetEnduranceRegen());
	mods["end_regen_cap"] = static_cast<Json::Int64>(client->CalcEnduranceRegenCap());
	mods["shielding"] = client->GetShielding();
	mods["spell_shield"] = client->GetSpellShield();
	mods["dot_shield"] = client->GetDoTShield();
	mods["ds"] = client->GetDS();
	mods["ds_mitigation"] = client->GetDSMit();
	mods["avoidance"] = client->GetAvoidance();
	mods["accuracy"] = client->GetAccuracy();
	mods["stun_resist"] = client->GetStunResist();
	mods["strikethrough"] = client->GetStrikeThrough();
	mods["combat_effects"] = client->GetCombatEffects();
	mods["heal_amt"] = client->GetHealAmt();
	mods["spell_dmg"] = client->GetSpellDmg();
	mods["clairvoyance"] = client->GetClair();
	ch["mods"] = mods;
	ch["general_slots"] = general_slots;
	ch["possessions_mask"] = fmt::format("{}", possessions_mask);
	response["character"] = ch;

	Json::Value coin(Json::objectValue);
	coin["platinum"] = client->GetPlatinum();
	coin["gold"] = client->GetGold();
	coin["silver"] = client->GetSilver();
	coin["copper"] = client->GetCopper();
	response["coin"] = coin;

	Json::Value slots(Json::arrayValue);
	Json::Value bags(Json::objectValue);
	auto &inv = client->GetInv();
	for (int16 s = EQ::invslot::POSSESSIONS_BEGIN; s <= EQ::invslot::POSSESSIONS_END; ++s) {
		if (!Spire::IsLivePossessionsSlot(s, possessions_mask)) {
			continue;
		}
		const EQ::ItemInstance *inst = inv.GetItem(s);
		if (!inst || !inst->GetItem()) {
			continue;
		}
		slots.append(SerializePlayerItem(s, inst));
		if (inst->IsClassBag() && inst->GetItem() && inst->GetItem()->BagSlots > 0 &&
			EQ::InventoryProfile::SupportsContainers(s)) {
			Json::Value contents(Json::arrayValue);
			const uint8 bag_slots = inst->GetItem()->BagSlots;
			for (uint8 i = 0; i < bag_slots && i <= EQ::invbag::SLOT_END; ++i) {
				const int16 child_slot = EQ::InventoryProfile::CalcSlotId(s, i);
				const EQ::ItemInstance *child = inv.GetItem(child_slot);
				if (child && child->GetItem()) {
					contents.append(SerializePlayerItem(child_slot, child, i));
				}
			}
			bags[std::to_string(s)] = contents;
		}
	}
	response["slots"] = slots;
	response["bags"] = bags;
	return response;
}

static Json::Value ApiLiveInspect(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response(Json::objectValue);
	auto result = [&](const char *status) {
		response["status"] = status;
		return response;
	};
	if (!IsLiveSource(connection, params) || !RuleB(Zone, EnableSpireLivePositions)) {
		return result("disabled");
	}
	if (!HasSupportIds(params, {"id", "token"}) || params["id"].asUInt() > UINT16_MAX ||
		!params["kind"].isUInt() || params["kind"].asUInt() > static_cast<uint32_t>(Spire::Kind::PlayerCorpse) ||
		!params["name"].isString()) {
		return result("invalid");
	}
	const auto kind = static_cast<Spire::Kind>(params["kind"].asUInt());
	if (kind == Spire::Kind::PlayerCorpse) {
		return result("invalid");
	}
	const auto id = static_cast<uint16_t>(params["id"].asUInt());
	const auto target = FindLiveTarget(kind, id);
	if (!target.mob || target.mob->GetID() != id || kind != target.kind || params["name"].asString() != target.name ||
		!LivePositions().CanInspect(LiveSource(), id, kind, target.Key(), params["token"].asUInt(), std::chrono::steady_clock::now())) {
		return result("stale");
	}
	const bool manage = RuleB(Zone, EnableSpireLiveActions);
	if (kind == Spire::Kind::Player) {
		auto *client = target.mob->CastToClient();
		const bool can_edit = manage && (target.actions & Spire::EditInventory) != 0 && CheckLivePlayer(client) == nullptr;
		return SerializePlayerInventory(client, can_edit);
	}
	if (kind == Spire::Kind::NPC && target.mob->CastToNPC()->IsResumedFromZoneSuspend()) {
		auto loot = SerializeLiveLoot(target, false);
		loot["busy"] = true;
		return loot;
	}
	const bool can_edit = manage && (target.actions & Spire::EditLoot) != 0;
	return SerializeLiveLoot(target, can_edit);
}

static LootItem *FindLiveLootItem(const LootItems &items, size_t index, uint32 item_id)
{
	if (index >= items.size()) {
		return nullptr;
	}
	auto it = items.begin();
	std::advance(it, index);
	return *it && (*it)->item_id == item_id ? *it : nullptr;
}

static Json::Value ApiLiveLootEdit(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response(Json::objectValue);
	auto result = [&](const char *status) {
		response["status"] = status;
		return response;
	};
	if (!IsLiveSource(connection, params) || !RuleB(Zone, EnableSpireLivePositions) || !RuleB(Zone, EnableSpireLiveActions)) {
		return result("disabled");
	}
	if (!HasSupportIds(params, {"id", "token"}) || params["id"].asUInt() > UINT16_MAX ||
		!params["kind"].isUInt() || !params["name"].isString() || !params["op"].isString()) {
		return result("invalid");
	}
	const auto kind = static_cast<Spire::Kind>(params["kind"].asUInt());
	const auto op = params["op"].asString();
	if ((kind != Spire::Kind::NPC && kind != Spire::Kind::NPCCorpse) || !Spire::ValidLiveLootOp(op)) {
		return result("invalid");
	}
	const auto id = static_cast<uint16_t>(params["id"].asUInt());
	const auto target = FindLiveTarget(kind, id);
	if (!target.mob || target.mob->GetID() != id || kind != target.kind || params["name"].asString() != target.name ||
		!LivePositions().CanAct(LiveSource(), id, kind, target.Key(), params["token"].asUInt(), Spire::EditLoot, std::chrono::steady_clock::now())) {
		return result("stale");
	}
	if ((kind == Spire::Kind::NPC && target.mob->CastToNPC()->IsResumedFromZoneSuspend()) ||
		(kind == Spire::Kind::NPCCorpse && target.mob->CastToCorpse()->IsBeingLooted())) {
		return result("busy");
	}
	if (!(target.actions & Spire::EditLoot)) {
		return result("protected");
	}

	if (op == "coin") {
		for (const auto *field : {"platinum", "gold", "silver", "copper"}) {
			if (!params[field].isUInt() || params[field].asUInt() > 100000000u) {
				return result("invalid");
			}
		}
		const uint32 p = params["platinum"].asUInt();
		const uint32 g = params["gold"].asUInt();
		const uint32 s = params["silver"].asUInt();
		const uint32 c = params["copper"].asUInt();
		if (kind == Spire::Kind::NPC) {
			auto *npc = target.mob->CastToNPC();
			npc->SetPlatinum(p);
			npc->SetGold(g);
			npc->SetSilver(s);
			npc->SetCopper(c);
		} else {
			target.mob->CastToCorpse()->SetCash(c, s, g, p);
		}
		return SerializeLiveLoot(target, true);
	}

	if (op == "clear") {
		if (kind == Spire::Kind::NPC) {
			target.mob->CastToNPC()->ClearLootItemsWithWear();
		} else {
			auto *corpse = target.mob->CastToCorpse();
			std::vector<LootItem *> copy(corpse->GetLootItems().begin(), corpse->GetLootItems().end());
			for (LootItem *li : copy) {
				if (li) {
					corpse->RemoveItem(li);
				}
			}
		}
		return SerializeLiveLoot(target, true);
	}

	if (op == "add") {
		if (!params["item_id"].isUInt() || params["item_id"].asUInt() == 0) {
			return result("invalid");
		}
		const uint32 item_id = params["item_id"].asUInt();
		const auto *item_data = database.GetItem(item_id);
		if (!item_data) {
			return result("not_found");
		}
		if (!params["charges"].isNull() && !params["charges"].isInt()) {
			return result("invalid");
		}
		const int count = params["charges"].isNull() ?
			(!item_data->Stackable && item_data->MaxCharges > 0 ? item_data->MaxCharges : 1) : params["charges"].asInt();
		// LootItem stores an unsigned count but CreateItem takes a signed
		// value when a player loots it. Keep the inventory sentinel reserved.
		if (!Spire::ValidInventoryCharges(count, item_data->Stackable, item_data->StackSize)) {
			return result("invalid");
		}
		const auto charges = static_cast<uint16>(count);
		const bool equip = params["equip"].isBool() ? params["equip"].asBool() : false;
		if (kind == Spire::Kind::NPCCorpse && equip) {
			return result("invalid");
		}
		std::array<uint32, 6> augs{};
		if (!ReadAugmentsParam(params["augments"], augs) || !ValidateAugmentsForItem(item_data, augs)) {
			return result("invalid");
		}
		if (kind == Spire::Kind::NPC) {
			if (!target.mob->CastToNPC()->AddLiveLootItem(item_data, charges, equip, augs)) {
				return result("failed");
			}
		} else {
			auto *corpse = target.mob->CastToCorpse();
			const auto count = corpse->GetLootItems().size();
			corpse->AddItem(
				item_id, charges, EQ::invslot::SLOT_INVALID, augs[0], augs[1], augs[2], augs[3], augs[4], augs[5]
			);
			if (corpse->GetLootItems().size() != count + 1) {
				return result("failed");
			}
		}
		return SerializeLiveLoot(target, true);
	}

	if (!params["index"].isUInt() || !params["item_id"].isUInt() || params["item_id"].asUInt() == 0) {
		return result("invalid");
	}
	const size_t index = params["index"].asUInt();
	const uint32 item_id = params["item_id"].asUInt();

	if (op == "remove") {
		if (kind == Spire::Kind::NPC) {
			if (!target.mob->CastToNPC()->RemoveLootItemAt(index, item_id)) {
				return result("stale");
			}
		} else {
			auto *corpse = target.mob->CastToCorpse();
			auto *item = FindLiveLootItem(corpse->GetLootItems(), index, item_id);
			if (!item) {
				return result("stale");
			}
			corpse->RemoveItem(item);
		}
		return SerializeLiveLoot(target, true);
	}

	if (op == "update") {
		const auto *item_data = database.GetItem(item_id);
		if (!item_data) {
			return result("not_found");
		}
		if (!params["charges"].isInt() || !Spire::ValidInventoryCharges(
			params["charges"].asInt(), item_data->Stackable, item_data->StackSize
		)) {
			return result("invalid");
		}
		const auto charges = static_cast<uint16>(params["charges"].asInt());
		const bool equip = params["equip"].isBool() ? params["equip"].asBool() : false;
		if (kind == Spire::Kind::NPCCorpse && equip) {
			return result("invalid");
		}
		const bool has_augments_param = !params["augments"].isNull();
		std::array<uint32, 6> augs{};
		if (has_augments_param && (!ReadAugmentsParam(params["augments"], augs) || !ValidateAugmentsForItem(item_data, augs))) {
			return result("invalid");
		}
		if (kind == Spire::Kind::NPC) {
			auto *npc = target.mob->CastToNPC();
			if (!has_augments_param) {
				auto *li = FindLiveLootItem(npc->GetLootItems(), index, item_id);
				if (!li) {
					return result("stale");
				}
				augs = {li->aug_1, li->aug_2, li->aug_3, li->aug_4, li->aug_5, li->aug_6};
			}
			if (!npc->UpdateLootItemAt(index, item_id, charges, equip, augs)) {
				return result(FindLiveLootItem(npc->GetLootItems(), index, item_id) ? "failed" : "stale");
			}
		} else {
			auto *corpse = target.mob->CastToCorpse();
			auto *li = FindLiveLootItem(corpse->GetLootItems(), index, item_id);
			if (!li) {
				return result("stale");
			}
			li->charges = charges;
			if (has_augments_param) {
				li->aug_1 = augs[0];
				li->aug_2 = augs[1];
				li->aug_3 = augs[2];
				li->aug_4 = augs[3];
				li->aug_5 = augs[4];
				li->aug_6 = augs[5];
			}
		}
		return SerializeLiveLoot(target, true);
	}

	return result("invalid");
}

struct LiveSlotInfo {
	bool valid = false;
	bool is_equipment = false;
	bool is_general = false;
	bool is_cursor = false;
	bool is_bag_slot = false;
	int16 parent_slot = EQ::invslot::SLOT_INVALID;
	uint8 bag_size = 0;
	const EQ::ItemData *bag_item = nullptr;
};

static LiveSlotInfo ResolveLivePlayerSlot(Client *client, int16 slot_id)
{
	LiveSlotInfo info;
	const uint64 mask = client->GetInv().GetLookup()->PossessionsBitmask;
	if (slot_id >= EQ::invslot::POSSESSIONS_BEGIN && slot_id <= EQ::invslot::POSSESSIONS_END) {
		if (!Spire::IsLivePossessionsSlot(slot_id, mask)) {
			return info;
		}
		info.valid = true;
		info.is_equipment = slot_id >= EQ::invslot::EQUIPMENT_BEGIN && slot_id <= EQ::invslot::EQUIPMENT_END;
		info.is_general = slot_id >= EQ::invslot::GENERAL_BEGIN && slot_id <= EQ::invslot::GENERAL_END;
		info.is_cursor = slot_id == EQ::invslot::slotCursor;
		return info;
	}
	if (EQ::ValueWithin(slot_id, EQ::invbag::GENERAL_BAGS_BEGIN, EQ::invbag::GENERAL_BAGS_END)) {
		const int16 parent = EQ::InventoryProfile::CalcSlotId(slot_id);
		const uint8 bag_idx = EQ::InventoryProfile::CalcBagIdx(slot_id);
		if (parent < EQ::invslot::GENERAL_BEGIN || parent > EQ::invslot::GENERAL_END ||
			!Spire::IsLivePossessionsSlot(parent, mask)) {
			return info;
		}
		const EQ::ItemInstance *bag = client->GetInv().GetItem(parent);
		if (!bag || !bag->GetItem() || !bag->IsClassBag() || bag_idx >= bag->GetItem()->BagSlots) {
			return info;
		}
		info.valid = true;
		info.is_bag_slot = true;
		info.parent_slot = parent;
		info.bag_size = bag->GetItem()->BagSize;
		info.bag_item = bag->GetItem();
		return info;
	}
	if (EQ::ValueWithin(slot_id, EQ::invbag::CURSOR_BAG_BEGIN, EQ::invbag::CURSOR_BAG_END)) {
		const uint8 bag_idx = EQ::InventoryProfile::CalcBagIdx(slot_id);
		const EQ::ItemInstance *bag = client->GetInv().GetItem(EQ::invslot::slotCursor);
		if (!bag || !bag->GetItem() || !bag->IsClassBag() || bag_idx >= bag->GetItem()->BagSlots) {
			return info;
		}
		info.valid = true;
		info.is_bag_slot = true;
		info.parent_slot = EQ::invslot::slotCursor;
		info.bag_size = bag->GetItem()->BagSize;
		info.bag_item = bag->GetItem();
		return info;
	}
	return info;
}

static bool BagHasContents(const EQ::ItemInstance *inst)
{
	if (!inst || !inst->GetItem() || !inst->IsClassBag()) {
		return false;
	}
	for (uint8 i = 0; i < inst->GetItem()->BagSlots && i <= EQ::invbag::SLOT_END; ++i) {
		if (inst->GetItem(i) != nullptr) {
			return true;
		}
	}
	return false;
}

static void SendLiveSlotDeletePacket(Client *client, int16 slot_id)
{
	auto *outapp = new EQApplicationPacket(OP_MoveItem, sizeof(MoveItem_Struct));
	auto *del = reinterpret_cast<MoveItem_Struct *>(outapp->pBuffer);
	del->from_slot = static_cast<uint32>(slot_id);
	del->to_slot = 0xFFFFFFFF;
	del->number_in_stack = 0xFFFFFFFF;
	client->QueuePacket(outapp);
	safe_delete(outapp);
}

static bool IsLiveInstrument(const EQ::ItemData *item)
{
	if (!item) {
		return false;
	}
	return item->ItemType == EQ::item::ItemTypeWindInstrument ||
		item->ItemType == EQ::item::ItemTypeStringedInstrument ||
		item->ItemType == EQ::item::ItemTypeBrassInstrument ||
		item->ItemType == EQ::item::ItemTypePercussionInstrument;
}

static bool IsLiveWeapon(const EQ::ItemData *item)
{
	if (!item || !item->IsClassCommon()) {
		return false;
	}
	if (item->ItemType == EQ::item::ItemTypeArrow && item->Damage != 0) {
		return true;
	}
	return item->Damage != 0 && item->Delay != 0;
}

static bool CanEquipLiveItem(
	Client *client,
	const EQ::ItemData *item,
	int16 slot_id,
	const EQ::ItemData *opposing_hand_item
)
{
	// Match InventoryProfile::SwapItem and AutoPutLootInInventory without
	// modifying the live slots or their evolving timers before the DB commit.
	if (!item || !item->IsClassCommon() || item->IsClassBag() ||
		item->AugType > 0 || item->ItemType == EQ::item::ItemTypeAugmentation ||
		!Spire::CanEquipInSlot(slot_id, item->Slots) ||
		!item->IsEquipable(client->GetBaseRace(), client->GetBaseClass()) ||
		(client->GetDeity() && item->Deity && !(Deity::GetBitmask(client->GetDeity()) & item->Deity)) ||
		client->GetLevel() < item->ReqLevel) {
		return false;
	}
	if (slot_id == EQ::invslot::slotPrimary && opposing_hand_item) {
		if (item->IsType2HWeapon() || IsLiveInstrument(opposing_hand_item)) {
			return false;
		}
	}
	if (slot_id == EQ::invslot::slotSecondary) {
		if (IsLiveWeapon(item) && !client->CanThisClassDualWield()) {
			return false;
		}
		if (opposing_hand_item && (opposing_hand_item->IsType2HWeapon() || IsLiveInstrument(item))) {
			return false;
		}
	}
	return true;
}

static void RefreshLiveInventory(Client *client, std::initializer_list<int16> slots)
{
	client->CalcBonuses();
	client->ApplyWeaponsStance();
	for (const auto slot_id : slots) {
		if (slot_id < EQ::invslot::EQUIPMENT_BEGIN || slot_id > EQ::invslot::EQUIPMENT_END) {
			continue;
		}
		const uint8 material = EQ::InventoryProfile::CalcMaterialFromSlot(slot_id);
		if (EQ::textures::IsValidMaterial(material)) {
			client->GetPP().item_material.Slot[material].Material = client->GetEquipmentMaterial(material);
			client->SendWearChange(material);
		}
	}
	client->UpdateEquipmentLight();
	if (client->UpdateActiveLight()) {
		client->SendAppearancePacket(AppearanceType::Light, client->GetActiveLightType());
	}
}

static void SendLiveBagChildDeletePackets(Client *client, int16 slot_id, const EQ::ItemInstance *inst)
{
	if (!inst || !inst->IsClassBag() || !inst->GetItem()) {
		return;
	}
	for (uint8 i = 0; i < inst->GetItem()->BagSlots && i <= EQ::invbag::SLOT_END; ++i) {
		if (inst->GetItem(i)) {
			SendLiveSlotDeletePacket(client, EQ::InventoryProfile::CalcSlotId(slot_id, i));
		}
	}
}

static bool ItemsShareLore(const EQ::ItemData *a, const EQ::ItemData *b)
{
	if (!a || !b || !a->LoreFlag || !b->LoreFlag) {
		return false;
	}
	if (a->LoreGroup == -1 && b->ID == a->ID) {
		return true;
	}
	return a->LoreGroup > 0 && b->LoreGroup == a->LoreGroup;
}

static bool HasLoreConflictExcludingSlot(Client *client, const EQ::ItemData *item, int16 excluded_slot)
{
	if (!item || !item->LoreFlag) {
		return false;
	}
	const EQ::ItemInstance *existing = client->GetInv().GetItem(excluded_slot);
	if (existing && existing->GetItem()) {
		if (ItemsShareLore(item, existing->GetItem())) {
			return false;
		}
		for (int i = 0; i < 6; ++i) {
			const auto *existing_aug = existing->GetAugment(i);
			if (existing_aug && ItemsShareLore(item, existing_aug->GetItem())) {
				return false;
			}
		}
	}
	return client->CheckLoreConflict(item);
}

static bool ValidateLiveItemAugments(
	Client *client,
	const EQ::ItemData *parent_item,
	const std::array<uint32, 6> &augs,
	int16 excluded_slot,
	const char *&failure_status
)
{
	if (!ValidateAugmentsForItem(parent_item, augs, client)) {
		failure_status = "invalid";
		return false;
	}
	std::vector<const EQ::ItemData *> lore_seen;
	if (parent_item && parent_item->LoreFlag) {
		lore_seen.push_back(parent_item);
	}
	for (int i = 0; i < 6; ++i) {
		if (augs[i] == 0) {
			continue;
		}
		const auto *aug_data = database.GetItem(augs[i]);
		if (aug_data && aug_data->LoreFlag) {
			if (std::any_of(lore_seen.begin(), lore_seen.end(), [&](const EQ::ItemData *seen) {
				return ItemsShareLore(seen, aug_data);
			}) || HasLoreConflictExcludingSlot(client, aug_data, excluded_slot)) {
				failure_status = "lore_conflict";
				return false;
			}
			lore_seen.push_back(aug_data);
		}
	}
	return true;
}

static Json::Value ApiLiveInventoryEdit(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response(Json::objectValue);
	auto result = [&](const char *status) {
		response["status"] = status;
		return response;
	};
	if (!IsLiveSource(connection, params) || !RuleB(Zone, EnableSpireLivePositions) || !RuleB(Zone, EnableSpireLiveActions)) {
		return result("disabled");
	}
	if (!HasSupportIds(params, {"id", "token"}) || params["id"].asUInt() > UINT16_MAX ||
		!params["kind"].isUInt() || params["kind"].asUInt() != static_cast<uint32_t>(Spire::Kind::Player) ||
		!params["name"].isString() || !params["op"].isString()) {
		return result("invalid");
	}
	const auto op = params["op"].asString();
	if (!Spire::ValidLiveInventoryOp(op)) {
		return result("invalid");
	}
	const auto id = static_cast<uint16_t>(params["id"].asUInt());
	const auto target = FindLiveTarget(Spire::Kind::Player, id);
	if (!target.mob || target.mob->GetID() != id || target.kind != Spire::Kind::Player ||
		params["name"].asString() != target.name ||
		!LivePositions().CanAct(LiveSource(), id, Spire::Kind::Player, target.Key(), params["token"].asUInt(), Spire::EditInventory, std::chrono::steady_clock::now())) {
		return result("stale");
	}
	if (!(target.actions & Spire::EditInventory)) {
		return result("protected");
	}
	auto *client = target.mob->CastToClient();
	if (const auto *denied = CheckLivePlayer(client)) {
		return result(denied);
	}
	if (IsClientInventoryBusy(client)) {
		return result("busy");
	}

	if (op == "set_coin") {
		for (const auto *field : {"platinum", "gold", "silver", "copper"}) {
			if (!params[field].isUInt() || params[field].asUInt() > 2000000000u) {
				return result("invalid");
			}
		}
		auto &pp = client->GetPP();
		auto updated = pp;
		updated.platinum = params["platinum"].asUInt();
		updated.gold = params["gold"].asUInt();
		updated.silver = params["silver"].asUInt();
		updated.copper = params["copper"].asUInt();
		if (!database.SaveCharacterCurrency(client->CharacterID(), &updated)) {
			return result("failed");
		}
		pp.platinum = updated.platinum;
		pp.gold = updated.gold;
		pp.silver = updated.silver;
		pp.copper = updated.copper;
		client->SendMoneyUpdate();
		client->RecalcWeight();
		return SerializePlayerInventory(client, true);
	}

	if (op == "move_item") {
		if (!params["from_slot"].isUInt() || params["from_slot"].asUInt() > INT16_MAX ||
			!params["to_slot"].isUInt() || params["to_slot"].asUInt() > INT16_MAX ||
			!params["expected_from_item_id"].isUInt() || !params["expected_to_item_id"].isUInt()) {
			return result("invalid");
		}
		const int16 from_slot = static_cast<int16>(params["from_slot"].asInt());
		const int16 to_slot = static_cast<int16>(params["to_slot"].asInt());
		if (from_slot == to_slot || from_slot < 0 || to_slot < 0) {
			return result("invalid");
		}
		const auto from_info = ResolveLivePlayerSlot(client, from_slot);
		const auto to_info = ResolveLivePlayerSlot(client, to_slot);
		if (!from_info.valid || !to_info.valid || from_info.is_cursor || to_info.is_cursor ||
			from_info.parent_slot == EQ::invslot::slotCursor || to_info.parent_slot == EQ::invslot::slotCursor) {
			return result("invalid_slot");
		}
		if (to_info.parent_slot == from_slot || from_info.parent_slot == to_slot) {
			return result("invalid_slot");
		}
		auto &inv = client->GetInv();
		EQ::ItemInstance *src = inv.GetItem(from_slot);
		EQ::ItemInstance *dst = inv.GetItem(to_slot);
		const uint32 expected_from = params["expected_from_item_id"].asUInt();
		const uint32 expected_to = params["expected_to_item_id"].asUInt();
		if (!src || !src->GetItem() || src->GetID() != expected_from ||
			(dst ? dst->GetID() : 0u) != expected_to) {
			return result("stale");
		}
		auto post_move_item = [&](int16 slot) -> const EQ::ItemData * {
			if (slot == from_slot) {
				return dst ? dst->GetItem() : nullptr;
			}
			if (slot == to_slot) {
				return src ? src->GetItem() : nullptr;
			}
			const auto *existing_hand = inv.GetItem(slot);
			return existing_hand ? existing_hand->GetItem() : nullptr;
		};
		auto opposing_for = [&](int16 slot) -> const EQ::ItemData * {
			if (slot == EQ::invslot::slotPrimary) {
				return post_move_item(EQ::invslot::slotSecondary);
			}
			if (slot == EQ::invslot::slotSecondary) {
				return post_move_item(EQ::invslot::slotPrimary);
			}
			return nullptr;
		};
		if (to_info.is_equipment && !CanEquipLiveItem(client, src->GetItem(), to_slot, opposing_for(to_slot))) {
			return result("invalid_slot");
		}
		if (to_info.is_bag_slot && (
			!Spire::CanPlaceInContainer(src->IsClassBag(), src->GetItem()->Size, to_info.bag_size) ||
			!EQ::InventoryProfile::CanItemFitInContainer(src->GetItem(), to_info.bag_item)
		)) {
			return result("invalid_slot");
		}
		if (dst && dst->GetItem()) {
			if (from_info.is_equipment && !CanEquipLiveItem(client, dst->GetItem(), from_slot, opposing_for(from_slot))) {
				return result("invalid_slot");
			}
			if (from_info.is_bag_slot && (
				!Spire::CanPlaceInContainer(dst->IsClassBag(), dst->GetItem()->Size, from_info.bag_size) ||
				!EQ::InventoryProfile::CanItemFitInContainer(dst->GetItem(), from_info.bag_item)
			)) {
				return result("invalid_slot");
			}
		}

		if (!database.SaveInventoryChanges(client->CharacterID(), {{from_slot, src, dst}, {to_slot, dst, src}})) {
			return result("failed");
		}
		SendLiveBagChildDeletePackets(client, from_slot, src);
		SendLiveBagChildDeletePackets(client, to_slot, dst);
		inv.PopItem(from_slot);
		if (dst) {
			inv.PopItem(to_slot);
			inv.PushItem(from_slot, dst);
		}
		inv.PushItem(to_slot, src);

		SendLiveSlotDeletePacket(client, from_slot);
		SendLiveSlotDeletePacket(client, to_slot);
		if (const auto *placed_to = inv.GetItem(to_slot)) {
			client->SendItemPacket(to_slot, placed_to, ItemPacketTrade);
		}
		if (const auto *placed_from = inv.GetItem(from_slot)) {
			client->SendItemPacket(from_slot, placed_from, ItemPacketTrade);
		}
		RefreshLiveInventory(client, {from_slot, to_slot});
		return SerializePlayerInventory(client, true);
	}

	if (!params["slot_id"].isUInt() || params["slot_id"].asUInt() > INT16_MAX || !params["expected_item_id"].isUInt()) {
		return result("invalid");
	}
	const int16 slot_id = static_cast<int16>(params["slot_id"].asInt());
	const auto slot_info = ResolveLivePlayerSlot(client, slot_id);
	if (!slot_info.valid) {
		return result("invalid_slot");
	}
	auto &inv = client->GetInv();
	if (slot_info.parent_slot == EQ::invslot::slotCursor || (slot_info.is_cursor && LiveCursorLocked(inv))) {
		return result("busy");
	}
	EQ::ItemInstance *existing = inv.GetItem(slot_id);
	const uint32 expected_item_id = params["expected_item_id"].asUInt();
	if ((existing ? existing->GetID() : 0u) != expected_item_id) {
		return result("stale");
	}

	auto publish = [&](std::unique_ptr<EQ::ItemInstance> item) {
		if (!database.SaveInventoryChanges(client->CharacterID(), {{slot_id, existing, item.get()}})) {
			return result("failed");
		}
		if (existing) {
			if (op == "remove_item") {
				SendLiveBagChildDeletePackets(client, slot_id, existing);
			}
			inv.DeleteItem(slot_id);
			if (op != "update_item" || slot_info.is_cursor) {
				SendLiveSlotDeletePacket(client, slot_id);
			}
		}
		if (item) {
			inv.PushItem(slot_id, item.release());
			client->SendItemPacket(slot_id, inv.GetItem(slot_id), slot_info.is_cursor ? ItemPacketLimbo : ItemPacketTrade);
		}
		RefreshLiveInventory(client, {slot_id});
		return SerializePlayerInventory(client, true);
	};

	if (op == "remove_item") {
		if (!existing) {
			return result("stale");
		}
		const bool force_empty = params["force_empty"].isBool() && params["force_empty"].asBool();
		if (BagHasContents(existing) && !force_empty) {
			return result("bag_not_empty");
		}
		return publish(nullptr);
	}

	if (op == "update_item") {
		if (!existing || !existing->GetItem()) {
			return result("stale");
		}
		const auto *item_data = existing->GetItem();
		if (!params["charges"].isInt() || !Spire::ValidInventoryCharges(
			params["charges"].asInt(), item_data->Stackable, item_data->StackSize, existing->GetCharges()
		)) {
			return result("invalid");
		}
		std::array<uint32, 6> augs{};
		if (!ReadAugmentsParam(params["augments"], augs)) {
			return result("invalid");
		}
		if (!params["augments"].isNull()) {
			const char *aug_error = "invalid";
			if (!ValidateLiveItemAugments(client, item_data, augs, slot_id, aug_error)) {
				return result(aug_error);
			}
		}
		std::unique_ptr<EQ::ItemInstance> updated(existing->Clone());
		updated->SetCharges(static_cast<int16>(params["charges"].asInt()));
		if (params["attuned"].isBool()) {
			updated->SetAttuned(params["attuned"].asBool());
		}
		if (params["color"].isUInt()) {
			updated->SetColor(params["color"].asUInt());
		}
		if (!params["augments"].isNull()) {
			for (int i = 0; i < 6; ++i) {
				if (updated->GetAugmentItemID(i) == augs[i]) {
					continue;
				}
				updated->DeleteAugment(i);
				if (augs[i] != 0) {
					updated->PutAugment(&database, i, augs[i]);
					if (updated->GetAugmentItemID(i) != augs[i]) {
						return result("failed");
					}
				}
			}
		}
		return publish(std::move(updated));
	}

	if (op == "set_item") {
		if (!params["item_id"].isUInt() || params["item_id"].asUInt() == 0) {
			return result("invalid");
		}
		const uint32 item_id = params["item_id"].asUInt();
		const auto *item_data = database.GetItem(item_id);
		if (!item_data) {
			return result("not_found");
		}
		if (BagHasContents(existing)) {
			return result("bag_not_empty");
		}
		if (slot_info.is_cursor && item_data->IsClassBag()) {
			return result("invalid_slot");
		}
		if (slot_info.is_equipment) {
			const auto *other_hand = slot_id == EQ::invslot::slotPrimary
				? inv.GetItem(EQ::invslot::slotSecondary)
				: (slot_id == EQ::invslot::slotSecondary ? inv.GetItem(EQ::invslot::slotPrimary) : nullptr);
			if (!CanEquipLiveItem(client, item_data, slot_id, other_hand ? other_hand->GetItem() : nullptr)) {
				return result("invalid_slot");
			}
		}
		if (slot_info.is_bag_slot && (
			!Spire::CanPlaceInContainer(item_data->IsClassBag(), item_data->Size, slot_info.bag_size) ||
			!EQ::InventoryProfile::CanItemFitInContainer(item_data, slot_info.bag_item)
		)) {
			return result("invalid_slot");
		}
		if (HasLoreConflictExcludingSlot(client, item_data, slot_id)) {
			return result("lore_conflict");
		}
		int16 charges = 1;
		if (!params["charges"].isNull()) {
			if (!params["charges"].isInt() || !Spire::ValidInventoryCharges(
				params["charges"].asInt(), item_data->Stackable, item_data->StackSize
			)) {
				return result("invalid");
			}
			charges = static_cast<int16>(params["charges"].asInt());
		} else if (!item_data->Stackable && item_data->MaxCharges > 0) {
			charges = item_data->MaxCharges;
		}
		if (!Spire::ValidInventoryCharges(charges, item_data->Stackable, item_data->StackSize)) {
			return result("invalid");
		}
		std::array<uint32, 6> augs{};
		if (!ReadAugmentsParam(params["augments"], augs)) {
			return result("invalid");
		}
		const char *aug_error = "invalid";
		if (!ValidateLiveItemAugments(client, item_data, augs, slot_id, aug_error)) {
			return result(aug_error);
		}

		std::unique_ptr<EQ::ItemInstance> inst(database.CreateItem(item_data, charges));
		if (!inst) {
			return result("failed");
		}
		for (int i = 0; i < 6; ++i) {
			if (augs[i] != 0) {
				inst->PutAugment(&database, i, augs[i]);
				if (inst->GetAugmentItemID(i) != augs[i]) {
					return result("failed");
				}
			}
		}
		if (params["attuned"].isBool() && params["attuned"].asBool()) {
			inst->SetAttuned(true);
		}
		if (params["color"].isUInt() && params["color"].asUInt() != 0) {
			inst->SetColor(params["color"].asUInt());
		}

		return publish(std::move(inst));
	}

	return result("invalid");
}

static Json::Value ApiRemoveSupportLockout(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response;
	response["status"] = "stale";
	if (!IsLocalSupportRequest(connection) || !HasSupportIds(params, {"character_id", "account_id"}) ||
		!IsSupportText(params["expedition"], 128) || !IsSupportText(params["event"], 256)) {
		return response;
	}
	const auto expedition = params["expedition"].asString();
	const auto event = params["event"].asString();
	auto *client = GetSupportClient(params);
	if (!client) {
		response["status"] = "offline";
		return response;
	}

	const auto removed = database.QueryDatabase(fmt::format(
		"DELETE FROM character_expedition_lockouts WHERE character_id = {} "
		"AND expedition_name = '{}' AND event_name = '{}'",
		client->CharacterID(), Strings::Escape(expedition), Strings::Escape(event)
	));
	if (!removed.Success()) {
		response["status"] = "unavailable";
		return response;
	}
	if (removed.RowsAffected() == 0) {
		response["status"] = "gone";
		return response;
	}
	client->RemoveDzLockout(expedition, event);
	client->Message(
		Chat::Yellow,
		"%s",
		fmt::format("A Game Master removed your {} lockout ({}).", expedition, event).c_str()
	);
	response["status"] = "removed";
	return response;
}

static Json::Value ApiUpdateSupportTask(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response;
	response["status"] = "stale";
	if (!IsLocalSupportRequest(connection) || !HasSupportIds(params, {"character_id", "account_id", "task_id"}) ||
		params["task_id"].asUInt() > INT32_MAX || !params["action"].isString() || !params["activity_id"].isInt()) {
		return response;
	}
	const auto task_id = static_cast<int>(params["task_id"].asUInt());
	const auto action = params["action"].asString();
	const auto activity_id = params["activity_id"].asInt();
	const bool reset = action == "reset_activity";
	const bool update = action == "update_activity";
	const bool remove = action == "remove_task";
	int expected_done = 0;
	int count = 0;
	if (remove) {
		if (activity_id != -1) {
			return response;
		}
	} else if (reset || update) {
		if (activity_id < 0 || !params["expected_done"].isInt() || params["expected_done"].asInt() < 0) {
			return response;
		}
		expected_done = params["expected_done"].asInt();
		if (update) {
			if (!params["count"].isInt() || params["count"].asInt() < 1 || params["count"].asInt() > 1000) {
				return response;
			}
			count = params["count"].asInt();
		}
	} else {
		return response;
	}

	auto *client = GetSupportClient(params);
	if (!client) {
		response["status"] = "offline";
		return response;
	}
	if (!client->IsTaskStateLoaded()) {
		response["status"] = "busy";
		return response;
	}
	if (!client->IsTaskActive(task_id)) {
		response["status"] = "gone";
		return response;
	}
	const auto *task = TaskManager::Instance()->GetTaskData(task_id);
	if (!task) {
		return response;
	}
	if (task->type == TaskType::Shared) {
		response["status"] = "shared";
		return response;
	}
	if (!remove) {
		// The client's done-count lookup does not check the activity index itself.
		if (activity_id >= task->activity_count || activity_id >= MAXACTIVITIESPERTASK ||
			client->GetTaskActivityDoneCountFromTaskID(task_id, activity_id) != expected_done) {
			return response;
		}
		// Resetting a finished step would lower its count but leave it completed.
		if (!client->IsTaskActivityActive(task_id, activity_id)) {
			response["status"] = "inactive";
			return response;
		}
	}

	if (update) {
		client->UpdateTaskActivity(task_id, activity_id, count, false);
	} else if (reset) {
		client->ResetTaskActivity(task_id, activity_id);
	} else {
		client->RemoveTaskByTaskID(task_id);
	}
	bool saved = client->SaveTaskState();
	if (saved && !client->IsTaskActive(task_id)) {
		// Removing a task, or an update that completes it, clears it in memory even when deleting its
		// rows failed, and the save skips it. A completed task is recorded in completed_tasks, not here.
		auto left = database.QueryDatabase(fmt::format(
			"SELECT (SELECT COUNT(*) FROM character_tasks WHERE charid = {0} AND taskid = {1}) + "
			"(SELECT COUNT(*) FROM character_activities WHERE charid = {0} AND taskid = {1})",
			client->CharacterID(), task_id
		));
		auto row = left.begin();
		saved = left.Success() && left.RowCount() == 1 && row[0] && Strings::ToInt(row[0]) == 0;
	}
	// The change already shows in the player's task window, so tell them even if it was not saved.
	client->Message(Chat::Yellow, "A Game Master updated your tasks.");
	if (!saved) {
		response["status"] = "unavailable";
		return response;
	}

	const bool active = client->IsTaskActive(task_id);
	response["status"] = "updated";
	if (!remove) {
		int done = 0;
		if (active) {
			done = client->GetTaskActivityDoneCountFromTaskID(task_id, activity_id);
		} else if (update) {
			done = std::min(expected_done + count, task->activity_information[activity_id].goal_count);
		}
		response["done_count"] = done;
	}
	response["task_active"] = active;
	// Completed tasks are listed only when the server records them, so a finished update also counts.
	response["task_completed"] = client->IsTaskCompleted(task_id) || (update && !active);
	return response;
}

static Json::Value ApiSetSupportRevoked(EQ::Net::WebsocketServerConnection *connection, Json::Value params)
{
	Json::Value response;
	response["status"] = "stale";
	if (!IsLocalSupportRequest(connection) || !HasSupportIds(params, {"character_id", "account_id"}) ||
		!params["revoked"].isBool()) {
		return response;
	}
	const bool revoked = params["revoked"].asBool();
	auto *client = GetSupportClient(params);
	if (!client) {
		response["status"] = "offline";
		return response;
	}
	const auto result = database.QueryDatabase(fmt::format(
		"UPDATE account SET revoked = {} WHERE id = {}",
		revoked ? 1 : 0, client->AccountID()
	));
	if (!result.Success()) {
		response["status"] = "unavailable";
		return response;
	}
	client->SetRevoked(revoked);
	client->Message(
		Chat::Yellow,
		revoked ? "A Game Master has blocked your OOC, auction and shout channels. You can still send tells."
		        : "A Game Master has restored your OOC, auction and shout channels."
	);
	response["status"] = "applied";
	return response;
}

void RegisterApiService(std::unique_ptr<EQ::Net::WebsocketServer> &server)
{
	server->SetLoginHandler(CheckLogin);
	server->SetMethodHandler("get_packet_statistics", &ApiGetPacketStatistics, 50);
	server->SetMethodHandler("get_opcode_list", &ApiGetOpcodeList, 50);
	server->SetMethodHandler("get_npc_list_detail", &ApiGetNpcListDetail, 50);
	server->SetMethodHandler("get_door_list_detail", &ApiGetDoorListDetail, 50);
	server->SetMethodHandler("get_corpse_list_detail", &ApiGetCorpseListDetail, 50);
	server->SetMethodHandler("move_support_target", &ApiMoveSupportTarget, 200);
	server->SetMethodHandler("get_live_positions", &ApiGetLivePositions, 200);
	server->SetMethodHandler("live_zone_control", &ApiLiveZoneControl, 200);
	server->SetMethodHandler("live_action", &ApiLiveAction, 200);
	server->SetMethodHandler("live_inspect", &ApiLiveInspect, 200);
	server->SetMethodHandler("live_loot_edit", &ApiLiveLootEdit, 200);
	server->SetMethodHandler("live_inventory_edit", &ApiLiveInventoryEdit, 200);
	server->SetMethodHandler("get_support_location", &ApiGetSupportLocation, 200);
	server->SetMethodHandler("finish_support_corpse_move", &ApiFinishSupportCorpseMove, 200);
	server->SetMethodHandler("restore_support_corpse_exp", &ApiRestoreSupportCorpseExp, 200);
	server->SetMethodHandler("remove_support_lockout", &ApiRemoveSupportLockout, 200);
	server->SetMethodHandler("update_support_task", &ApiUpdateSupportTask, 200);
	server->SetMethodHandler("set_support_revoked", &ApiSetSupportRevoked, 200);
	server->SetMethodHandler("get_object_list_detail", &ApiGetObjectListDetail, 50);
	server->SetMethodHandler("get_mob_list_detail", &ApiGetMobListDetail, 50);
	server->SetMethodHandler("get_client_list_detail", &ApiGetClientListDetail, 50);
	server->SetMethodHandler("get_zone_attributes", &ApiGetZoneAttributes, 50);
	server->SetMethodHandler("get_logsys_categories", &ApiGetLogsysCategories, 50);
	server->SetMethodHandler("set_logging_level", &ApiSetLoggingLevel, 50);

	RegisterApiLogEvent(server);
}
