#include "tse_helpers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

	std::string const symbol {"RUL"};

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
		firstCheckPoint {1000000000LL},
		checkPointStep {1000000000LL},
		drainOffset {100000000LL},
		hugeCoolDown {1000000000000000LL};

	struct Step final {
		char const*   verb;
		char const*   ruleLabel;
		char const*   patternLabel;
		tse::RuleType ruleType;
		double        quantity;
		tse::Side     txnSide;
		tse::Side     posSide;
		tse::Price    price;
	};

	// The four verbs partition every move a position can make, and each of them claims exactly one
	// of those moves: an entry opens from flat, a rebalance moves the position without leaving the
	// side it is on, a flip crosses to the other side, and an exit closes it to exactly zero. The
	// quantity is bound accordingly: a flip must strictly exceed the open position, or there would
	// be nothing left on the other side, and an exit must equal it exactly, or it would not be an
	// exit. A rule also names the side it expects the position to be on, so the rules of the old
	// side stop matching the moment a flip succeeds - which is why the chain below names a
	// rebalance and a flip for each of the two sides, and the whole position ends at zero.
	std::array<Step, 6> constexpr steps
	{{
		{"entry",     "RuleEntry",          "EnterAt",          tse::RuleType::entry,      4.0, tse::Side::long_,  tse::Side::neutral, tse::Price {100, 0}},
		{"rebalance", "RuleRebalanceLong",  "RebalanceLongAt",  tse::RuleType::rebalance,  2.0, tse::Side::long_,  tse::Side::long_,   tse::Price {103, 0}},
		{"flip",      "RuleFlipToShort",    "FlipToShortAt",    tse::RuleType::flip,      10.0, tse::Side::short_, tse::Side::long_,   tse::Price {108, 0}},
		{"rebalance", "RuleRebalanceShort", "RebalanceShortAt", tse::RuleType::rebalance,  2.0, tse::Side::short_, tse::Side::short_,  tse::Price {111, 0}},
		{"flip",      "RuleFlipToLong",     "FlipToLongAt",     tse::RuleType::flip,      10.0, tse::Side::long_,  tse::Side::short_,  tse::Price {106, 0}},
		{"exit",      "RuleExit",           "ExitAt",           tse::RuleType::exit,       4.0, tse::Side::short_, tse::Side::long_,   tse::Price {110, 0}}
	}};

	inline auto const priceProcessor = []
	(
		tse::Storage const& storage,
		TseContractHandle,
		tse::TradeTick const& tick
	) -> bool
	{
		storage.push(helpers::priceValue(tick.price));
		return true;
	};

	// Every rule takes its price at the market, so the only things that tell the six apart are the
	// verb, the quantity and the two sides.
	inline auto const makeRuleParams = [](Step const& step) -> tse::RuleParams
	{
		return tse::RuleParams
		{
			tse::QuantityMode::fixed, step.quantity,
			tse::PriceType::market, tse::Price {0, 0}, 0.0, 0.0,
			step.txnSide, step.posSide, tse::Tif::day, 10
		};
	};

	inline auto const checkPointOf = [](std::size_t const index) -> std::int64_t
	{
		return firstCheckPoint + static_cast<std::int64_t>(index) * checkPointStep;
	};

	// Each step gets a pattern of its own, armed one second after the previous one and carrying a
	// cool down it can never reach, so the six fire once each and in the order they are written.
	inline auto const declareChain = [](tse::Account& account) -> void
	{
		std::size_t const stepCount {steps.size()};
		for (std::size_t index {0}; index < stepCount; ++index) {
			Step const& step {steps[index]};
			account.addPatternTimestamp(step.patternLabel, tse::Duration::nanoseconds, {"Px"}, checkPointOf(index), hugeCoolDown);
			account.addRuleMarket(step.ruleLabel, step.ruleType, makeRuleParams(step), step.patternLabel, contractOf(symbol));
		}
	};

	inline auto const ruleLabels = []() -> std::vector<std::string>
	{
		std::size_t const stepCount {steps.size()};
		std::vector<std::string> labels;
		labels.reserve(stepCount);
		for (std::size_t index {0}; index < stepCount; ++index) {
			labels.emplace_back(steps[index].ruleLabel);
		}
		return labels;
	};

	inline auto const positionText = [](tse::PositionState const& state) -> std::string
	{
		if (state.realizedQuantity == 0.0) {
			return std::string {"0"};
		}
		char text[32];
		std::snprintf
		(
			text, sizeof text, "%c%.0f @%.4f",
			state.realizedSide == tse::Side::short_ ? '-' : '+',
			state.realizedQuantity,
			helpers::priceValue(state.acquisitionPrice)
		);
		return std::string {text};
	};

	inline auto const pushPrice = []
	(
		tse::Market const& market,
		std::int64_t const tsNanoseconds,
		tse::Price const price
	) -> void
	{
		market.pushTrade(contractOf(symbol), tse::TradeTick {tsNanoseconds, price, 1.0, tse::Side::trade});
	};

	// A step is two ticks: the one that reaches the check point and fires the pattern, and the one
	// that follows and lets the simulator fill what the rule sent.
	inline auto const runStep = []
	(
		tse::Account const& account,
		tse::Market const& market,
		std::size_t const index
	) -> void
	{
		Step const& step {steps[index]};
		std::int64_t const checkPoint {checkPointOf(index)};
		pushPrice(market, checkPoint, step.price);
		pushPrice(market, checkPoint + drainOffset, step.price);
		tse::PositionState const state {account.getPositionState(contractOf(symbol))};
		std::printf
		(
			"basic rules: %-9s sent=%-2.0f position=%s\n",
			step.verb, step.quantity, positionText(state).c_str()
		);
	};

}//!namespace

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	tse::Account account {"BasicRulesExample", tse::StorageRegime::mem, "USD"};
	tse::Market const market {"price", tse::MdType::trade, "USD"};
	account.createSimulator("sim", helpers::simulatorConfig(), 64, -1);
	recordContract(symbol, tse::Contract {symbol, 1, tse::Instrument::future, tse::Underlying::commodity, tse::Venue::undefined, 100000, "USD"});
	account.addInputTrade("Px", 2, tse::Duration::nanoseconds, priceProcessor, market, {contractOf(symbol)});
	declareChain(account);
	account.addRobot("BasicRulesRobot", ruleLabels());
	account.portfolioSubscribe(market, contractOf(symbol));
	account.start("BasicRulesRobot");

	std::size_t const stepCount {steps.size()};
	for (std::size_t index {0}; index < stepCount; ++index) {
		runStep(account, market, index);
	}

	// A flip crosses zero, so the engine splits it into the half that closes the old position and
	// the half that opens the new one: six firings leave eight retained trades behind.
	tse::Summary const summary {account.getSummary()};
	std::printf
	(
		"basic rules: trades=%lld netProfit=%.4f\n",
		static_cast<long long>(summary.totalNumberOfTrades),
		summary.totalNetProfit
	);
	return 0;
}
