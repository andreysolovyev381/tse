import collections
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse

SYMBOL = "RUL"

DECLARED_CONTRACTS = {}


def record_contract(contract_symbol, contract):
    DECLARED_CONTRACTS[contract_symbol] = contract


def contract_of(contract_symbol):
    return DECLARED_CONTRACTS[contract_symbol]


FIRST_CHECK_POINT = 1000000000
CHECK_POINT_STEP = 1000000000
DRAIN_OFFSET = 100000000
HUGE_COOL_DOWN = 1000000000000000

Step = collections.namedtuple(
    "Step",
    "verb rule_label pattern_label rule_type quantity txn_side pos_side price",
)

# The four verbs partition every move a position can make, and each of them claims exactly one
# of those moves: an entry opens from flat, a rebalance moves the position without leaving the
# side it is on, a flip crosses to the other side, and an exit closes it to exactly zero. The
# quantity is bound accordingly: a flip must strictly exceed the open position, or there would
# be nothing left on the other side, and an exit must equal it exactly, or it would not be an
# exit. A rule also names the side it expects the position to be on, so the rules of the old
# side stop matching the moment a flip succeeds - which is why the chain below names a
# rebalance and a flip for each of the two sides, and the whole position ends at zero.
STEPS = [
    Step("entry",     "RuleEntry",          "EnterAt",          tse.RuleType.Entry,      4.0, tse.Side.Long,  tse.Side.Neutral, tse.make_price(100, 0)),
    Step("rebalance", "RuleRebalanceLong",  "RebalanceLongAt",  tse.RuleType.Rebalance,  2.0, tse.Side.Long,  tse.Side.Long,    tse.make_price(103, 0)),
    Step("flip",      "RuleFlipToShort",    "FlipToShortAt",    tse.RuleType.Flip,      10.0, tse.Side.Short, tse.Side.Long,    tse.make_price(108, 0)),
    Step("rebalance", "RuleRebalanceShort", "RebalanceShortAt", tse.RuleType.Rebalance,  2.0, tse.Side.Short, tse.Side.Short,   tse.make_price(111, 0)),
    Step("flip",      "RuleFlipToLong",     "FlipToLongAt",     tse.RuleType.Flip,      10.0, tse.Side.Long,  tse.Side.Short,   tse.make_price(106, 0)),
    Step("exit",      "RuleExit",           "ExitAt",           tse.RuleType.Exit,       4.0, tse.Side.Short, tse.Side.Long,    tse.make_price(110, 0)),
]


def price_processor(storage, contract_id, tick):
    storage.push(tse.price_to_float(tick.price))
    return True


# Every rule takes its price at the market, so the only things that tell the six apart are the
# verb, the quantity and the two sides.
def make_rule_params(step):
    return tse.make_rule_params(
        tse.Quantity.Fixed, step.quantity,
        tse.Price.Market, tse.make_price(0, 0), 0.0, 0.0,
        step.txn_side, step.pos_side, tse.Tif.Day, 10,
    )


def check_point_of(index):
    return FIRST_CHECK_POINT + index * CHECK_POINT_STEP


# Each step gets a pattern of its own, armed one second after the previous one and carrying a
# cool down it can never reach, so the six fire once each and in the order they are written.
def declare_chain(account):
    for index, step in enumerate(STEPS):
        account.add_pattern_timestamp(
            step.pattern_label, tse.Duration.Nanoseconds, ["Px"], check_point_of(index), HUGE_COOL_DOWN
        )
        account.add_rule_market(
            step.rule_label, step.rule_type, make_rule_params(step), step.pattern_label, contract_of(SYMBOL)
        )


def rule_labels():
    return [step.rule_label for step in STEPS]


def position_text(state):
    if state.realizedQuantity == 0.0:
        return "0"
    sign = "-" if state.realizedSide == int(tse.Side.Short) else "+"
    return "{}{:.0f} @{:.4f}".format(sign, state.realizedQuantity, tse.price_to_float(state.acquisitionPrice))


def push_price(market, ts_nanoseconds, price):
    market.push_trade(contract_of(SYMBOL), tse.TseTickTrade(ts_nanoseconds, price, 1.0, int(tse.Side.Trade)))


# A step is two ticks: the one that reaches the check point and fires the pattern, and the one
# that follows and lets the simulator fill what the rule sent.
def run_step(account, market, index):
    step = STEPS[index]
    check_point = check_point_of(index)
    push_price(market, check_point, step.price)
    push_price(market, check_point + DRAIN_OFFSET, step.price)
    state = account.get_position_state(contract_of(SYMBOL))
    print(
        "basic rules: {:<9} sent={:<2.0f} position={}".format(
            step.verb, step.quantity, position_text(state)
        )
    )


def main():
    account = H.account("BasicRulesExample", tse.StorageRegime.Mem, tse.LogLevel.Off)
    market = tse.Market("price", tse.MdType.Trade, "USD")
    account.create_simulator("sim", H.simulator_options(), 64, -1)
    record_contract(SYMBOL, tse.Contract(SYMBOL, 1, tse.Instrument.Future, tse.Underlying.Commodity, tse.Venue.Undefined, 100000, "USD", lib_path=H.LIB_PATH))
    account.add_input_trade("Px", 2, tse.Duration.Nanoseconds, price_processor, market, [contract_of(SYMBOL)])
    declare_chain(account)
    account.add_robot("BasicRulesRobot", rule_labels())
    account.portfolio_subscribe(market, contract_of(SYMBOL))
    account.start("BasicRulesRobot")

    step_count = len(STEPS)
    for index in range(step_count):
        run_step(account, market, index)

    # A flip crosses zero, so the engine splits it into the half that closes the old position and
    # the half that opens the new one: six firings leave eight retained trades behind.
    summary = account.get_summary()
    trades = summary.totalNumberOfTrades
    net_profit = summary.totalNetProfit
    account.close()

    print("basic rules: trades={} netProfit={:.4f}".format(trades, net_profit))
    return 0


if __name__ == "__main__":
    sys.exit(main())
