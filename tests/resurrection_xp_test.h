#pragma once

#include "cppunit/cpptest.h"
#include "zone/resurrection_xp.h"

class ResurrectionXPTest : public Test::Suite {
public:
	ResurrectionXPTest()
	{
		TEST_ADD(ResurrectionXPTest::RestoreBeforeDelivery);
		TEST_ADD(ResurrectionXPTest::AcceptanceBeforeRestore);
		TEST_ADD(ResurrectionXPTest::MissingOrStaleOffer);
		TEST_ADD(ResurrectionXPTest::DatabaseFailure);
		TEST_ADD(ResurrectionXPTest::ZeroExperienceAndTravel);
		TEST_ADD(ResurrectionXPTest::GMReserveRequiresExplicitOffer);
		TEST_ADD(ResurrectionXPTest::LegacyAndExtendedRequests);
		TEST_ADD(ResurrectionXPTest::CompletionUsesPersistentIdentity);
		TEST_ADD(ResurrectionXPTest::DeferredLootChecksIdentityAndContents);
		TEST_ADD(ResurrectionXPTest::SummonedSnapshotCannotPayTwice);
	}

private:
	using Status = ResurrectionXP::Status;

	struct Update {
		bool success;
		unsigned rows;
		bool Success() const { return success; }
		unsigned RowsAffected() const { return rows; }
	};

	// One persisted corpse, shared by the support and accepting zones. No live database.
	struct CorpseDB {
		bool available = true;
		bool rezzed = false;
		unsigned exp = 5051;
		unsigned gm_exp = 5051;
		int queries = 0;

		Update ClaimCorpseResurrectionXP(unsigned corpse, unsigned owner, unsigned offered, bool gm = false)
		{
			++queries;
			if (!available) {
				return {false, 0};
			}
			auto &balance = gm ? gm_exp : exp;
			if (corpse != 30 || owner != 77 || rezzed != gm || balance != offered || (gm && !balance)) {
				return {true, 0};
			}
			balance = 0;
			rezzed = true;
			return {true, 1};
		}
	};

	void RestoreBeforeDelivery()
	{
		CorpseDB db;
		const int in_flight = db.exp;
		TEST_ASSERT(db.ClaimCorpseResurrectionXP(30, 77, in_flight).RowsAffected() == 1);
		const auto delayed = ResurrectionXP::Claim(db, 30, 77, in_flight, 100, false, false);
		TEST_ASSERT(delayed.status == Status::Unavailable);
		TEST_ASSERT(delayed.experience == 0);
		TEST_ASSERT(db.gm_exp == 5051);
		TEST_ASSERT(db.queries == 2);
	}

