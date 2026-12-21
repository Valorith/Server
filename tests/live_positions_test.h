#pragma once

#include "common/inventory_profile.h"
#include "common/spire_play.h"
#include "common/textures.h"
#include "zone/live_positions.h"
#include "cppunit/cpptest.h"
#include <limits>
#include <stdexcept>

class LivePositionsTest : public Test::Suite {
public:
	LivePositionsTest() {
		TEST_ADD(LivePositionsTest::GatesVisitsAndResynchronizes);
		TEST_ADD(LivePositionsTest::TracksMovementReuseAndRemoval);
		TEST_ADD(LivePositionsTest::RecycledZoneRequiresSnapshot);
		TEST_ADD(LivePositionsTest::SameZoneRestartInvalidatesActors);
		TEST_ADD(LivePositionsTest::StationaryNpcLevelChange);
		TEST_ADD(LivePositionsTest::CombatSignals);
		TEST_ADD(LivePositionsTest::PvpRequiresEligibleOpponents);
		TEST_ADD(LivePositionsTest::StationaryCombatTransitions);
		TEST_ADD(LivePositionsTest::RechecksLiveTarget);
		TEST_ADD(LivePositionsTest::TracksCorpseAndPermissions);
		TEST_ADD(LivePositionsTest::DistinguishesRecoveryFromModeration);
		TEST_ADD(LivePositionsTest::PlacesPlayerAtPlayFeet);
		TEST_ADD(LivePositionsTest::ClassifiesSwarmPets);
		TEST_ADD(LivePositionsTest::ExcludesServerHelpers);
		TEST_ADD(LivePositionsTest::TracksOnlineClientsAfterHover);
		TEST_ADD(LivePositionsTest::RejectsRecycledIncarnations);
		TEST_ADD(LivePositionsTest::ValidatesLiveInspectAndInventoryHelpers);
		TEST_ADD(LivePositionsTest::RefreshesOnlyVisibleEquipmentMaterials);
	}

private:
	void RefreshesOnlyVisibleEquipmentMaterials() {
		const auto visible = [](int16 slot) {
			return EQ::textures::IsValidMaterial(EQ::InventoryProfile::CalcMaterialFromSlot(slot));
		};
		TEST_ASSERT(visible(EQ::invslot::slotHead));
		TEST_ASSERT(visible(EQ::invslot::slotSecondary));
		TEST_ASSERT(!visible(EQ::invslot::slotNeck));
		TEST_ASSERT(!visible(EQ::invslot::slotFinger1));
		TEST_ASSERT(!visible(EQ::invslot::slotFinger2));
		TEST_ASSERT(!EQ::textures::IsValidMaterial(EQ::textures::materialCount));
	}

	using Clock = std::chrono::steady_clock;
	Json::Value Changes(const Json::Value &frame) {
		Json::Value changes;
		Json::Reader reader;
		if (!reader.parse(frame["rows"].asString(), changes)) {
			throw std::runtime_error("Invalid live rows");
		}
		return changes;
	}

