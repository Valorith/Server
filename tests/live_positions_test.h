#pragma once

#include "zone/live_positions.h"
#include "cppunit/cpptest.h"
#include <stdexcept>

class LivePositionsTest : public Test::Suite {
public:
	LivePositionsTest() {
		TEST_ADD(LivePositionsTest::GatesVisitsAndResynchronizes);
		TEST_ADD(LivePositionsTest::TracksMovementReuseAndRemoval);
		TEST_ADD(LivePositionsTest::RecycledZoneRequiresSnapshot);
		TEST_ADD(LivePositionsTest::StationaryNpcLevelChange);
	}

private:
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
};