	void AcceptanceBeforeRestore()
	{
		CorpseDB db;
		const auto accepted = ResurrectionXP::Claim(db, 30, 77, 5051, 96, false, false);
		TEST_ASSERT(accepted.status == Status::Claimed);
		TEST_ASSERT(accepted.experience == 4800);
		TEST_ASSERT(db.ClaimCorpseResurrectionXP(30, 77, 5051).RowsAffected() == 0);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, false, false).experience == 0);
	}

	void MissingOrStaleOffer()
	{
		CorpseDB db;
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, -1, 100, false, false).status == Status::Skipped);
		TEST_ASSERT(ResurrectionXP::Claim(db, 0, 77, 5051, 100, false, false).status == Status::Skipped);
		TEST_ASSERT(db.queries == 0);
		TEST_ASSERT(ResurrectionXP::Claim(db, 31, 77, 5051, 100, false, false).status == Status::Unavailable);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 78, 5051, 100, false, false).status == Status::Unavailable);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5000, 100, false, false).status == Status::Unavailable);
		TEST_ASSERT(db.exp == 5051 && !db.rezzed);
		db.exp = 0; // The timer expired while the offer was in flight.
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, false, false).experience == 0);
	}

	void DatabaseFailure()
	{
		CorpseDB db;
		db.available = false;
		const auto failed = ResurrectionXP::Claim(db, 30, 77, 5051, 100, false, false);
		TEST_ASSERT(failed.status == Status::Error && failed.experience == 0);
		TEST_ASSERT(!db.rezzed && db.exp == 5051);
		db.available = true;
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, false, false).experience == 5051);
	}

	void ZeroExperienceAndTravel()
	{
		CorpseDB db;
		const auto travel = ResurrectionXP::Claim(db, 30, 77, 5051, 0, false, true);
		TEST_ASSERT(travel.status == Status::Skipped && travel.experience == 0);
		TEST_ASSERT(db.queries == 0 && db.exp == 5051);
		db.exp = 0;
		const auto accepted = ResurrectionXP::Claim(db, 30, 77, 0, 100, false, false);
		TEST_ASSERT(accepted.status == Status::Claimed && accepted.experience == 0);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 0, 100, false, false).experience == 0);
	}

	void GMReserveRequiresExplicitOffer()
	{
		CorpseDB db;
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, true, false).experience == 0);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, false, false).experience == 5051);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, false, false).experience == 0);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, true, false).experience == 5051);
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, 5051, 100, true, false).experience == 0);
		TEST_ASSERT(db.gm_exp == 0);
	}

	void LegacyAndExtendedRequests()
	{
		const std::uint8_t packet[] = {0, 0, ResurrectionXP::GMReserve, 0};
		TEST_ASSERT(!ResurrectionXP::HasGMReserve(packet, 1, 2));
		TEST_ASSERT(!ResurrectionXP::HasGMReserve(packet, 2, 2));
		TEST_ASSERT(ResurrectionXP::HasGMReserve(packet, 3, 2));
		TEST_ASSERT(!ResurrectionXP::HasGMReserve(packet, 4, 2));
		TEST_ASSERT(!ResurrectionXP::HasGMReserve(packet, 4, 3));
	}

	void CompletionUsesPersistentIdentity()
	{
		struct Corpse {
			unsigned id;
			const char *name = "Vale's corpse12";
			bool depopping = false;
			bool IsPlayerCorpse() const { return true; }
			bool IsDepopping() const { return depopping; }
		};
		struct Zone {
			Corpse corpse;
			Corpse *GetCorpseByDBID(unsigned id) { return id == corpse.id ? &corpse : nullptr; }
		};
		Zone first{{30}}, second{{31}};
		TEST_ASSERT(ResurrectionXP::FindCorpse(first, 30) == &first.corpse);
		TEST_ASSERT(!ResurrectionXP::FindCorpse(second, 30));
		first.corpse.depopping = true;
		TEST_ASSERT(!ResurrectionXP::FindCorpse(first, 30));
		first.corpse = Corpse{0};
		TEST_ASSERT(!ResurrectionXP::FindCorpse(first, 0));
	}

	void DeferredLootChecksIdentityAndContents()
	{
		struct Corpse {
			bool empty = true;
			bool looting = false;
			bool depopping = false;
			bool IsPlayerCorpse() const { return true; }
			bool IsDepopping() const { return depopping; }
			unsigned GetCorpseDBID() const { return 30; }
			unsigned GetCharID() const { return 77; }
			bool IsEmpty() const { return empty; }
			bool IsBeingLooted() const { return looting; }
		} corpse;
		using ResurrectionXP::CanDeleteAfterLoot;
		TEST_ASSERT(CanDeleteAfterLoot(&corpse, 30, 77));
		TEST_ASSERT(!CanDeleteAfterLoot(&corpse, 31, 77));
		TEST_ASSERT(!CanDeleteAfterLoot(&corpse, 30, 78));
		TEST_ASSERT(!CanDeleteAfterLoot<Corpse>(nullptr, 30, 77));
		corpse.empty = false;
		TEST_ASSERT(!CanDeleteAfterLoot(&corpse, 30, 77));
		corpse.empty = true;
		corpse.looting = true;
		TEST_ASSERT(!CanDeleteAfterLoot(&corpse, 30, 77));
		corpse.looting = false;
		corpse.depopping = true;
		TEST_ASSERT(!CanDeleteAfterLoot(&corpse, 30, 77));
	}

	void SummonedSnapshotCannotPayTwice()
	{
		CorpseDB db;
		const auto snapshot = db.exp;
		TEST_ASSERT(db.ClaimCorpseResurrectionXP(30, 77, snapshot).RowsAffected() == 1);
		const auto mass = ResurrectionXP::Claim(db, 30, 77, snapshot, 100, false, false);
		TEST_ASSERT(mass.status == Status::Unavailable && mass.experience == 0);
		db = CorpseDB{};
		db.exp = 3000000000U;
		TEST_ASSERT(ResurrectionXP::Claim(db, 30, 77, db.exp, 100, false, false).experience == 3000000000U);
	}
};
