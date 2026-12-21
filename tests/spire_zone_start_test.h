#pragma once

#include "world/spire_zone_start.h"
#include "zone/spire_zone_control.h"
#include "zone/zone_event_scheduler.h"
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
		TEST_ADD(SpireZoneStartTest::OnlyNewBootGetsAnIdentity);
		TEST_ADD(SpireZoneStartTest::MixedWorkersUseCompatibleBoots);
		TEST_ADD(SpireZoneStartTest::RecheckAfterPlayerArrival);
		TEST_ADD(SpireZoneStartTest::ReusedWorkerRestoresScheduledHotzone);
		TEST_ADD(SpireZoneStartTest::OnlyExplicitPlayCanStayAwake);
		TEST_ADD(SpireZoneStartTest::HoldReopensButKeepAndStatusCannot);
		TEST_ADD(SpireZoneStartTest::RechecksBeforeEmptyStop);
		TEST_ADD(SpireZoneStartTest::TracksTransfersUntilAuthOrTimeout);
		TEST_ADD(SpireZoneStartTest::UnloadingWaitsForOrderedAdmissions);
	}

private:
	struct Worker {
		uint16_t zone = 0, instance = 0;
		bool connected = true, ready = true, booting = false, fixed = false, control = true, stopping = false;
		int port = 7001, players = 0, starts = 0;

		bool IsConnected() const { return connected; }
		bool SupportsSpireControl() const { return control; }
		bool IsSpireStopping() const { return stopping; }
		const char *GetCompileTime() const { return ready ? "12:00" : ""; }
		uint16_t GetZoneID() const { return zone; }
		uint16_t GetInstanceID() const { return instance; }
		bool IsBootingUp() const { return booting; }
		bool IsStaticZone() const { return fixed; }
		int NumPlayers() const { return players; }
		std::string origin;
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
		connecting.port = 7001;
		connecting.stopping = true;
		TEST_ASSERT(pool.Start() == "unavailable");
		connecting.stopping = false;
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

	void OnlyNewBootGetsAnIdentity()
	{
		Pool pool;
		auto &worker = pool.Add();
		const auto port = [](Worker *w) { return w->port; };
		std::string token;
		TEST_ASSERT(std::string_view(Spire::StartBaseZone(pool, 54, port, &token)) == "starting");
		TEST_ASSERT(token.size() == 36 && Spire::PlayBootToken(worker.origin) == token);
		TEST_ASSERT(Spire::PlayBootToken(worker.origin.substr(0, worker.origin.size() - 1)).empty());
		TEST_ASSERT(Spire::PlayBootToken(worker.origin + "x").empty());
		TEST_ASSERT(Spire::PlayBootToken(Spire::PlayBoot).empty());
		worker.origin.back() = 'g';
		TEST_ASSERT(Spire::PlayBootToken(worker.origin).empty());
		TEST_ASSERT(std::string_view(Spire::StartBaseZone(pool, 54, port, &token)) == "starting");
		TEST_ASSERT(worker.starts == 1 && token.empty());
	}

	void MixedWorkersUseCompatibleBoots()
	{
		Pool pool;
		const auto port = [](Worker *w) { return w->port; };
		std::string token;
		auto &old = pool.Add();
		old.control = false;
		TEST_ASSERT(!Spire::SupportsZoneControl(pool));
		TEST_ASSERT(std::string_view(Spire::StartBaseZone(pool, 54, port, &token)) == "no_capacity");
		TEST_ASSERT(!old.starts && token.empty());
		auto &current = pool.Add();
		TEST_ASSERT(std::string_view(Spire::StartBaseZone(pool, 54, port, &token)) == "starting");
		TEST_ASSERT(current.starts == 1 && !old.starts && !token.empty());
		TEST_ASSERT(pool.Start(118) == "starting" && old.origin == Spire::PlayBoot);
		old.connected = false;
		TEST_ASSERT(Spire::SupportsZoneControl(pool));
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

	void ReusedWorkerRestoresScheduledHotzone()
	{
		struct Scheduler : ZoneEventScheduler {
			using ZoneEventScheduler::m_active_events;
			using ZoneEventScheduler::m_events;
			using ZoneEventScheduler::ForEachActiveOnBoot;
		} scheduler;

		auto hot = ServerScheduledEventsRepository::NewEntity();
		hot.id = 1;
		hot.event_type = ServerEvents::EVENT_TYPE_HOT_ZONE_ACTIVE;
		hot.event_data = "qeynos2,gfaydark,crushbone";
		hot.year_start = 2000;
		auto rule = hot;
		rule.id = 2;
		rule.event_type = ServerEvents::EVENT_TYPE_RULE_CHANGE;
		auto flag = hot;
		flag.id = 3;
		flag.event_type = ServerEvents::EVENT_TYPE_CONTENT_FLAG_CHANGE;
		scheduler.m_events = {hot, rule, flag};
		scheduler.m_active_events = {rule, flag};
		TEST_ASSERT(!scheduler.HotzoneOnBoot("gfaydark", false));

		// A poll in a different zone remembers the event even without a match.
		scheduler.m_active_events.push_back(hot);
		TEST_ASSERT(!scheduler.HotzoneOnBoot("qeynos", false));
		TEST_ASSERT(scheduler.HotzoneOnBoot("qeynos", true));
		TEST_ASSERT(scheduler.HotzoneOnBoot("gfaydark", false));
		TEST_ASSERT(scheduler.HotzoneOnBoot("crushbone", false));
		TEST_ASSERT(scheduler.m_active_events.size() == 3);

		// Changes received while idle supersede the cached active entry.
		scheduler.m_events.front().event_data = "qeynos";
		TEST_ASSERT(!scheduler.HotzoneOnBoot("gfaydark", false));
		TEST_ASSERT(scheduler.HotzoneOnBoot("qeynos", false));
		scheduler.m_events.front().year_end = 2001;
		TEST_ASSERT(!scheduler.HotzoneOnBoot("qeynos", false));
		TEST_ASSERT(scheduler.m_active_events.size() == 2 &&
			scheduler.m_active_events[0].id == rule.id && scheduler.m_active_events[1].id == flag.id);

		scheduler.m_active_events.push_back(hot);
		scheduler.m_events.erase(scheduler.m_events.begin());
		TEST_ASSERT(scheduler.HotzoneOnBoot("gfaydark", true));
		TEST_ASSERT(scheduler.m_active_events.size() == 2);

		scheduler.m_events.front().event_data = "Zone:EnableSpireLiveActions=false";
		std::string applied;
		auto apply = [&](const auto &event) { applied = event.event_data; };
		scheduler.ForEachActiveOnBoot(ServerEvents::EVENT_TYPE_RULE_CHANGE, apply);
		TEST_ASSERT(applied == "Zone:EnableSpireLiveActions=false");
		scheduler.m_events.erase(scheduler.m_events.begin());
		applied.clear();
		scheduler.ForEachActiveOnBoot(ServerEvents::EVENT_TYPE_RULE_CHANGE, apply);
		TEST_ASSERT(applied.empty() && scheduler.m_active_events.size() == 1 && scheduler.m_active_events[0].id == flag.id);
	}

	void OnlyExplicitPlayCanStayAwake()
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

	struct RunningZone {
		Spire::ZoneActivity activity;
		Spire::ZoneActivity::Clock::time_point now{};
		std::string token = "01234567-89ab-4cde-8123-456789abcdef";
		uint32_t instance = 0, version = 0;
		bool fixed = false, occupied = false, stopped = false, can_unload = true;

		uint32_t GetZoneID() const { return 54; }
		uint32_t GetInstanceID() const { return instance; }
		uint32_t GetInstanceVersion() const { return version; }
		bool IsStaticZone() const { return fixed; }
		bool IsSpireOccupied() const { return occupied; }
		const std::string &GetSpireBootToken() const { return token; }
		bool MatchesSpireBoot(const std::string &value) const { return token == value; }
		bool IsSpirePlayActive() const { return activity.PlayActive(now); }
		void BeginSpirePlay(const std::string &) { activity.BeginPlay(now, true); }
		bool RenewSpirePlay() { return activity.RenewPlay(now); }
		bool StopForSpire(const std::string &value) { return stopped = can_unload && MatchesSpireBoot(value); }

		Json::Value Request(const char *op, const std::string &value = {})
		{
			Json::Value params;
			params["zone"] = GetZoneID();
			params["version"] = version;
			params["instance"] = instance;
			params["op"] = op;
			if (!value.empty()) {
				params["token"] = value;
			}
			return Spire::ControlBaseZone(*this, params, [&](const auto &boot) {
				Spire::StopRequest request{GetZoneID(), "socket", boot, "request", now + std::chrono::seconds(2)};
				request.Finish(this, nullptr, now);
				return request.Read("socket", GetZoneID(), "request", now);
			});
		}
	};

	void HoldReopensButKeepAndStatusCannot()
	{
		using namespace std::chrono_literals;
		RunningZone zone;
		const auto first = zone.Request("status");
		TEST_ASSERT(first.size() == 5 && first["status"] == "ok" && first["token"] == zone.token);
		TEST_ASSERT(!first["active"].asBool() && !first["occupied"].asBool() && !first["static"].asBool());
		TEST_ASSERT(zone.Request("keep", zone.token)["status"] == "inactive");
		zone.occupied = true;
		const auto held = zone.Request("hold", zone.token);
		TEST_ASSERT(held["status"] == "ok" && held["token"] == zone.token);
		TEST_ASSERT(held["active"].asBool() && held["occupied"].asBool());
		zone.now += 19s;
		TEST_ASSERT(zone.Request("status")["active"].asBool());
		zone.now += 1s;
		// Even before the next timer callback, neither a read nor keep can reopen.
		TEST_ASSERT(!zone.Request("status")["active"].asBool());
		TEST_ASSERT(zone.Request("keep", zone.token)["status"] == "inactive");
		zone.activity.ExpirePlay(zone.now, true);
		TEST_ASSERT(zone.Request("hold", zone.token)["active"].asBool());
		zone.now += 19s;
		const auto kept = zone.Request("keep", zone.token);
		TEST_ASSERT(kept["active"].asBool() && kept["token"] == zone.token);
		zone.now += 2s;
		TEST_ASSERT(zone.IsSpirePlayActive());
		zone.activity.ExpirePlay(zone.now, false);
		TEST_ASSERT(zone.Request("keep", zone.token)["status"] == "inactive");
	}

	void RechecksBeforeEmptyStop()
	{
		RunningZone zone;
		const auto previous = zone.Request("status")["token"].asString();
		zone.token = "aaaa1111-2222-4333-8444-555555555555";
		for (const auto *op : {"hold", "keep", "stop"}) {
			TEST_ASSERT(zone.Request(op)["status"] == "invalid");
			TEST_ASSERT(zone.Request(op, "short")["status"] == "invalid");
			const auto stale = zone.Request(op, previous);
			TEST_ASSERT(stale.size() == 1 && stale["status"] == "stale");
			zone.fixed = true;
			TEST_ASSERT(zone.Request("status")["static"].asBool());
			TEST_ASSERT(zone.Request(op, zone.token)["status"] == "static");
			zone.fixed = false;
		}
		TEST_ASSERT(zone.Request("status", zone.token)["status"] == "invalid");
		TEST_ASSERT(zone.Request("restart", zone.token)["status"] == "invalid");
		zone.instance = 5;
		TEST_ASSERT(zone.Request("stop", zone.token)["status"] == "invalid");
		zone.instance = 0;
		zone.version = 1;
		TEST_ASSERT(zone.Request("stop", zone.token)["status"] == "invalid");
		zone.version = 0;
		TEST_ASSERT(!zone.Request("status")["occupied"].asBool());
		zone.occupied = true;
		const auto denied = zone.Request("stop", zone.token);
		TEST_ASSERT(denied.size() == 1 && denied["status"] == "occupied");
		TEST_ASSERT(!zone.stopped && !zone.IsSpirePlayActive());
		zone.occupied = false;
		zone.can_unload = false;
		TEST_ASSERT(zone.Request("stop", zone.token)["status"] == "unavailable");
		zone.can_unload = true;
		const auto stopped = zone.Request("stop", zone.token);
		TEST_ASSERT(zone.stopped && stopped.size() == 1 && stopped["status"] == "stopped");
	}

	void UnloadingWaitsForOrderedAdmissions()
	{
		using namespace std::chrono_literals;
		RunningZone zone;
		const auto now = Spire::StopRequest::Clock::now();
		const Spire::StopRequest start{54, "owner", zone.token, "op", now + 2s};
		auto request = start;
		const auto reply = request.Read("owner", 54, "op", now);
		TEST_ASSERT(reply["status"] == "pending" && reply["token"] == "op");
		TEST_ASSERT(request.Read("other", 54, "op", now)["status"] == "unknown");
		TEST_ASSERT(request.Read("owner", 55, "op", now)["status"] == "unknown");
		TEST_ASSERT(request.Read("owner", 54, "old", now)["status"] == "unknown");
		// World approved the player before the stop but the transfer packet
		// reached the zone after the operator's confirmation.
		zone.occupied = true;
		request.Finish(&zone, nullptr, now + 1s);
		TEST_ASSERT(request.Read("owner", 54, "op", now + 1s)["status"] == "occupied");
		zone.occupied = false;
		request.Finish(&zone, nullptr, now + 1s);
		TEST_ASSERT(!zone.stopped);
		for (auto code : {"locked", "stale", "disabled", "occupied"}) {
			request = start;
			request.Finish(&zone, code, now);
			TEST_ASSERT(!zone.stopped && request.Read("owner", 54, "op", now)["status"] == code);
		}
		request = start;
		request.Finish(&zone, nullptr, now + 2s);
		TEST_ASSERT(!zone.stopped && request.Read("owner", 54, "op", now + 2s)["status"] == "unknown");
		Spire::AdmissionGate gate;
		gate.Begin("op");
		int resumed = 0;
		gate.Defer("bard", [&]() { resumed += 10; });
		gate.Defer("bard", [&]() { ++resumed; });
		gate.Defer("druid", [&]() { ++resumed; });
		gate.Complete("old");
		TEST_ASSERT(gate.Active() && !resumed);
		gate.Complete("op");
		TEST_ASSERT(!gate.Active() && resumed == 2);
		gate.Begin("slow");
		gate.Defer("ranger", [&]() { ++resumed; });
		gate.Complete("op");
		TEST_ASSERT(gate.Active() && resumed == 2);
		gate.Reset();
		gate.Reset();
		TEST_ASSERT(!gate.Active() && resumed == 3);
		request = start;
		request.Finish(&zone, nullptr, now);
		TEST_ASSERT(zone.stopped && request.Read("owner", 54, "op", now)["status"] == "stopped");
		TEST_ASSERT(request.Read("owner", 54, "op", now + 10s)["status"] == "unknown");
		// A slow SaveZoneState() must still leave 6 seconds to read back the result.
		zone.stopped = false;
		request = start;
		request.Finish(&zone, nullptr, now + 1s, now + 12s);
		TEST_ASSERT(zone.stopped && request.Read("owner", 54, "op", now + 13s)["status"] == "stopped");
		TEST_ASSERT(request.Read("owner", 54, "op", now + 19s)["status"] == "unknown");
	}

	void TracksTransfersUntilAuthOrTimeout()
	{
		using namespace std::chrono_literals;
		Spire::ZoneTransfers transfers;
		const auto now = Spire::ZoneActivity::Clock::now();
		TEST_ASSERT(!transfers.InTransit(now));
		transfers.Expect("scout", now, 60s);
		transfers.Expect("druid", now + 1s, 60s);
		transfers.Arrived("scout");
		TEST_ASSERT(transfers.InTransit(now + 2s));
		transfers.Expect("druid", now + 5s, 60s);
		TEST_ASSERT(transfers.InTransit(now + 64s));
		TEST_ASSERT(!transfers.InTransit(now + 65s));
		transfers.Expect("scout", now + 66s, 60s);
		transfers.Arrived("scout");
		TEST_ASSERT(!transfers.InTransit(now + 66s));
	}
};
