#include "tse_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace {

	std::uint64_t messageCounter {0};

	struct MmState final {
		std::size_t orderCount;
		bool unloading;
	};

	// Quoting against only every second client order is the naive defence against adverse selection:
	// the maker refuses to keep accumulating against a flow that may be informed.
	bool isEverySecondClientOrder(MmState const& state)
	{
		return state.orderCount % 2u == 0u;
	}

	tse::BookMessage newOrder
	(
		std::int64_t tsNanoseconds,
		tse::Side side,
		tse::Price price,
		double quantity
	)
	{
		tse::BookMessage message;
		message.kind = tse::BookMessageKind::new_;
		message.tsNanoseconds = tsNanoseconds;
		message.messageId = ++messageCounter;
		message.orderId = message.messageId;
		message.prevId = 0;
		message.price = price;
		message.quantity = quantity;
		message.txnSide = side;
		return message;
	}

	tse::TradeTick tradeTick
	(
		std::int64_t tsNanoseconds,
		tse::Price price
	)
	{
		return tse::TradeTick {tsNanoseconds, price, 1.0, tse::Side::trade};
	}

	// A rule leaves undefined whatever it wants the signal to bring. All eight rules here leave the quantity
	// undefined, because the size of a quote is the size of the client order that provoked it. Six of them
	// name their side and their price form at build time; the two top-up rules leave those undefined too, and
	// their formulas decide them per fire.
	tse::RuleParams signalParams
	(
		tse::PriceType priceType,
		tse::Side txnSide,
		tse::Side posSide
	)
	{
		return tse::RuleParams
		{
			tse::QuantityMode::undefined, 0.0,
			priceType, tse::Price {0, 0}, 0.0, 0.0,
			txnSide, posSide, tse::Tif::day, 10
		};
	}

}

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	tse::Price const orderPrice {100, 0};
	double const
		orderQuantity {5.0},
		upperThreshold {15.0},
		lowerThreshold {0.0};

	tse::Account account {"MarketMakerExample", tse::StorageRegime::mem, "USD"};
	tse::Market const bookMkt {"MM client orders", tse::MdType::book, "USD"};
	tse::Market const priceMkt {"MM prices", tse::MdType::trade, "USD"};
	tse::Execution const exec {account.createSimulator("sim", helpers::simulatorConfig(), 64, -1)};
	tse::Contract const mmtestContract {"MMTEST", 1, tse::Instrument::equity, tse::Underlying::equity, tse::Venue::undefined, 50000, "USD"};

	MmState state {0u, false};

	account.addInputBook
	(
		"ClientSells", 4, tse::Duration::nanoseconds,
		[&state](tse::Storage const& storage, TseContractHandle, tse::BookMessage const& message) -> bool
		{
			if (message.kind != tse::BookMessageKind::new_) { return false; }
			if (message.txnSide != tse::Side::short_) { return false; }
			++state.orderCount;
			storage.push(message.quantity);
			return true;
		},
		bookMkt, {mmtestContract}
	);
	account.addInputBook
	(
		"ClientBuys", 4, tse::Duration::nanoseconds,
		[&state](tse::Storage const& storage, TseContractHandle, tse::BookMessage const& message) -> bool
		{
			if (message.kind != tse::BookMessageKind::new_) { return false; }
			if (message.txnSide != tse::Side::long_) { return false; }
			++state.orderCount;
			storage.push(message.quantity);
			return true;
		},
		bookMkt, {mmtestContract}
	);

	// Inventory management: the maker accumulates up to the upper band and then unwinds
	// all the way back to flat before it quotes that side again.
	std::function<void()> const refreshMode
	{
		[&state, &account, &mmtestContract, upperThreshold, lowerThreshold]() -> void
		{
			double const quantity {account.getPositionState(mmtestContract).combinedQuantity};
			if (not state.unloading and quantity >= upperThreshold) { state.unloading = true; }
			if (state.unloading and quantity <= lowerThreshold) { state.unloading = false; }
		}
	};

	account.addPatternFormula
	(
		"MmOpenLong", tse::Duration::nanoseconds, {"ClientSells"},
		[&state, &account, &refreshMode, &mmtestContract](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (state.unloading) { return false; }
			if (not isEverySecondClientOrder(state)) { return false; }
			if (account.getPositionState(mmtestContract).realizedSide == tse::Side::short_) { return false; }
			// The size of the quote is the size of the client order it absorbs, and that is the one field
			// this rule left to the signal.
			order.quantity = value;
			return true;
		}
	);
	account.addPatternFormula
	(
		"MmCloseShort", tse::Duration::nanoseconds, {"ClientSells"},
		[&state, &account, &refreshMode, &mmtestContract, orderQuantity](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (not state.unloading) { return false; }
			tse::PositionState const position {account.getPositionState(mmtestContract)};
			if (position.combinedQuantity > orderQuantity) { return false; }
			if (position.realizedSide != tse::Side::short_) { return false; }
			order.quantity = value;
			return true;
		}
	);
	account.addPatternFormula
	(
		"MmOpenShort", tse::Duration::nanoseconds, {"ClientBuys"},
		[&state, &account, &refreshMode, &mmtestContract](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (state.unloading) { return false; }
			if (not isEverySecondClientOrder(state)) { return false; }
			if (account.getPositionState(mmtestContract).realizedSide == tse::Side::long_) { return false; }
			order.quantity = value;
			return true;
		}
	);
	account.addPatternFormula
	(
		"MmCloseLong", tse::Duration::nanoseconds, {"ClientBuys"},
		[&state, &account, &refreshMode, &mmtestContract, orderQuantity](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (not state.unloading) { return false; }
			tse::PositionState const position {account.getPositionState(mmtestContract)};
			if (position.combinedQuantity > orderQuantity) { return false; }
			if (position.realizedSide != tse::Side::long_) { return false; }
			order.quantity = value;
			return true;
		}
	);
	account.addPatternFormula
	(
		"MmTopUpLong", tse::Duration::nanoseconds, {"ClientSells"},
		[&state, &account, &refreshMode, &mmtestContract, upperThreshold, orderPrice](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (state.unloading) { return false; }
			tse::PositionState const position {account.getPositionState(mmtestContract)};
			if (position.realizedSide != tse::Side::long_) { return false; }
			if (position.combinedQuantity >= upperThreshold) { return false; }
			order.quantity = value;
			order.price = orderPrice;
			order.txnSide = position.realizedSide;
			return true;
		}
	);
	account.addPatternFormula
	(
		"MmTopUpShort", tse::Duration::nanoseconds, {"ClientBuys"},
		[&state, &account, &refreshMode, &mmtestContract, upperThreshold, orderPrice](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (state.unloading) { return false; }
			tse::PositionState const position {account.getPositionState(mmtestContract)};
			if (position.realizedSide != tse::Side::short_) { return false; }
			if (position.combinedQuantity >= upperThreshold) { return false; }
			order.quantity = value;
			order.price = orderPrice;
			order.txnSide = position.realizedSide;
			return true;
		}
	);
	account.addPatternFormula
	(
		"MmReduceLong", tse::Duration::nanoseconds, {"ClientBuys"},
		[&state, &account, &refreshMode, &mmtestContract, orderQuantity](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (not state.unloading) { return false; }
			tse::PositionState const position {account.getPositionState(mmtestContract)};
			if (position.combinedQuantity <= orderQuantity) { return false; }
			if (position.realizedSide != tse::Side::long_) { return false; }
			order.quantity = value;
			return true;
		}
	);
	account.addPatternFormula
	(
		"MmReduceShort", tse::Duration::nanoseconds, {"ClientSells"},
		[&state, &account, &refreshMode, &mmtestContract, orderQuantity](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			refreshMode();
			if (not state.unloading) { return false; }
			tse::PositionState const position {account.getPositionState(mmtestContract)};
			if (position.combinedQuantity <= orderQuantity) { return false; }
			if (position.realizedSide != tse::Side::short_) { return false; }
			order.quantity = value;
			return true;
		}
	);

	// A position changes in exactly four ways, and the type of a rule is the choice of one of them: an entry
	// starts from a flat book, an exit ends at one and has to close the whole position, a flip crosses the
	// side, and a rebalance is every change that keeps the side. That is why growing an inventory and
	// shrinking it short of flat are the same verb here: the two top-up rules and the two reduce rules are all
	// rebalances, and only the last lot of a side leaves through an exit.
	account.addRuleMarket("MmBuyOpen", tse::RuleType::entry, signalParams(tse::PriceType::market, tse::Side::long_, tse::Side::neutral), "MmOpenLong", mmtestContract);
	account.addRuleMarket("MmSellReduce", tse::RuleType::rebalance, signalParams(tse::PriceType::market, tse::Side::short_, tse::Side::long_), "MmReduceLong", mmtestContract);
	account.addRuleMarket("MmSellClose", tse::RuleType::exit, signalParams(tse::PriceType::market, tse::Side::short_, tse::Side::long_), "MmCloseLong", mmtestContract);
	account.addRuleMarket("MmSellOpen", tse::RuleType::entry, signalParams(tse::PriceType::market, tse::Side::short_, tse::Side::neutral), "MmOpenShort", mmtestContract);
	account.addRuleMarket("MmBuyReduce", tse::RuleType::rebalance, signalParams(tse::PriceType::market, tse::Side::long_, tse::Side::short_), "MmReduceShort", mmtestContract);
	account.addRuleMarket("MmBuyClose", tse::RuleType::exit, signalParams(tse::PriceType::market, tse::Side::long_, tse::Side::short_), "MmCloseShort", mmtestContract);
	// The two top-up rules are the ones that cannot know their own order in advance, and they are why the
	// undefined forms are per field rather than per rule: the size is the client order's, the direction is
	// whatever the inventory currently is, and the price is a limit instead of a market cross.
	account.addRuleMarket("MmBuyRebalance", tse::RuleType::rebalance, signalParams(tse::PriceType::undefined, tse::Side::undefined, tse::Side::long_), "MmTopUpLong", mmtestContract);
	account.addRuleMarket("MmSellRebalance", tse::RuleType::rebalance, signalParams(tse::PriceType::undefined, tse::Side::undefined, tse::Side::short_), "MmTopUpShort", mmtestContract);

	account.addRobot("NaiveMarketMaker", {"MmBuyOpen", "MmBuyRebalance", "MmSellReduce", "MmSellClose", "MmSellOpen", "MmSellRebalance", "MmBuyReduce", "MmBuyClose"});
	account.portfolioSubscribe(priceMkt, mmtestContract);
	account.start("NaiveMarketMaker");

	std::vector<tse::Side> const clientSides
	{
		tse::Side::short_, tse::Side::short_, tse::Side::short_, tse::Side::short_,
		tse::Side::short_, tse::Side::short_, tse::Side::short_, tse::Side::short_,
		tse::Side::long_, tse::Side::long_, tse::Side::long_, tse::Side::long_,
		tse::Side::long_, tse::Side::long_, tse::Side::long_, tse::Side::long_,
		tse::Side::short_, tse::Side::short_, tse::Side::short_
	};
	std::int64_t const
		base {1000000000LL},
		half {500000000LL};

	for (std::size_t i {0}; i < clientSides.size(); ++i) {
		std::int64_t const step {static_cast<std::int64_t>(i)};
		bookMkt.pushBook(mmtestContract, newOrder(base * (2 * step + 1), clientSides[i], orderPrice, orderQuantity));
		priceMkt.pushTrade(mmtestContract, tradeTick(base * (2 * step + 1) + half, orderPrice));
	}

	double const finalQuantity {account.getPositionState(mmtestContract).combinedQuantity};
	std::int32_t const executedCount {exec.getCount()};
	tse::Summary const summary {account.getSummary()};

	std::printf
	(
		"market maker: steps=19 executions=%d trades=%lld finalInventory=%.1f netProfit=%.4f\n",
		executedCount,
		static_cast<long long>(summary.totalNumberOfTrades),
		finalQuantity,
		summary.totalNetProfit
	);
	return 0;
}
