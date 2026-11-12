import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse


def main():
    starting_equity = 100000.0

    account = H.account("StatsResume", tse.StorageRegime.Mem, tse.LogLevel.Off)
    market = tse.Market("OHLCV", tse.MdType.Ohlcv, "USD")
    account.create_simulator("Sim", H.simulator_options())

    wti_contract = tse.Contract("WTI", 1, tse.Instrument.Future, tse.Underlying.Commodity, tse.Venue.Undefined, 100000, "USD", lib_path=H.LIB_PATH)
    account.add_input_ohlcv("SMA3", 3, tse.Duration.Days, H.make_sma(3), market, [wti_contract])
    account.add_input_ohlcv("SMA10", 10, tse.Duration.Days, H.make_sma(10), market, [wti_contract])
    account.add_pattern_crossover("ToLong", tse.Duration.Days, ["SMA3", "SMA10"], tse.Cmp.Ge)
    account.add_pattern_crossover("ToShort", tse.Duration.Days, ["SMA3", "SMA10"], tse.Cmp.Lt)
    account.add_rule_market("Entry", tse.RuleType.Entry, H.entry_params(580.0), "ToLong", wti_contract)
    account.add_rule_market("Exit", tse.RuleType.Exit, H.exit_params(), "ToShort", wti_contract)
    account.add_robot("Strat", ["Entry", "Exit"])
    account.set_account_equity(starting_equity, 0.0)
    account.start("Strat")

    ticks = account.load_ohlcv_csv(H.data_path("WTI_OHLCVminute_sept2016.csv"))
    for tick in ticks:
        market.push_ohlcv(wti_contract, tick)

    db_path = os.path.join(tempfile.gettempdir(), "tse_ex22_2_py.sqlite3.db")
    H.cleanup(db_path)

    # A full pass, saved in the complete form. Only the complete form keeps the inference record and
    # the absent scores, and only such a file can be read back into the journal the pass held.
    live = account.create_ex_post(tse.Duration.Days, -1, 5, H.hardware_threads(), tse.EmptiesMode.Skip)
    live_buckets = live.bucket_count(0)
    live.save_complete(db_path)
    live_ts, live_values = live.feature_momentum(0)
    live.close()

    # The cheap way back in: the journal is read from the file and the features come out of it without
    # a single trade being touched and without anything being computed again. Such a handle holds no
    # series, so saving from it is refused.
    opened = account.open_ex_post(db_path)
    opened_ts, opened_values = opened.feature_momentum(0)
    same = opened_ts == live_ts and len(opened_values) == len(live_values)
    try:
        opened.save_complete(db_path)
        refused = False
    except tse.TseError:
        refused = True
    opened.close()

    # The resuming way back in: the series, the ranking ring and the journal are put back from the
    # file and the pass runs again from one window behind the newest stored bucket. Here no new trade
    # has arrived, so the result repeats the stored one; in a daily cycle this is where the new day
    # enters, at the cost of its own buckets alone.
    today = account.rebuild_ex_post_from_file(db_path, H.hardware_threads())
    today_buckets = today.bucket_count(0)
    today.save_complete(db_path)
    today.close()

    H.cleanup(db_path)
    account.close()

    print("buckets: live={} resumed={} features repeat={} save on a journal-only handle refused={}".format(
        live_buckets, today_buckets, "yes" if same else "no", "yes" if refused else "no"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
