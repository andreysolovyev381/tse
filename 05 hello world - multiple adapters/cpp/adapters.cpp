#include "tse_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

int main()
{
	std::vector<tse::OhlcvTick> const rows {helpers::loadAapl()};
	tse::setLogLevel(tse::LogLevel::none);

	tse::Account account {"MultiAdapter", tse::StorageRegime::mem, "USD"};
	// two adapters feed one account: daily bars for the equity, a quote stream for the crypto pair
	tse::Market const prices {"EQUITY_OHLCV", tse::MdType::ohlcv, "USD"};
	tse::Market const book {"CRYPTO_BIDASK", tse::MdType::bidask, "USD"};
	account.createSimulator("Sim", helpers::simulatorConfig());

	tse::Contract const
		aaplContract {"AAPL", 1, tse::Instrument::equity, tse::Underlying::undefined, tse::Venue::undefined, 100000, "USD"},
		btcUsdtContract {"BTC/USDT", 1, tse::Instrument::currency, tse::Underlying::crypto, tse::Venue::undefined, 100000, "USD"};

	// the golden cross: hold AAPL while the 50-day average leads the 200-day one, stand aside when it falls back
	account.addInputOhlcv("SMA50", 50, tse::Duration::days, helpers::makeSma(50), prices, {aaplContract});
	account.addInputOhlcv("SMA200", 200, tse::Duration::days, helpers::makeSma(200), prices, {aaplContract});
	account.addPatternCrossover("ToLong", tse::Duration::days, {"SMA50", "SMA200"}, tse::Cmp::ge);
	account.addPatternCrossover("ToShort", tse::Duration::days, {"SMA50", "SMA200"}, tse::Cmp::lt);
	account.addRuleMarket("Entry", tse::RuleType::entry, helpers::entryParams(100.0), "ToLong", aaplContract);
	account.addRuleMarket("Exit", tse::RuleType::exit, helpers::exitParams(), "ToShort", aaplContract);
	account.addRobot("Strat", {"Entry", "Exit"});

	// BTC/USDT carries no rules: it is only subscribed, so the portfolio keeps marking it at the latest quote
	account.portfolioSubscribe(book, btcUsdtContract);
	account.start("Strat");

	std::int64_t ts {1000000000};
	std::vector<double> const btcMarks {15.0, 20.0, 30.0, 36.0, 42.0};
	for (double const px : btcMarks) {
		book.pushBidAsk(btcUsdtContract, tse::BidAskTick {ts, helpers::priceOf(px - 0.05), 1.0, helpers::priceOf(px + 0.05), 1.0, helpers::priceOf(px)});
		ts += 1000000000;
	}
	for (tse::OhlcvTick const& tick : rows) {
		prices.pushOhlcv(aaplContract, tick);
	}

	tse::Summary const summary {account.getSummary()};
	tse::PositionState const btc {account.getPositionState(btcUsdtContract)};

	std::printf
	(
		"multi adapter: AAPL netProfit=%.4f trades=%lld; BTC/USDT marked at %.2f quantity=%.1f\n",
		summary.totalNetProfit,
		static_cast<long long>(summary.totalNumberOfTrades),
		helpers::priceValue(btc.marketPrice),
		btc.realizedQuantity
	);
	return 0;
}
