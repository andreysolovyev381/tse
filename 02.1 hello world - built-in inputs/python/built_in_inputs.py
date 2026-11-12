import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse

RECIPE_PATH = os.path.join(tempfile.gettempdir(), "tse_example_built_in_inputs_py.db")


def main():
    H.cleanup(RECIPE_PATH)
    rows = H.load_aapl()

    account = tse.Account("AAPL", tse.StorageRegime.Mem, "USD", lib_path=H.LIB_PATH)
    account.set_log_level(tse.LogLevel.Off)
    market = tse.Market("MD", tse.MdType.Ohlcv, "USD")
    account.create_simulator("Sim", H.simulator_options())
    aapl_contract = tse.Contract("AAPL", 1, tse.Instrument.Equity, tse.Underlying.Undefined, tse.Venue.Undefined, 100000, "USD", lib_path=H.LIB_PATH)

    # Example 02 wrote its indicator by hand, which is what you do when the indicator is yours.
    # This is the other case: the moving average is one the library ships, so the input is
    # declared rather than written — which processor, which field of the bar, which window.
    fast, slow = 12, 26
    account.add_input_ohlcv_builtin(
        "FastSma", slow, tse.Duration.Days,
        tse.InputType.SMA, tse.TickField.OHLCV_CLOSE, fast, 0.0,
        market, [aapl_contract], -1,
    )
    account.add_input_ohlcv_builtin(
        "SlowSma", slow, tse.Duration.Days,
        tse.InputType.SMA, tse.TickField.OHLCV_CLOSE, slow, 0.0,
        market, [aapl_contract], -1,
    )

    # The smoothing coefficient above is passed as zero because the simple moving average does not
    # read it; the exponential one would, and it is the only processor of the nine that does.

    # Buy 100 shares on the bar where the fast average crosses above the slow one, and sell the
    # whole position where it crosses back below.
    account.add_pattern_crossover("ToLong", tse.Duration.Days, ["FastSma", "SlowSma"], tse.Cmp.Ge)
    account.add_pattern_crossover("ToShort", tse.Duration.Days, ["FastSma", "SlowSma"], tse.Cmp.Lt)
    account.add_rule_market("Entry", tse.RuleType.Entry, H.entry_params(100.0), "ToLong", aapl_contract)
    account.add_rule_market("Exit", tse.RuleType.Exit, H.exit_params(), "ToShort", aapl_contract)
    account.add_robot("Strat", ["Entry", "Exit"])
    account.start("Strat")

    for tick in rows:
        market.push_ohlcv(aapl_contract, tick)

    summary = account.get_summary()

    # Nothing was registered under a key, and the robot is savable all the same: a built-in
    # processor is described by four values the recipe carries, so the library rebuilds it on load.
    account.save("Strat", RECIPE_PATH)
    saved = os.path.exists(RECIPE_PATH)
    account.close()
    H.cleanup(RECIPE_PATH)

    print("netProfit={:.4f} trades={} savedWithoutAKey={}".format(
        summary.totalNetProfit, summary.totalNumberOfTrades, "yes" if saved else "no"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