	void GatesVisitsAndResynchronizes() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		int scans = 0;
		auto visit = [&](auto emit) {
			++scans;
			emit(1, Spire::Kind::NPC, 1, 2, 3, 4, "Rat", 5, 6, {36, 2, 0, 3, 1});
		};
		TEST_ASSERT(positions.Sample(false, {4, 0, 0}, 0, now, visit)["status"].asString() == "disabled");
		TEST_ASSERT(scans == 0);
		auto start = positions.Sample(true, {4, 0, 0}, 0, now, visit);
		TEST_ASSERT(start["full"].asBool() && Changes(start).size() == 1);
		TEST_ASSERT(positions.Sample(true, {4, 0, 0}, 1, now + 20ms, visit)["status"].asString() == "busy");
		TEST_ASSERT(positions.Sample(false, {4, 0, 0}, 1, now + 200ms, visit)["status"].asString() == "disabled");
		TEST_ASSERT(scans == 1);
		auto reset = positions.Sample(true, {4, 0, 0}, 99, now + 400ms, visit);
		TEST_ASSERT(reset["full"].asBool() && Changes(reset).size() == 1);
	}

	void RecycledZoneRequiresSnapshot() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		uint32_t since = 0;
		for (auto source : {Spire::Source{4, 0, 0}, {4, 31, 0}, {4, 31, 1}, {5, 31, 1}}) {
			auto frame = positions.Sample(true, source, since, now, [](auto emit) {
				emit(1, Spire::Kind::Player, 1, 2, 3, 4, "Scout", 0, 0, {1, 0, 0, 6, 3});
			});
			TEST_ASSERT(frame["full"].asBool() && Changes(frame).size() == 1);
			since = frame["seq"].asUInt();
			now += 200ms;
		}
	}

	void SameZoneRestartInvalidatesActors() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		Spire::ZoneActivity first, second;
		const Spire::Source before{4, 0, 0, first.LiveBoot()}, after{4, 0, 0, second.LiveBoot()};
		TEST_ASSERT(before.boot == first.LiveBoot() && before.boot != after.boot);
		const Spire::Identity actor{1, 1234, 7};
		const auto now = Clock::now();
		auto visit = [&](auto emit) {
			emit(5, Spire::Kind::NPC, 1, 2, 3, 4, "Rat", 1234, 7, {36, 2, 0, 3, 1}, actor, Spire::Depop);
		};
		const auto frame = positions.Sample(true, before, 0, now, visit);
		const auto token = Changes(frame)[0][15].asUInt();
		const auto since = frame["seq"].asUInt();
		TEST_ASSERT(positions.CanAct(before, 5, Spire::Kind::NPC, actor, token, Spire::Depop, now));
		TEST_ASSERT(!positions.CanAct(after, 5, Spire::Kind::NPC, actor, token, Spire::Depop, now));
		TEST_ASSERT(!positions.CanInspect(after, 5, Spire::Kind::NPC, actor, token, now));
		TEST_ASSERT(positions.Sample(true, after, since, now + 10ms, visit)["status"] == "busy");
		const auto fresh = positions.Sample(true, after, since, now + 200ms, visit);
		TEST_ASSERT(fresh["full"].asBool() && Changes(fresh)[0][15].asUInt() != token);
		TEST_ASSERT(!positions.CanInspect(after, 5, Spire::Kind::NPC, actor, token, now + 200ms));
	}

	void CombatSignals() {
		struct Actor {
			bool engaged = false;
			int aggro = 0;
			int calls = 0;
			bool IsEngaged() { return engaged; }
			Actor *CastToClient() { ++calls; return this; }
			int GetAggroCount() { return aggro; }
		} mob;
		using Spire::Kind;
		TEST_ASSERT(!Spire::InLiveCombat(&mob, Kind::Player));
		mob.aggro = 1;
		TEST_ASSERT(Spire::InLiveCombat(&mob, Kind::Player));
		TEST_ASSERT(!Spire::InLiveCombat(&mob, Kind::NPC));
		mob.aggro = 0;
		mob.engaged = true;
		TEST_ASSERT(Spire::InLiveCombat(&mob, Kind::Player));
		TEST_ASSERT(Spire::InLiveCombat(&mob, Kind::NPC));
		TEST_ASSERT(Spire::InLiveCombat(&mob, Kind::Pet));
		TEST_ASSERT(!Spire::InLiveCombat(&mob, Kind::PlayerCorpse));
		TEST_ASSERT(!Spire::InLiveCombat(&mob, Kind::NPCCorpse));
		TEST_ASSERT(mob.calls == 3);
	}

	void PvpRequiresEligibleOpponents() {
		struct Player {
			uint16_t id, opponent;
			bool accepted = false, pvp = false;
			uint16_t GetID() const { return id; }
			uint16_t GetDuelTarget() const { return opponent; }
			bool IsDueling() const { return accepted; }
			bool GetPVP() const { return pvp; }
		};
		Player a{7, 8}, b{8, 7};
		TEST_ASSERT(!Spire::LivePvpPair(&a, &b)); // pending invitation
		a.accepted = true;
		TEST_ASSERT(!Spire::LivePvpPair(&a, &b));
		b.accepted = true;
		TEST_ASSERT(Spire::LivePvpPair(&a, &b));
		b.opponent = 9;
		TEST_ASSERT(!Spire::LivePvpPair(&a, &b));
		b.pvp = true;
		TEST_ASSERT(!Spire::LivePvpPair(&a, &b));
		a.pvp = true;
		TEST_ASSERT(Spire::LivePvpPair(&a, &b));
		TEST_ASSERT(!Spire::LivePvpPair(&a, &a));
	}

	void StationaryCombatTransitions() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		uint32_t since = 0;
		auto sample = [&](bool combat, float x = 1) {
			const auto frame = positions.Sample(true, {4, 0, 0}, since, now, [&](auto emit) {
				emit(1, Spire::Kind::NPC, x, 2, 3, 4, "Scout", 10, 27, {1, 0, 0, 6, 3}, {42, 10, 27},
					Spire::Heal, combat);
			});
			since = frame["seq"].asUInt();
			now += 200ms;
			return Changes(frame);
		};
		const auto idle = sample(false);
		TEST_ASSERT(idle[0].size() == 17);
		const auto fighting = sample(true);
		TEST_ASSERT(fighting[0].size() == 18 && fighting[0][17].asUInt() == 1);
		TEST_ASSERT(fighting[0][15] == idle[0][15] && fighting[0][16] == idle[0][16]);
		TEST_ASSERT(sample(true).empty());
		TEST_ASSERT(sample(true, 4)[0].size() == 5);
		since = 0;
		TEST_ASSERT(sample(true, 4)[0][17].asUInt() == 1);
		const auto cleared = sample(false, 4);
		TEST_ASSERT(cleared[0].size() == 17 && cleared[0][15] == idle[0][15]);
		TEST_ASSERT(sample(false, 4).empty());
	}

	void RechecksLiveTarget() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		Spire::Source source{4, 31, 1};
		Spire::Identity actor{10, 30, 40};
		auto visit = [&](auto emit) {
			emit(1, Spire::Kind::Player, 1, 2, 3, 4, "Scout", 0, 0, {1, 0, 0, 6, 3}, actor, Spire::Move | Spire::Kick);
		};
		auto token = Changes(positions.Sample(true, source, 0, now, visit))[0][15].asUInt();
		TEST_ASSERT(token && positions.CanAct(source, 1, Spire::Kind::Player, actor, token, Spire::Kick, now));
		TEST_ASSERT(!positions.CanAct({4, 0, 1}, 1, Spire::Kind::Player, actor, token, Spire::Kick, now));
		TEST_ASSERT(!positions.CanAct(source, 1, Spire::Kind::NPC, actor, token, Spire::Kick, now));
		TEST_ASSERT(!positions.CanAct(source, 1, Spire::Kind::Player, actor, token, Spire::Ban, now));
		TEST_ASSERT(!positions.CanAct(source, 1, Spire::Kind::Player, actor, token, Spire::Move, now + 3s));
		// A second viewer requests a snapshot. The first viewer's selection is still valid.
		TEST_ASSERT(Changes(positions.Sample(true, source, 0, now + 200ms, visit))[0][15].asUInt() == token);
		actor.owner++;
		TEST_ASSERT(!positions.CanAct(source, 1, Spire::Kind::Player, actor, token, Spire::Kick, now + 300ms));
		auto updated = Changes(positions.Sample(true, source, 2, now + 400ms, visit));
		TEST_ASSERT(updated.size() == 1 && updated[0][15].asUInt() != token);
		TEST_ASSERT(!positions.CanAct(source, 1, Spire::Kind::Player, actor, token, Spire::Kick, now + 400ms));
		TEST_ASSERT(Spire::ParseAction("run") == 0 && Spire::ParseAction("ban") == Spire::Ban);
	}

	void PlacesPlayerAtPlayFeet() {
		TEST_ASSERT(Spire::SummonInstance(0) == UINT32_MAX);
		TEST_ASSERT(Spire::SummonInstance(31) == 31);
		Json::Value point;
		point["x"] = 12.125;
		point["y"] = -45.5;
		TEST_ASSERT(!Spire::ReadDestination(point, 3.75f));
		point["z"] = -8;
		const auto human = Spire::ReadDestination(point, 3.75f);
		const auto illusion = Spire::ReadDestination(point, 6.f);
		const auto teleport = Spire::ReadDestination(point);
		TEST_ASSERT(human && human->x == 12.125f && human->y == -45.5f && human->z == -4.25f);
		TEST_ASSERT(illusion && illusion->z == -2.f);
		TEST_ASSERT(teleport && teleport->z == -8.f);
		TEST_ASSERT(!Spire::ReadDestination(point, std::numeric_limits<float>::quiet_NaN()));
		point["z"] = 99999;
		TEST_ASSERT(!Spire::ReadDestination(point, 3.75f));
		point["z"] = "0";
		TEST_ASSERT(!Spire::ReadDestination(point));
	}

	void ClassifiesSwarmPets() {
		const auto npc = Spire::DescribeNpc(0, 0, true);
		TEST_ASSERT(npc.kind == Spire::Kind::NPC && npc.owner == 0);
		TEST_ASSERT(npc.actions == (Spire::Move | Spire::Heal | Spire::Kill | Spire::Depop | Spire::EditLoot));
		const auto swarm = Spire::DescribeNpc(0, 42, true);
		TEST_ASSERT(swarm.kind == Spire::Kind::Pet && swarm.owner == 42);
		TEST_ASSERT(swarm.actions == (Spire::Move | Spire::Heal));
		const auto pet = Spire::DescribeNpc(43, 42, true);
		TEST_ASSERT(pet.owner == 43 && pet.kind == swarm.kind && pet.actions == swarm.actions);
		TEST_ASSERT(Spire::DescribeNpc(0, 42, false).actions == 0);
	}

	void ExcludesServerHelpers() {
		struct Npc {
			uint32_t type = 1001;
			bool aura = false, mount = false, depop = false;
			uint8_t body = BodyType::Humanoid;
			bool targetable = true;
			uint8_t GetBodyType() const { return body; }
			bool IsTargetable() const { return targetable; }
			uint32_t GetNPCTypeID() const { return type; }
			bool GetDepop() const { return depop; }
			bool IsZoneController() const { return type == 10; }
			bool IsAura() const { return aura; }
			bool IsHorse() const { return mount; }
			bool IsTrap() const { return false; }
			bool IsBot() const { return false; }
			bool IsMerc() const { return false; }
		};
		Npc npc, helper{500}, controller{10}, aura{1001, true}, horse{1001, false, true};
		TEST_ASSERT(Spire::IsVisibleNpc(&npc));
		TEST_ASSERT(!Spire::IsVisibleNpc(&helper));
		TEST_ASSERT(!Spire::IsVisibleNpc(&controller));
		TEST_ASSERT(!Spire::IsVisibleNpc(&aura));
		TEST_ASSERT(!Spire::IsVisibleNpc(&horse));
		for (auto body : {BodyType::NoTarget, BodyType::NoTarget2, BodyType::InvisibleMan, BodyType::Special}) {
			npc.body = body;
			TEST_ASSERT(!Spire::IsVisibleNpc(&npc));
		}
		npc.body = BodyType::Humanoid;
		npc.targetable = false;
		TEST_ASSERT(!Spire::IsVisibleNpc(&npc));
		npc.targetable = true;
		npc.depop = true;
		TEST_ASSERT(!Spire::IsVisibleNpc(&npc));
	}

	void TracksOnlineClientsAfterHover() {
		struct Player {
			uint16_t id;
			bool offline = false;
			uint16_t GetID() const { return id; }
			bool Connected() const { return true; }
			bool IsOffline() const { return offline; }
			bool GetHideMe() const { return false; }
			bool IsDead() const { return false; }
			bool IsZoning() const { return false; }
		};
		Player live{41}, trader{7, true};
		std::unordered_map<uint16_t, Player *> clients{{41, &live}, {7, &trader}};
		TEST_ASSERT(Spire::IsVisibleClient(Spire::FindClient(clients, 41)));
		TEST_ASSERT(!Spire::IsVisibleClient(Spire::FindClient(clients, 7)));
		live.id = 0;
		TEST_ASSERT(!Spire::IsVisibleClient(&live));
		live.id = 42;
		TEST_ASSERT(!Spire::FindClient(clients, 41));
		TEST_ASSERT(Spire::FindClient(clients, 42) == &live);
		TEST_ASSERT(Spire::IsVisibleClient(&live));
	}

	void RejectsRecycledIncarnations() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		const auto now = Clock::now();
		const Spire::Source source{4, 0, 0};
		Spire::Identity actor{1, 1234, 7};
		Spire::Appearance appearance{36, 2, 0, 3, 1, 5};
		auto visit = [&](auto emit) {
			emit(5, Spire::Kind::NPC, 1, 2, 3, 4, "a_rat000", 1234, 7, appearance, actor, Spire::Depop);
		};
		const auto token = Changes(positions.Sample(true, source, 0, now, visit))[0][15].asUInt();
		// An illusion keeps the target. Recreating the same NPC must
		// immediately invalidate commands, even before the next sample.
		appearance.model = 54;
		TEST_ASSERT(Changes(positions.Sample(true, source, 1, now + 200ms, visit))[0][15].asUInt() == token);
		++actor.incarnation;
		TEST_ASSERT(!positions.CanAct(source, 5, Spire::Kind::NPC, actor, token, Spire::Depop, now + 201ms));
		const auto next = Changes(positions.Sample(true, source, 2, now + 400ms, visit))[0][15].asUInt();
		TEST_ASSERT(next != token && positions.CanAct(source, 5, Spire::Kind::NPC, actor, next, Spire::Depop, now + 400ms));
	}

	void DistinguishesRecoveryFromModeration() {
		TEST_ASSERT(Spire::PlayerActions(0, false) == (Spire::Move | Spire::Heal | Spire::Kill | Spire::Kick | Spire::Ban | Spire::Summon | Spire::EditInventory));
		TEST_ASSERT(Spire::PlayerActions(-1, false) == Spire::Ban);
		TEST_ASSERT(!Spire::PlayerActions(-2, false));
		TEST_ASSERT(!Spire::PlayerActions(100, false));
		TEST_ASSERT(!Spire::PlayerActions(0, true));
		TEST_ASSERT(Spire::SavedCorpseActions(false, true) == Spire::Move);
		TEST_ASSERT(Spire::SavedCorpseActions(true, false) == (Spire::Move | Spire::Summon));
		TEST_ASSERT(Spire::SavedCorpseActions(true, true) == (Spire::Move | Spire::Summon | Spire::Restore));
	}

	void TracksCorpseAndPermissions() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		Spire::Source source{4, 0, 0};
		Spire::Identity key{12, 14, 0};
		auto kind = Spire::Kind::NPC;
		uint32_t mask = Spire::Kill | Spire::Move;
		auto visit = [&](auto emit) {
			emit(2, kind, 1, 2, 3, 4, "Orc", 14, 0, {54, 2, 1, 6, 3, 12}, key, mask);
		};
		auto old = Changes(positions.Sample(true, source, 0, now, visit))[0][15].asUInt();
		kind = Spire::Kind::NPCCorpse;
		mask = Spire::Remove | Spire::Move;
		auto corpse = Changes(positions.Sample(true, source, 1, now + 200ms, visit));
		auto token = corpse[0][15].asUInt();
		TEST_ASSERT(corpse[0][1].asInt() == 3 && corpse[0][16].asUInt() == mask && token != old);
		TEST_ASSERT(!positions.CanAct(source, 2, kind, key, old, Spire::Move, now + 200ms));
		TEST_ASSERT(positions.CanAct(source, 2, kind, key, token, Spire::Remove, now + 200ms));
		mask = 0;
		auto locked = Changes(positions.Sample(true, source, 2, now + 400ms, visit));
		TEST_ASSERT(locked[0][16].asUInt() == 0 && locked[0][15].asUInt() == token);
		TEST_ASSERT(!positions.CanAct(source, 2, kind, key, token, Spire::Remove, now + 400ms));
		auto gone = positions.Sample(true, source, 3, now + 600ms, [](auto) {});
		TEST_ASSERT(gone["removed"].size() == 1 && gone["removed"][0].asUInt() == 2);
	}

	void StationaryNpcLevelChange() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		Spire::Appearance guard{44, 2, 1, 5, 3, 10};
		auto visit = [&](auto emit) {
			emit(2, Spire::Kind::NPC, 4, 5, 6, 0, "Guard", 10, 11, guard);
		};
		auto start = positions.Sample(true, {4, 0, 0}, 0, now, visit);
		TEST_ASSERT(Changes(start)[0][14].asUInt() == 10);
		guard.level = 25;
		auto changed = positions.Sample(true, {4, 0, 0}, 1, now + 200ms, visit);
		TEST_ASSERT(!changed["full"].asBool() && Changes(changed)[0][14].asUInt() == 25);
		auto still = positions.Sample(true, {4, 0, 0}, 2, now + 400ms, visit);
		TEST_ASSERT(Changes(still).empty());
	}

	void TracksMovementReuseAndRemoval() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		float x = 1;
		Spire::Appearance appearance{1, 0, 0, 6, 3.125f};
		auto visit = [&](auto emit) {
			emit(1, Spire::Kind::Player, x, 2, 3, 511, "Player", 0, 0, appearance);
			emit(2, Spire::Kind::NPC, 4, 5, 6, 0, "Guard", 10, 11, {44, 2, 1, 5, 3});
		};
		auto start = positions.Sample(true, {4, 0, 0}, 0, now, visit);
		TEST_ASSERT(Changes(start).size() == 2 && Changes(start)[1][8].asUInt() == 11);
		auto still = positions.Sample(true, {4, 0, 0}, 1, now + 200ms, visit);
		TEST_ASSERT(!still["full"].asBool() && Changes(still).empty() && still["removed"].empty());
		x = 8;
		auto move = positions.Sample(true, {4, 0, 0}, 2, now + 400ms, visit);
		TEST_ASSERT(Changes(move).size() == 1 && Changes(move)[0].size() == 5 && Changes(move)[0][1].asFloat() == 8);
		appearance.model = 128;
		auto illusion = positions.Sample(true, {4, 0, 0}, 3, now + 600ms, visit);
		TEST_ASSERT(Changes(illusion).size() == 1 && Changes(illusion)[0][9].asUInt() == 128);
		TEST_ASSERT(Changes(illusion)[0][13].asFloat() == 3.125f);
		auto reuse = positions.Sample(true, {4, 0, 0}, 4, now + 800ms, [](auto emit) {
			emit(2, Spire::Kind::Pet, 4, 5, 6, 0, "Pet \"Q\"", 12, 0, {42, 2, 0, 3, 1});
		});
		TEST_ASSERT(reuse["removed"].size() == 1 && reuse["removed"][0].asUInt() == 1);
		TEST_ASSERT(Changes(reuse).size() == 1 && Changes(reuse)[0][6].asString() == "Pet \"Q\"");
	}

	void ValidatesLiveInspectAndInventoryHelpers() {
		using namespace std::chrono_literals;
		Spire::Positions positions;
		auto now = Clock::now();
		Spire::Source source{4, 0, 0};
		Spire::Identity player_id{7, 101, 202};
		auto visit = [&](auto emit) {
			// Read-only mode (actions == 0) still permits CanInspect on observed targets.
			emit(3, Spire::Kind::Player, 1, 2, 3, 4, "Hero", 0, 0, {1, 0, 0, 6, 3, 50}, player_id, 0);
		};
		auto token = Changes(positions.Sample(true, source, 0, now, visit))[0][15].asUInt();
		TEST_ASSERT(token != 0);
		TEST_ASSERT(positions.CanInspect(source, 3, Spire::Kind::Player, player_id, token, now));
		TEST_ASSERT(!positions.CanAct(source, 3, Spire::Kind::Player, player_id, token, Spire::EditInventory, now));
		TEST_ASSERT(!positions.CanInspect({4, 1, 0}, 3, Spire::Kind::Player, player_id, token, now));
		TEST_ASSERT(!positions.CanInspect(source, 3, Spire::Kind::NPC, player_id, token, now));
		TEST_ASSERT(!positions.CanInspect(source, 3, Spire::Kind::Player, player_id, token, now + 3s));

		TEST_ASSERT(Spire::ValidLiveLootOp("add") && Spire::ValidLiveLootOp("update") &&
			Spire::ValidLiveLootOp("remove") && Spire::ValidLiveLootOp("clear") && Spire::ValidLiveLootOp("coin"));
		TEST_ASSERT(!Spire::ValidLiveLootOp("drop"));

		TEST_ASSERT(Spire::ValidLiveInventoryOp("set_item") && Spire::ValidLiveInventoryOp("update_item") &&
			Spire::ValidLiveInventoryOp("remove_item") && Spire::ValidLiveInventoryOp("move_item") &&
			Spire::ValidLiveInventoryOp("set_coin"));
		TEST_ASSERT(!Spire::ValidLiveInventoryOp("summon"));
		TEST_ASSERT(Spire::ValidInventoryCharges(-1, false, 1, -1));
		TEST_ASSERT(!Spire::ValidInventoryCharges(-1, true, 20, -1));
		TEST_ASSERT(!Spire::ValidInventoryCharges(-1, false, 1));
		TEST_ASSERT(!Spire::ValidInventoryCharges(-2, false, 1, -1));
		TEST_ASSERT(Spire::ValidInventoryCharges(0, false, 1));
		TEST_ASSERT(Spire::ValidInventoryCharges(20, true, 20));
		TEST_ASSERT(!Spire::ValidInventoryCharges(0, true, 20));
		TEST_ASSERT(!Spire::ValidInventoryCharges(21, true, 20));
		TEST_ASSERT(Spire::ValidInventoryCharges(32766, false, 1));
		TEST_ASSERT(!Spire::ValidInventoryCharges(32767, false, 1));
		TEST_ASSERT(!Spire::ValidInventoryCharges(32768, false, 1));
		TEST_ASSERT(!Spire::ValidInventoryCharges(65535, false, 1));
		TEST_ASSERT(!Spire::ValidInventoryCharges(65535, true, 65535));

		TEST_ASSERT(Spire::CanEquipInSlot(13, 1u << 13));
		TEST_ASSERT(!Spire::CanEquipInSlot(14, 1u << 13));
		TEST_ASSERT(!Spire::CanEquipInSlot(23, 0xFFFFFFFFu));
		TEST_ASSERT(!Spire::CanEquipInSlot(-1, 0xFFFFFFFFu));

		TEST_ASSERT(Spire::CanPlaceInContainer(false, 2, 4));
		TEST_ASSERT(!Spire::CanPlaceInContainer(false, 5, 4));
		TEST_ASSERT(!Spire::CanPlaceInContainer(true, 1, 4));

		const uint64_t rof2_mask = 0x00000003FFFFFFFFull;
		TEST_ASSERT(Spire::IsLivePossessionsSlot(0, rof2_mask));
		TEST_ASSERT(Spire::IsLivePossessionsSlot(32, rof2_mask));
		TEST_ASSERT(Spire::IsLivePossessionsSlot(33, rof2_mask));
		TEST_ASSERT(!Spire::IsLivePossessionsSlot(34, rof2_mask));
		TEST_ASSERT(!Spire::IsLivePossessionsSlot(31, 0x000000027FFFFFFFull)); // 8-bag client lacks General9/10
	}
};
