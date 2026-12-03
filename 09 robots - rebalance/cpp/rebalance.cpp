#include "tse_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

	std::string const symbol {"RBL"};

	std::map<std::string, tse::Contract> declaredContracts;

	inline auto const recordContract = [](std::string const& contractSymbol, tse::Contract contract) -> void
	{
		declaredContracts.insert_or_assign(contractSymbol, std::move(contract));
	};

	inline auto const contractOf = [](std::string const& contractSymbol) -> tse::Contract const&
	{
		return declaredContracts.at(contractSymbol);
	};

	std::int64_t constexpr enterCheckPoint {1000000000LL};
	std::int64_t constexpr rebalanceCheckPoint {2000000000LL};
	std::int64_t constexpr rebalanceCoolDown {1000000000LL};
	std::int64_t constexpr hugeCoolDown {1000000000000000LL};
	std::int64_t constexpr drainOffset {100000000LL};

	double constexpr entryQuantity {4.0};
	double constexpr rebalanceQuantity {2.0};
	tse::Price constexpr entryPrice {100, 0};
	tse::Price constexpr firstRebalancePrice {103, 0};
	tse::Price constexpr secondRebalancePrice {108, 0};
	tse::Price constexpr rebalanceLimitPrice {110, 0};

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

	tse::RuleParams makeRuleParams
	(
		double const quantity,
		tse::Price const limitPrice,
		tse::Side const txnSide,
		tse::Side const posSide
	)
	{
		return tse::RuleParams
		{
			tse::QuantityMode::fixed, quantity,
			tse::PriceType::limit, limitPrice, 0.0, 0.0,
			txnSide, posSide, tse::Tif::day, 10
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

}//!namespace

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	tse::Account account {"RebalanceExample", tse::StorageRegime::mem, "USD"};
	tse::Market const market {"price", tse::MdType::trade, "USD"};
	account.createSimulator("sim", helpers::simulatorConfig(), 64, -1);
	recordContract(symbol, tse::Contract {symbol, 1, tse::Instrument::future, tse::Underlying::commodity, tse::Venue::undefined, 100000, "USD"});
	account.addInputTrade("Px", 2, tse::Duration::nanoseconds, priceProcessor(), market, {contractOf(symbol)});
	// The entry pattern carries a cool down it can never reach, so the position is opened once;
	// the rebalance pattern rearms one second after it fires and can therefore fire again.
	account.addPatternTimestamp("EnterAt", tse::Duration::nanoseconds, {"Px"}, enterCheckPoint, hugeCoolDown);
	account.addPatternTimestamp("RebalanceAt", tse::Duration::nanoseconds, {"Px"}, rebalanceCheckPoint, rebalanceCoolDown);
	account.addRuleMarket
	(
		"RuleEntry", tse::RuleType::entry,
		makeRuleParams(entryQuantity, entryPrice, tse::Side::long_, tse::Side::neutral),
		"EnterAt", contractOf(symbol)
	);
	// Every firing of a rebalance adds two more units on top of the position already held:
	// it is an additive chaining delta, not an instruction to bring the position to two.
	account.addRuleMarket
	(
		"RuleRebalance", tse::RuleType::rebalance,
		makeRuleParams(rebalanceQuantity, rebalanceLimitPrice, tse::Side::long_, tse::Side::long_),
		"RebalanceAt", contractOf(symbol)
	);
	account.addRobot("RebalanceRobot", {"RuleEntry", "RuleRebalance"});
	account.portfolioSubscribe(market, contractOf(symbol));
	account.start("RebalanceRobot");

	pushPrice(market, enterCheckPoint, entryPrice);
	pushPrice(market, enterCheckPoint + drainOffset, entryPrice);

	pushPrice(market, rebalanceCheckPoint, firstRebalancePrice);
	pushPrice(market, rebalanceCheckPoint + drainOffset, firstRebalancePrice);

	pushPrice(market, rebalanceCheckPoint + rebalanceCoolDown, secondRebalancePrice);
	pushPrice(market, rebalanceCheckPoint + rebalanceCoolDown + drainOffset, secondRebalancePrice);

	// Four units at 100, two more at 103, two more at 108: the position grows to eight and the
	// acquisition price is re-averaged over every fill.
	tse::Summary const summary {account.getSummary()};
	tse::PositionState const finalState {account.getPositionState(contractOf(symbol))};
	std::printf
	(
		"rebalance: position=%.0f acquisitionPrice=%.4f trades=%lld\n",
		finalState.realizedQuantity,
		helpers::priceValue(finalState.acquisitionPrice),
		static_cast<long long>(summary.totalNumberOfTrades)
	);
	return 0;
}
