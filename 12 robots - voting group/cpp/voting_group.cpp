#include "tse_helpers.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

	std::vector<std::string> const contractSymbols {"WTI_VOTER_1", "WTI_VOTER_2", "WTI_VOTER_3", "WTI_GROUP"};
	std::string const& groupContract {contractSymbols.back()};

	std::map<std::string, tse::Contract> declaredContracts;

	inline auto const recordContract = [](std::string const& contractSymbol, tse::Contract contract) -> void
	{
		declaredContracts.insert_or_assign(contractSymbol, std::move(contract));
	};

	inline auto const contractOf = [](std::string const& contractSymbol) -> tse::Contract const&
	{
		return declaredContracts.at(contractSymbol);
	};

	tse::RuleParams closeParams(double quantity)
	{
		return tse::RuleParams
		{
			tse::QuantityMode::fixed, quantity,
			tse::PriceType::market, 0.0, 0.0, 0.0,
			tse::Side::short_, tse::Side::long_, tse::Tif::day, 10
		};
	}

	tse::FormulaProcessor coinFlip
	(
		std::mt19937& generator,
		std::uniform_real_distribution<double>& draw,
		double chance
	)
	{
		return [&generator, &draw, chance](std::string const&, std::int64_t, double, tse::SignalOrder&) -> bool
		{
			return draw(generator) < chance;
		};
	}

	tse::Retained toRetained(tse::Trade const& trade)
	{
		tse::Retained retained {};
		retained.tsNanoseconds = trade.tsExecutionNanoseconds;
		retained.symbol = trade.symbol;
		retained.contract = nullptr;
		retained.clientOrderId = trade.clientOrderId;
		retained.brokerOrderId = trade.brokerOrderId;
		retained.ruleLabel = trade.ruleLabel;
		retained.robotLabel = trade.robotLabel;
		retained.tsMktEventNanoseconds = trade.tsMktEventNanoseconds;
		retained.tsExecutionNanoseconds = trade.tsExecutionNanoseconds;
		retained.price = trade.price;
		retained.quantity = trade.quantity;
		retained.fee = trade.fee;
		retained.bookedPL = trade.bookedPL;
		retained.txnSide = trade.txnSide;
		retained.posSide = trade.posSide;
		retained.bookMode = trade.bookMode;
		retained.execution = trade.execution;
		retained.priceType = tse::PriceType::market;
		retained.quantityType = tse::QuantityMode::fixed;
		retained.tif = tse::Tif::day;
		retained.priorityType = tse::Priority::non_replaceable;
		return retained;
	}

	void forwardGroupFills
	(
		tse::Account const& account,
		tse::Market const& executed,
		std::string const& voterLabel,
		std::size_t& seenTrades
	)
	{
		std::vector<tse::Trade> const trades {account.getTrades(0, 0, std::string {})};
		for (std::size_t i {seenTrades}; i != trades.size(); ++i) {
			if (trades[i].robotLabel == voterLabel) { continue; }
			executed.pushExecuted(contractOf(groupContract), toRetained(trades[i]));
		}
		seenTrades = trades.size();
	}

}

