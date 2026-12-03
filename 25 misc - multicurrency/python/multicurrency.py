import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse

SYMBOL = "EURSTK"

DECLARED_CONTRACTS = {}


def record_contract(contract_symbol, contract):
    DECLARED_CONTRACTS[contract_symbol] = contract


def contract_of(contract_symbol):
    return DECLARED_CONTRACTS[contract_symbol]

ENTER_CHECKPOINT = 1000000000
EXIT_CHECKPOINT = 3000000000
HUGE_COOLDOWN = 1000000000000000
DRAIN_OFFSET = 100000000

ENTRY_QUANTITY = 10.0
ENTRY_PRICE = tse.make_price(100, 0)
EXIT_PRICE = tse.make_price(110, 0)


def price_processor(storage, contract_id, tick):
    storage.push(tse.price_to_float(tick.price))
    return True


def push_price(market, ts_nanoseconds, price):
    market.push_trade(contract_of(SYMBOL), tse.TseTickTrade(ts_nanoseconds, price, 1.0, int(tse.Side.Trade)))


def build_strategy(account, quantity):
    market = tse.Market("price", tse.MdType.Trade, "EUR")
    account.create_simulator("sim", H.simulator_options(), 64, -1)
    record_contract(SYMBOL, tse.Contract(SYMBOL, 1, tse.Instrument.Equity, tse.Underlying.Undefined, tse.Venue.Undefined, 100000, "EUR", lib_path=H.LIB_PATH))
    account.add_input_trade("Px", 2, tse.Duration.Nanoseconds, price_processor, market, [contract_of(SYMBOL)])
    # Two fixed moments in time carry the whole example: the first opens the position, the second closes it, giving one clean round trip.
    account.add_pattern_timestamp("EnterAt", tse.Duration.Nanoseconds, ["Px"], ENTER_CHECKPOINT, HUGE_COOLDOWN)
    account.add_pattern_timestamp("ExitAt", tse.Duration.Nanoseconds, ["Px"], EXIT_CHECKPOINT, HUGE_COOLDOWN)
    account.add_rule_market("Enter", tse.RuleType.Entry, H.entry_params(quantity), "EnterAt", contract_of(SYMBOL))
    account.add_rule_market("Exit", tse.RuleType.Exit, H.exit_params(), "ExitAt", contract_of(SYMBOL))
    account.add_robot("EurRobot", ["Enter", "Exit"])
    account.portfolio_subscribe(market, contract_of(SYMBOL))
    account.start("EurRobot")
    return market


def run_eur_backtest():
    # The euro account below shows a reporting currency other than the dollar: amounts of another currency are brought to it by the library's exchange rate table, which prefers the rate you set yourself, falls back to a rate read off a currency market, and uses one for one with a single line in the log when neither was given.
    # The account is denominated in euro, named by its three-letter code, so every price, cash figure and profit below is read in euro.
    account = tse.Account("MulticurrencyEur", tse.StorageRegime.Mem, "EUR", -1, lib_path=H.LIB_PATH)
    account.set_log_level(tse.LogLevel.Off)
    market = build_strategy(account, ENTRY_QUANTITY)

    # The repeat push a fraction of a second later gives the simulator its chance to fill the order the first one triggered.
    push_price(market, ENTER_CHECKPOINT, ENTRY_PRICE)
    push_price(market, ENTER_CHECKPOINT + DRAIN_OFFSET, ENTRY_PRICE)

    push_price(market, EXIT_CHECKPOINT, EXIT_PRICE)
    push_price(market, EXIT_CHECKPOINT + DRAIN_OFFSET, EXIT_PRICE)

    net_profit = account.get_summary().totalNetProfit
    account.close()
    return net_profit


def run_eur_grid():
    params = [2.0, 5.0]

    def builder(account, param_value):
        market = build_strategy(account, param_value)
        push_price(market, ENTER_CHECKPOINT, ENTRY_PRICE)
        push_price(market, ENTER_CHECKPOINT + DRAIN_OFFSET, ENTRY_PRICE)
        push_price(market, EXIT_CHECKPOINT, EXIT_PRICE)
        push_price(market, EXIT_CHECKPOINT + DRAIN_OFFSET, EXIT_PRICE)

    return tse.run_grid("EurGrid", tse.StorageRegime.Mem, params, builder, "EUR", lib_path=H.LIB_PATH)


def main():
    net_profit = run_eur_backtest()
    results = run_eur_grid()

    print(
        "multicurrency: eurNetProfit={:.2f} gridNetProfit[{:.0f}]={:.2f} gridNetProfit[{:.0f}]={:.2f}".format(
            net_profit,
            results[0].param_value, results[0].summary.totalNetProfit,
            results[1].param_value, results[1].summary.totalNetProfit,
        )
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
