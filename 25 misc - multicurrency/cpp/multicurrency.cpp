#include "tse_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

	std::string const symbol {"EURSTK"};

	std::map<std::string, tse::Contract> declaredContracts;

	inline auto const recordContract = [](std::string const& contractSymbol, tse::Contract contract) -> void
	{
		declaredContracts.insert_or_assign(contractSymbol, std::move(contract));
	};

	inline auto const contractOf = [](std::string const& contractSymbol) -> tse::Contract const&
	{
		return declaredContracts.at(contractSymbol);
	};


	std::int64_t constexpr
		enterCheckPoint {1000000000LL},
		exitCheckPoint {3000000000LL},
		hugeCoolDown {1000000000000000LL},
		drainOffset {100000000LL};

	double constexpr entryQuantity {10.0};
	tse::Price constexpr
		entryPrice {100, 0},
		exitPrice {110, 0};

	tse::TradeInputProcessor priceProcessor()
	{
		return []
		(
			tse::Storage const& storage,
			TseContractHandle,
			tse::TradeTick const& tick
		) -> bool
		{
			storage.push(helpers::priceValue(tick.price));
			return true;
		};
	}

	void pushPrice
	(
		tse::Market const& market,
		std::int64_t const tsNanoseconds,
		tse::Price const price
	)
	{
		market.pushTrade(contractOf(symbol), tse::TradeTick {tsNanoseconds, price, 1.0, tse::Side::trade});
	}

	tse::Market buildStrategy
	(
		tse::Account& account,
		double const quantity
	)
	{
		tse::Market market {"price", tse::MdType::trade, "EUR"};
		account.createSimulator("sim", helpers::simulatorConfig(), 64, -1);
		recordContract(symbol, tse::Contract {symbol, 1, tse::Instrument::equity, tse::Underlying::undefined, tse::Venue::undefined, 100000, "EUR"});
		account.addInputTrade("Px", 2, tse::Duration::nanoseconds, priceProcessor(), market, {contractOf(symbol)});
		// Two fixed moments in time carry the whole example: the first opens the position, the second closes it, giving one clean round trip.
		account.addPatternTimestamp("EnterAt", tse::Duration::nanoseconds, {"Px"}, enterCheckPoint, hugeCoolDown);
		account.addPatternTimestamp("ExitAt", tse::Duration::nanoseconds, {"Px"}, exitCheckPoint, hugeCoolDown);
		account.addRuleMarket("Enter", tse::RuleType::entry, helpers::entryParams(quantity), "EnterAt", contractOf(symbol));
		account.addRuleMarket("Exit", tse::RuleType::exit, helpers::exitParams(), "ExitAt", contractOf(symbol));
		account.addRobot("EurRobot", {"Enter", "Exit"});
		account.portfolioSubscribe(market, contractOf(symbol));
		account.start("EurRobot");
		return market;
	}

	double runEurBacktest()
	{
		// The euro account below shows a reporting currency other than the dollar: amounts of another currency are brought to it by the library's exchange rate table, which prefers the rate you set yourself, falls back to a rate read off a currency market, and uses one for one with a single line in the log when neither was given.
		// The account is denominated in euro, named by its three-letter code, so every price, cash figure and profit below is read in euro.
		tse::Account account {"MulticurrencyEur", tse::StorageRegime::mem, "EUR", -1};
		tse::Market const market {buildStrategy(account, entryQuantity)};

		// The repeat push a fraction of a second later gives the simulator its chance to fill the order the first one triggered.
		pushPrice(market, enterCheckPoint, entryPrice);
		pushPrice(market, enterCheckPoint + drainOffset, entryPrice);

		pushPrice(market, exitCheckPoint, exitPrice);
		pushPrice(market, exitCheckPoint + drainOffset, exitPrice);

		return account.getSummary().totalNetProfit;
	}

	std::vector<tse::GridResult> runEurGrid()
	{
		std::vector<double> const params {2.0, 5.0};
		return tse::runGrid
		(
			"EurGrid",
			tse::StorageRegime::mem,
			params,
			[](tse::Account& account, double paramValue)
			{
				tse::Market const market {buildStrategy(account, paramValue)};
				pushPrice(market, enterCheckPoint, entryPrice);
				pushPrice(market, enterCheckPoint + drainOffset, entryPrice);
				pushPrice(market, exitCheckPoint, exitPrice);
				pushPrice(market, exitCheckPoint + drainOffset, exitPrice);
			},
			"EUR"
		);
	}

}//!namespace

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	double const netProfit {runEurBacktest()};
	std::vector<tse::GridResult> const results {runEurGrid()};

	std::printf
	(
		"multicurrency: eurNetProfit=%.2f gridNetProfit[%.0f]=%.2f gridNetProfit[%.0f]=%.2f\n",
		netProfit,
		results[0].paramValue, results[0].summary.totalNetProfit,
		results[1].paramValue, results[1].summary.totalNetProfit
	);
	return 0;
}