int main()
{
	std::vector<tse::OhlcvTick> const ticks
		{tse::Account::loadOhlcvCsv(helpers::dataPath("WTI_OHLCVminute_sept2016.csv"))};
	tse::setLogLevel(tse::LogLevel::none);

	std::mt19937 generator {42u};
	std::uniform_real_distribution<double> draw {0.0, 1.0};

	double const
		traderQuantity {10.0},
		voterQuantity {30.0},
		voteChance {0.0001};
	std::string const voterLabel {"Voting robot"};
	std::vector<std::string> const traderLabels {"Trader one", "Trader two", "Trader three"};

	tse::Account account {"VotingGroup", tse::StorageRegime::mem, "USD"};
	tse::Market const
		prices {"WTI prices", tse::MdType::ohlcv, "USD"},
		executed {"Group fills", tse::MdType::executed, "USD"};
	tse::Execution const execution {account.createSimulator("Sim", helpers::simulatorConfig())};
	for (std::string const& symbol : contractSymbols) {
		recordContract(symbol, tse::Contract {symbol, 1, tse::Instrument::future, tse::Underlying::commodity, tse::Venue::undefined, 100000, "USD"});
	}
	tse::InputProcessor const priceHeartbeat
	{
		[](tse::Storage const& storage, TseContractHandle, tse::OhlcvTick const& tick) -> bool
		{
			storage.push(tick.tsNanoseconds, tick.close);
			return true;
		}
	};

	// Every trader ignores the price and votes by a coin flip: the price feed is only the
	// heartbeat that makes all three of them decide once per bar.
	for (std::size_t i {0u}; i != traderLabels.size(); ++i) {
		std::string const
			&trader {traderLabels[i]},
			&contract {contractSymbols[i]};
		std::string const
			priceInput {trader + " price"},
			longPattern {trader + " goes long"},
			flatPattern {trader + " goes flat"},
			enterRule {trader + " enter"},
			exitRule {trader + " exit"};
		account.addInputOhlcv(priceInput, 1, tse::Duration::minutes, priceHeartbeat, prices, {contractOf(contract)});
		account.addPatternFormula(longPattern, tse::Duration::minutes, {priceInput}, coinFlip(generator, draw, voteChance));
		account.addPatternFormula(flatPattern, tse::Duration::minutes, {priceInput}, coinFlip(generator, draw, voteChance));
		account.addRuleMarket(enterRule, tse::RuleType::entry, helpers::entryParams(traderQuantity), longPattern, contractOf(contract));
		account.addRuleMarket(exitRule, tse::RuleType::exit, closeParams(traderQuantity), flatPattern, contractOf(contract));
		account.addRobot(trader, {enterRule, exitRule});
	}

	// The group is assembled right here: the three traders' fills are replayed into an
	// executed-trade adapter, the fourth robot's input over that channel keeps their signed
	// sum - a long fill adds, a short fill subtracts - and the two thresholds over that net
	// put the fourth robot long while the group is net long and flat when the net is back to zero.
	double groupNet {0.0};
	account.addInputExecuted
	(
		"Group net", 1, tse::Duration::minutes,
		[&groupNet](tse::Storage const& storage, TseContractHandle, tse::Retained const& trade) -> bool
		{
			if (trade.txnSide == tse::Side::long_) {
				groupNet += trade.quantity;
			} else {
				groupNet -= trade.quantity;
			}
			storage.push(trade.tsNanoseconds, groupNet);
			return true;
		},
		executed, {contractOf(groupContract)}
	);
	account.addPatternThreshold("Group is long", tse::Duration::minutes, {"Group net"}, tse::Cmp::gt, 0.0);
	account.addPatternThreshold("Group is flat", tse::Duration::minutes, {"Group net"}, tse::Cmp::le, 0.0);
	account.addRuleMarket("Voter enter", tse::RuleType::entry, helpers::entryParams(voterQuantity), "Group is long", contractOf(groupContract));
	account.addRuleMarket("Voter exit", tse::RuleType::exit, closeParams(voterQuantity), "Group is flat", contractOf(groupContract));
	account.addRobot(voterLabel, {"Voter enter", "Voter exit"});
	account.portfolioSubscribe(prices, contractOf(groupContract));

	for (std::string const& trader : traderLabels) {
		account.start(trader);
	}
	account.start(voterLabel);

	std::size_t seenTrades {0};
	for (tse::OhlcvTick const& tick : ticks) {
		for (std::string const& symbol : contractSymbols) {
			prices.pushOhlcv(contractOf(symbol), tick);
		}
		if (static_cast<std::size_t>(execution.getCount()) != seenTrades) {
			forwardGroupFills(account, executed, voterLabel, seenTrades);
		}
	}

	tse::Summary const
		first {account.getRobotSummary(traderLabels[0])},
		second {account.getRobotSummary(traderLabels[1])},
		third {account.getRobotSummary(traderLabels[2])},
		voter {account.getRobotSummary(voterLabel)};

	std::printf
	(
		"voting group: trader trades=%lld/%lld/%lld voter trades=%lld voter netProfit=%.4f\n",
		static_cast<long long>(first.totalNumberOfTrades),
		static_cast<long long>(second.totalNumberOfTrades),
		static_cast<long long>(third.totalNumberOfTrades),
		static_cast<long long>(voter.totalNumberOfTrades),
		voter.totalNetProfit
	);
	return 0;
}
