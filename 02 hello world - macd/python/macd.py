import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse


def main():
    rows = H.load_aapl()

    account = tse.Account("AAPL", tse.StorageRegime.Mem, "USD", lib_path=H.LIB_PATH)
    account.set_log_level(tse.LogLevel.Off)
    market = tse.Market("MD", tse.MdType.Ohlcv, "USD")
    account.create_simulator("Sim", H.simulator_options())
    aapl_contract = tse.Contract("AAPL", 1, tse.Instrument.Equity, tse.Underlying.Undefined, tse.Venue.Undefined, 100000, "USD", lib_path=H.LIB_PATH)

    # MACD is the distance between a fast and a slow average of the close: it is positive while the recent
    # days are stronger than the older ones, and negative when they fade. The averages are meaningless until
    # the slow one has seen enough days, so the indicator declares itself ready only then and no rule fires before that.
    fast, slow = 12, 26
    alpha_fast, alpha_slow = 2.0 / (fast + 1), 2.0 / (slow + 1)
    ema = {"fast": None, "slow": None}

    def macd(storage, contract_id, tick):
        ema["fast"] = tse.price_to_float(tick.close) if ema["fast"] is None else ema["fast"] + alpha_fast * (tse.price_to_float(tick.close) - ema["fast"])
        ema["slow"] = tse.price_to_float(tick.close) if ema["slow"] is None else ema["slow"] + alpha_slow * (tse.price_to_float(tick.close) - ema["slow"])
        storage.push(ema["fast"] - ema["slow"])
        return storage.size() >= slow

    account.add_input_ohlcv("MACD", slow, tse.Duration.Days, macd, market, [aapl_contract])
    # Buy 100 shares once the momentum turns positive and sell the whole position when it turns negative.
    account.add_pattern_threshold("ToLong", tse.Duration.Days, ["MACD"], tse.Cmp.Ge, 0.0)
    account.add_pattern_threshold("ToShort", tse.Duration.Days, ["MACD"], tse.Cmp.Lt, 0.0)
    account.add_rule_market("Entry", tse.RuleType.Entry, H.entry_params(100.0), "ToLong", aapl_contract)
    account.add_rule_market("Exit", tse.RuleType.Exit, H.exit_params(), "ToShort", aapl_contract)
    account.add_robot("Strat", ["Entry", "Exit"])
    account.start("Strat")

    for tick in rows:
        market.push_ohlcv(aapl_contract, tick)

    summary = account.get_summary()
    account.close()
    print("netProfit={:.4f} trades={}".format(summary.totalNetProfit, summary.totalNumberOfTrades))
    return 0


if __name__ == "__main__":
    sys.exit(main())
