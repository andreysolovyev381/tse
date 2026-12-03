import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse


def main():
    rows = H.load_aapl()

    account = H.account("MultiAdapter", tse.StorageRegime.Mem, tse.LogLevel.Off)
    # two adapters feed one account: daily bars for the equity, a quote stream for the crypto pair
    prices = tse.Market("EQUITY_OHLCV", tse.MdType.Ohlcv, "USD")
    book = tse.Market("CRYPTO_BIDASK", tse.MdType.Bidask, "USD")
    account.create_simulator("Sim", H.simulator_options())

    aapl_contract = tse.Contract("AAPL", 1, tse.Instrument.Equity, tse.Underlying.Undefined, tse.Venue.Undefined, 100000, "USD", lib_path=H.LIB_PATH)
    btc_usdt_contract = tse.Contract("BTC/USDT", 1, tse.Instrument.Currency, tse.Underlying.Crypto, tse.Venue.Undefined, 100000, "USD", lib_path=H.LIB_PATH)

    # the golden cross: hold AAPL while the 50-day average leads the 200-day one, stand aside when it falls back
    account.add_input_ohlcv("SMA50", 50, tse.Duration.Days, H.make_sma(50), prices, [aapl_contract])
    account.add_input_ohlcv("SMA200", 200, tse.Duration.Days, H.make_sma(200), prices, [aapl_contract])
    account.add_pattern_crossover("ToLong", tse.Duration.Days, ["SMA50", "SMA200"], tse.Cmp.Ge)
    account.add_pattern_crossover("ToShort", tse.Duration.Days, ["SMA50", "SMA200"], tse.Cmp.Lt)
    account.add_rule_market("Entry", tse.RuleType.Entry, H.entry_params(100.0), "ToLong", aapl_contract)
    account.add_rule_market("Exit", tse.RuleType.Exit, H.exit_params(), "ToShort", aapl_contract)
    account.add_robot("Strat", ["Entry", "Exit"])

    # BTC/USDT carries no rules: it is only subscribed, so the portfolio keeps marking it at the latest quote
    account.portfolio_subscribe(book, btc_usdt_contract)
    account.start("Strat")

    ts = 1000000000
    for px in (15.0, 20.0, 30.0, 36.0, 42.0):
        book.push_bidask(btc_usdt_contract, tse.TseTickBidAsk(ts, H.price_of(px - 0.05), 1.0, H.price_of(px + 0.05), 1.0, H.price_of(px)))
        ts += 1000000000
    for tick in rows:
        prices.push_ohlcv(aapl_contract, tick)

    summary = account.get_summary()
    btc = account.get_position_state(btc_usdt_contract)
    btc_market_price = btc.marketPrice
    btc_quantity = btc.realizedQuantity
    account.close()

    print("multi adapter: AAPL netProfit={:.4f} trades={}; BTC/USDT marked at {:.2f} quantity={:.1f}".format(
        summary.totalNetProfit, summary.totalNumberOfTrades, tse.price_to_float(btc_market_price), btc_quantity))
    return 0


if __name__ == "__main__":
    sys.exit(main())
