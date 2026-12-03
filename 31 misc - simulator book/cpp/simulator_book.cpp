#include "tse_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace {

	std::uint64_t messageCounter {0};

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

	tse::BookMessage cancelOrder
	(
		std::int64_t tsNanoseconds,
		std::uint64_t restingId
	)
	{
		tse::BookMessage message;
		message.kind = tse::BookMessageKind::cancel;
		message.tsNanoseconds = tsNanoseconds;
		message.messageId = restingId;
		message.orderId = restingId;
		message.prevId = 0;
		message.price = tse::Price {0, 0};
		message.quantity = 0.0;
		message.txnSide = tse::Side::neutral;
		return message;
	}

	tse::BookMessage executedOrder
	(
		std::int64_t tsNanoseconds,
		std::uint64_t restingId,
		tse::Side side,
		tse::Price price,
		double quantity
	)
	{
		tse::BookMessage message;
		message.kind = tse::BookMessageKind::executed;
		message.tsNanoseconds = tsNanoseconds;
		message.messageId = restingId;
		message.orderId = restingId;
		message.prevId = 0;
		message.price = price;
		message.quantity = quantity;
		message.txnSide = side;
		return message;
	}

}

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	std::vector<tse::BidAskTick> const ticks {helpers::loadBidask("btc_orderflow.csv")};

	tse::Account account {"SimulatorBook", tse::StorageRegime::mem, "USD"};
	tse::Market const bookMkt {"book", tse::MdType::book, "USD"};

	// The book Simulator keeps a mirror of this feed per traded contract and stands the
	// account's own order in the queue of its price level. It needs no price feed: it
	// derives a quote from the top of its mirror and the portfolio marks positions by it.
	tse::Execution const exec
	{
		account.createSimulatorBook("Sim", tse::SimulatorBookConfig {1, tse::Duration::seconds, 1u << 16u}, 64, -1)
	};

	tse::Contract const contract {"BOOKQ", 1, tse::Instrument::equity, tse::Underlying::equity, tse::Venue::undefined, 10000, "USD"};
	tse::Book const book {account.createBook(contract, tse::BookLevelKind::l3)};

	account.addInputBookImbalance("Imbalance", 4, tse::Duration::nanoseconds, book, bookMkt, {contract});

	// The robot joins the bid when the buyers hold a fifth more size than the sellers, and
	// only while it has nothing of its own on the market: the resting listing is what tells
	// it so. The price is left to the signal, which names the best bid of the moment, and a
	// signal price that is not zero makes the order a limit order at that price.
	account.addPatternFormula
	(
		"JoinTheBid", tse::Duration::nanoseconds, {"Imbalance"},
		[&exec, &book, &contract](std::string const&, std::int64_t, double value, tse::SignalOrder& order) -> bool
		{
			if (value < 0.2) { return false; }
			if (exec.restingCount(contract) != 0u) { return false; }
			std::vector<tse::BookLevel> const top {book.levelsTop(tse::Side::long_, 1, tse::BookMissingLevel::skip)};
			if (top.empty()) { return false; }
			order.price = top[0].price;
			order.quantity = 1.0;
			return true;
		}
	);

	account.addRuleMarket
	(
		"JoinBid", tse::RuleType::entry,
		tse::RuleParams
		{
			tse::QuantityMode::undefined, 0.0,
			tse::PriceType::undefined, tse::Price {0, 0}, 0.0, 0.0,
			tse::Side::long_, tse::Side::neutral, tse::Tif::day, 10
		},
		"JoinTheBid", contract
	);
	account.addRobot("Robot", {"JoinBid"});

	tse::Market const derived {exec.derivedQuoteMarket()};
	account.portfolioSubscribe(derived, contract);

	account.start("Robot");

	// Every snapshot is replayed as the two orders it implies, one per side; the pair the
	// previous snapshot left resting is pulled right after. The price the market actually
	// paid between the snapshots arrives as the execution of the order that stood on that
	// side, and executions are the only messages that fill the account's own resting order.
	std::uint64_t
	restingBid {0},
	restingAsk {0};
	int printed {0};
	for (tse::BidAskTick const& tick : ticks) {
		tse::BookMessage const
		bid {newOrder(tick.tsNanoseconds, tse::Side::long_, tick.bid, tick.bidVolume)},
		ask {newOrder(tick.tsNanoseconds + 1, tse::Side::short_, tick.ask, tick.askVolume)};
		bookMkt.pushBook(contract, bid);
		bookMkt.pushBook(contract, ask);
		if (restingBid != 0) {
			if (helpers::priceValue(tick.last) <= helpers::priceValue(tick.bid)) {
				bookMkt.pushBook(contract, executedOrder(tick.tsNanoseconds + 2, restingBid, tse::Side::long_, tick.bid, tick.bidVolume));
			}
			else if (helpers::priceValue(tick.last) >= helpers::priceValue(tick.ask)) {
				bookMkt.pushBook(contract, executedOrder(tick.tsNanoseconds + 2, restingAsk, tse::Side::short_, tick.ask, tick.askVolume));
			}
			else {
				bookMkt.pushBook(contract, cancelOrder(tick.tsNanoseconds + 2, restingBid));
				bookMkt.pushBook(contract, cancelOrder(tick.tsNanoseconds + 3, restingAsk));
			}
		}
		restingBid = bid.messageId;
		restingAsk = ask.messageId;

		// An order of the account holds a place in the queue only once it has reached the
		// market, which is why the admitted listing, not the resting one, is read here.
		if (exec.admittedCount(contract) != 0u && printed != 10) {
			tse::Order const own {exec.admittedOrder(contract, 0u)};
			std::optional<tse::QueuePosition> const place {exec.queuePosition(own.clientOrderId)};
			if (place.has_value()) {
				std::printf
				(
					"queue: price=%.2f ordersAhead=%lld contractsAhead=%.4f remaining=%.4f\n",
					helpers::priceValue(place.value().price),
					static_cast<long long>(place.value().ordersAhead),
					place.value().contractsAhead,
					place.value().remaining
				);
				++printed;
			}
		}
	}

	tse::Summary const summary {account.getSummary()};

	std::printf("netProfit=%.4f trades=%lld\n", summary.totalNetProfit, static_cast<long long>(summary.totalNumberOfTrades));

	tse::Book const mirror {exec.book(contract)};
	std::printf
	(
		"mirror before the clear: levels=%lld arrivals=%u resting=%zu\n",
		static_cast<long long>(mirror.sideSnapshot(tse::Side::long_).levelCount),
		mirror.arrivals(tse::Side::long_),
		exec.restingCount(contract)
	);
	exec.bookClear(contract);
	std::printf
	(
		"mirror after the clear: levels=%lld arrivals=%u resting=%zu\n",
		static_cast<long long>(mirror.sideSnapshot(tse::Side::long_).levelCount),
		mirror.arrivals(tse::Side::long_),
		exec.restingCount(contract)
	);
	return 0;
}
