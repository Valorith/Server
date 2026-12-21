#pragma once

#include "world/spire_zone_start.h"
#include "cppunit/cpptest.h"
#include <memory>
#include <vector>

class SpireZoneStartTest : public Test::Suite {
public:
	SpireZoneStartTest()
	{
		TEST_ADD(SpireZoneStartTest::ParseTarget);
		TEST_ADD(SpireZoneStartTest::FailClosed);
		TEST_ADD(SpireZoneStartTest::IdempotentBoot);
		TEST_ADD(SpireZoneStartTest::RecheckAfterPlayerArrival);
		TEST_ADD(SpireZoneStartTest::OnlyExplicitBootsCanStayAwake);
	}

private:
	struct Worker {
		uint16_t zone = 0, instance = 0;
		bool connected = true, ready = true, booting = false, fixed = false;
		int port = 7001, players = 0, starts = 0;

		bool IsConnected() const { return connected; }
		const char *GetCompileTime() const { return ready ? "12:00" : ""; }
		uint16_t GetZoneID() const { return zone; }
		uint16_t GetInstanceID() const { return instance; }
		bool IsBootingUp() const { return booting; }
		bool IsStaticZone() const { return fixed; }
		int NumPlayers() const { return players; }
		std::string_view origin;
		void TriggerBootup(uint16_t id, uint16_t = 0, const char *admin = "", bool = false)
		{
			zone = id;
			booting = true;
			origin = admin;
			++starts;
		}
	};

	struct Pool {
		bool locked = false;
		std::vector<std::unique_ptr<Worker>> workers;
		bool IsZoneLocked(uint16_t) const { return locked; }
		const auto &getZoneServerList() const { return workers; }
		Worker &Add() { return *workers.emplace_back(std::make_unique<Worker>()); }
		Worker *FindByZoneID(uint16_t id) const
		{
			for (auto &worker : workers) {
				if (worker->zone == id && worker->instance == 0) {
					return worker.get();
				}
			}
			return nullptr;
		}
		std::string_view Start(uint16_t id = 54)
		{
			return Spire::StartBaseZone(*this, id, [](Worker *worker) { return worker->port; });
		}
	};

	void ParseTarget()
	{
		for (const auto *value : {"", "0", "-1", "+1", " 1", "1 ", "01", "1a", "1.0", "65536", "999999", "gfaydark"}) {
			TEST_ASSERT(Spire::ParseBaseZone(value) == 0);
		}
		TEST_ASSERT(Spire::ParseBaseZone("1") == 1);
		TEST_ASSERT(Spire::ParseBaseZone("65535") == 65535);
	}

	void FailClosed()
	{
		Pool pool;
		pool.Add().connected = false;
		pool.Add().fixed = true;
		pool.Add().players = 1;
		pool.Add().port = 0;
		pool.Add().instance = 2;
		pool.Add().booting = true;
		pool.Add().zone = 12;
		TEST_ASSERT(pool.Start() == "no_capacity");
		pool.Add();
		TEST_ASSERT(pool.Start(0) == "invalid");
		pool.locked = true;
		TEST_ASSERT(pool.Start() == "locked");
		pool.locked = false;
		auto &connecting = pool.Add();
		connecting.ready = false;
		TEST_ASSERT(pool.Start() == "unavailable");
		connecting.ready = true;
		connecting.zone = 54;
		connecting.port = 0;
		TEST_ASSERT(pool.Start() == "unavailable");
		for (auto &worker : pool.workers) {
			TEST_ASSERT(worker->starts == 0);
		}
	}

	void IdempotentBoot()
	{
		Pool pool;
		auto &instance = pool.Add();
		instance.zone = 54;
		instance.instance = 7;
		auto &first = pool.Add();
		auto &second = pool.Add();
		TEST_ASSERT(pool.Start() == "starting");
		TEST_ASSERT(pool.Start() == "starting");
		first.booting = false;
		TEST_ASSERT(pool.Start() == "running");
		TEST_ASSERT(first.zone == 54 && first.starts == 1);
		TEST_ASSERT(first.origin == Spire::PlayBoot);
		TEST_ASSERT(second.starts == 0 && instance.starts == 0);
	}

	void RecheckAfterPlayerArrival()
	{
		Pool pool;
		auto &first = pool.Add();
		auto &second = pool.Add();
		first.TriggerBootup(36);
		TEST_ASSERT(pool.Start() == "starting");
		TEST_ASSERT(first.zone == 36 && second.zone == 54);
		TEST_ASSERT(first.starts == 1 && second.starts == 1);
	}

	void OnlyExplicitBootsCanStayAwake()
	{
		using namespace std::chrono_literals;
		Spire::ZoneActivity activity;
		const auto start = Spire::ZoneActivity::Clock::now();
		TEST_ASSERT(!activity.RenewPlay(start));
		TEST_ASSERT(!activity.ProcessMobs() && !activity.InPlay());
		activity.BeginPlay(start);
		for (int n = 1; n <= 180; ++n) {
			const auto now = start + n * 1s;
			activity.ExpirePlay(now, true);
			TEST_ASSERT(activity.RenewPlay(now));
			TEST_ASSERT(activity.ProcessMobs() && activity.InPlay());
		}
		activity.SetQuestOverride(true);
		TEST_ASSERT(!activity.RenewPlay(start + 200s));
		TEST_ASSERT(!activity.RenewPlay(start + 201s));
		activity.ExpirePlay(start + 201s, true);
		TEST_ASSERT(activity.ProcessMobs() && !activity.InPlay());
		activity.SetQuestOverride(false);
		TEST_ASSERT(!activity.ProcessMobs());
		activity.BeginPlay(start);
		activity.ExpirePlay(start + 1s, false);
		TEST_ASSERT(!activity.RenewPlay(start + 2s));
		TEST_ASSERT(!activity.InPlay() && !activity.ProcessMobs());
	}
};
