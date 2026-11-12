#include "tse_helpers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

int main()
{
	std::vector<tse::OhlcvTick> const rows {helpers::loadAapl()};

	tse::Account account {"AAPL", tse::StorageRegime::mem, "USD"};
	tse::setLogLevel(tse::LogLevel::none);
	tse::Market const market {"MD", tse::MdType::ohlcv, "USD"};
	account.createSimulator("Sim", helpers::simulatorConfig());
	tse::Contract const aaplContract {"AAPL", 1, tse::Instrument::equity, tse::Underlying::undefined, tse::Venue::undefined, 100000, "USD"};

	// Example 02 wrote its indicator by hand, which is what you do when the indicator is yours.
	// This is the other case: the moving average is one the library ships, so the input is
	// declared rather than written — which processor, which field of the bar, which window.
	int const
		fast {12},
		slow {26};
	account.addInputOhlcvBuiltIn
	(
		"FastSma", slow, tse::Duration::days,
		tse::InputType::sma, tse::TickField::ohlcvClose, static_cast<std::size_t>(fast), 0.0,
		market, {aaplContract}, -1
	);
	account.addInputOhlcvBuiltIn
	(
		"SlowSma", slow, tse::Duration::days,
		tse::InputType::sma, tse::TickField::ohlcvClose, static_cast<std::size_t>(slow), 0.0,
		market, {aaplContract}, -1
	);

	// The smoothing coefficient above is passed as zero because the simple moving average does not
	// read it; the exponential one would, and it is the only processor of the nine that does.

	// Buy 100 shares on the bar where the fast average crosses above the slow one, and sell the
	// whole position where it crosses back below.
	account.addPatternCrossover("ToLong", tse::Duration::days, {"FastSma", "SlowSma"}, tse::Cmp::ge);
	account.addPatternCrossover("ToShort", tse::Duration::days, {"FastSma", "SlowSma"}, tse::Cmp::lt);
	account.addRuleMarket("Entry", tse::RuleType::entry, helpers::entryParams(100.0), "ToLong", aaplContract);
	account.addRuleMarket("Exit", tse::RuleType::exit, helpers::exitParams(), "ToShort", aaplContract);
	account.addRobot("Strat", {"Entry", "Exit"});
	account.start("Strat");

	for (tse::OhlcvTick const& tick : rows) {
		market.pushOhlcv(aaplContract, tick);
	}

	tse::Summary const summary {account.getSummary()};

	// Nothing was registered under a key, and the robot is savable all the same: a built-in
	// processor is described by four values the recipe carries, so the library rebuilds it on load.
	std::filesystem::path const recipePath
		{std::filesystem::temp_directory_path() / "tse_example_built_in_inputs.db"};
	account.save("Strat", recipePath.string());

	std::error_code ec {};
	bool const saved {std::filesystem::exists(recipePath, ec)};
	std::filesystem::remove(recipePath, ec);

	std::printf
	(
		"netProfit=%.4f trades=%lld savedWithoutAKey=%s\n",
		summary.totalNetProfit,
		static_cast<long long>(summary.totalNumberOfTrades),
		saved ? "yes" : "no"
	);
	return 0;
}
