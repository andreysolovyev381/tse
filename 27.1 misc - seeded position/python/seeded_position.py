import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse


def main():
    tsla = tse.Contract("TSLA", 1, tse.Instrument.Equity, tse.Underlying.Equity, tse.Venue.NASDAQ, 100000, "USD", lib_path=H.LIB_PATH)

    # A client who already holds a position hands it to the account at creation: seeding
    # lets the work start from an accumulated position, with no trade and no journal row.
    # The engine treats a seeded position as a real one, so a closing or reducing rule passes.
    seeds = [tse.make_seeded_position(tsla.handle, 10.0, tse.make_price(100, 0), 1_000_000_000, tse.make_price(110, 0), 2_000_000_000, tse.Side.Long)]
    account = tse.Account("SeededPosition", tse.StorageRegime.Mem, "USD", -1, seeded_positions=seeds, lib_path=H.LIB_PATH)
    account.set_log_level(tse.LogLevel.Off)

    state = account.get_position_state(tsla)
    journal_rows = len(account.get_trades())
    account.close()

    print("seededQuantity={:.1f} seededSide={} acquisitionPrice={:.4f} marketPrice={:.4f} journalRows={}".format(
        state.realizedQuantity, int(state.realizedSide), tse.price_to_float(state.acquisitionPrice), tse.price_to_float(state.marketPrice), journal_rows))
    return 0


if __name__ == "__main__":
    sys.exit(main())
