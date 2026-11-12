#include "tse_helpers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

int main()
{
	std::vector<tse::OhlcvTick> const ticks {tse::Account::loadOhlcvCsv(helpers::dataPath("WTI_OHLCVminute_sept2016.csv"))};
	tse::setLogLevel(tse::LogLevel::none);
	double const startingEquity {100000.0};

	tse::Account account {"StatsResume", tse::StorageRegime::mem, "USD"};
	tse::Market const market {"OHLCV", tse::MdType::ohlcv, "USD"};
	account.createSimulator("Sim", helpers::simulatorConfig());

	tse::Contract const wtiContract {"WTI", 1, tse::Instrument::future, tse::Underlying::commodity, tse::Venue::undefined, 100000, "USD"};
	account.addInputOhlcv("SMA3", 3, tse::Duration::days, helpers::makeSma(3), market, {wtiContract});
	account.addInputOhlcv("SMA10", 10, tse::Duration::days, helpers::makeSma(10), market, {wtiContract});
	account.addPatternCrossover("ToLong", tse::Duration::days, {"SMA3", "SMA10"}, tse::Cmp::ge);
	account.addPatternCrossover("ToShort", tse::Duration::days, {"SMA3", "SMA10"}, tse::Cmp::lt);
	account.addRuleMarket("Entry", tse::RuleType::entry, helpers::entryParams(580.0), "ToLong", wtiContract);
	account.addRuleMarket("Exit", tse::RuleType::exit, helpers::exitParams(), "ToShort", wtiContract);
	account.addRobot("Strat", {"Entry", "Exit"});
	account.setAccountEquity(startingEquity, 0.0);
	account.start("Strat");

	for (tse::OhlcvTick const& tick : ticks) {
		market.pushOhlcv(wtiContract, tick);
	}

	std::filesystem::path const dbPath {std::filesystem::temp_directory_path() / "tse_ex22_2_cpp.sqlite3.db"};
	helpers::cleanup(dbPath.string());

	// A full pass, saved in the complete form. Only the complete form keeps the inference record and
	// the absent scores, and only such a file can be read back into the journal the pass held.
	std::size_t liveBuckets {0};
	std::pair<std::vector<std::int64_t>, std::vector<float>> liveMomentum;
	{
		tse::ExPost const live
			{account.createExPost(tse::Duration::days, -1, 5, helpers::hardwareThreads(), tse::EmptiesMode::skip)};
		liveBuckets = live.bucketCount(0);
		live.saveComplete(dbPath.string());
		liveMomentum = live.featureMomentum(0);
	}

	// The cheap way back in: the journal is read from the file and the features come out of it without
	// a single trade being touched and without anything being computed again. Such a handle holds no
	// series, so saving from it is refused.
	bool same {false};
	bool refused {false};
	{
		tse::ExPost const opened {account.openExPost(dbPath.string())};
		std::pair<std::vector<std::int64_t>, std::vector<float>> const openedMomentum {opened.featureMomentum(0)};
		same = openedMomentum.first == liveMomentum.first
			and openedMomentum.second.size() == liveMomentum.second.size();
		try {
			opened.saveComplete(dbPath.string());
		}
		catch (tse::Error const&) {
			refused = true;
		}
	}

	// The resuming way back in: the series, the ranking ring and the journal are put back from the
	// file and the pass runs again from one window behind the newest stored bucket. Here no new trade
	// has arrived, so the result repeats the stored one; in a daily cycle this is where the new day
	// enters, at the cost of its own buckets alone.
	std::size_t todayBuckets {0};
	{
		tse::ExPost const today {account.rebuildExPostFromFile(dbPath.string(), helpers::hardwareThreads())};
		todayBuckets = today.bucketCount(0);
		today.saveComplete(dbPath.string());
	}

	helpers::cleanup(dbPath.string());

	std::printf
	(
		"buckets: live=%zu resumed=%zu features repeat=%s save on a journal-only handle refused=%s\n",
		liveBuckets,
		todayBuckets,
		same ? "yes" : "no",
		refused ? "yes" : "no"
	);
	return 0;
}
