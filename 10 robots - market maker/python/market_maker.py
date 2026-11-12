import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse

_message_counter = {"value": 0}


# Quoting against only every second client order is the naive defence against adverse selection:
# the maker refuses to keep accumulating against a flow that may be informed.
def is_every_second_client_order(state):
    return state["order_count"] % 2 == 0


def new_order(ts_nanoseconds, side, price, quantity):
    _message_counter["value"] += 1
    ident = _message_counter["value"]
    return tse.make_book_message(tse.BookMessageKind.New, ts_nanoseconds, ident, ident, price, quantity, side)


def trade_tick(ts_nanoseconds, price):
    return tse.TseTickTrade(ts_nanoseconds, price, 1.0, int(tse.Side.Trade))


# A rule leaves undefined whatever it wants the signal to bring. All eight rules here leave the quantity
# undefined, because the size of a quote is the size of the client order that provoked it. Six of them name
# their side and their price form at build time; the two top-up rules leave those undefined too, and their
# formulas decide them per fire.
def signal_params(price_type, txn_side, pos_side):
    return tse.make_rule_params(
        tse.Quantity.Undefined, 0.0,
        price_type, 0.0, 0.0, 0.0,
        txn_side, pos_side, tse.Tif.Day, 10,
    )


def main():
    order_price = 100.0
    order_quantity = 5.0
    upper_threshold = 15.0
    lower_threshold = 0.0

    account = H.account("MarketMakerExample", tse.StorageRegime.Mem, tse.LogLevel.Off)
    book_mkt = tse.Market("MM client orders", tse.MdType.Book, "USD")
    price_mkt = tse.Market("MM prices", tse.MdType.Trade, "USD")
    execution = account.create_simulator("sim", H.simulator_options(), 64, -1)
    mmtest_contract = tse.Contract("MMTEST", 1, tse.Instrument.Equity, tse.Underlying.Equity, tse.Venue.Undefined, 50000, "USD", lib_path=H.LIB_PATH)

    state = {"order_count": 0, "unloading": False}

    def client_sells(storage, contract_id, message):
        if message.kind != tse.BookMessageKind.New:
            return False
        if message.txnSide != tse.Side.Short:
            return False
        state["order_count"] += 1
        storage.push(message.tsNanoseconds, message.quantity)
        return True

    def client_buys(storage, contract_id, message):
        if message.kind != tse.BookMessageKind.New:
            return False
        if message.txnSide != tse.Side.Long:
            return False
        state["order_count"] += 1
        storage.push(message.tsNanoseconds, message.quantity)
        return True

    account.add_input_book("ClientSells", 4, tse.Duration.Nanoseconds, client_sells, book_mkt, [mmtest_contract])
    account.add_input_book("ClientBuys", 4, tse.Duration.Nanoseconds, client_buys, book_mkt, [mmtest_contract])

    # Inventory management: the maker accumulates up to the upper band and then unwinds
    # all the way back to flat before it quotes that side again.
    def refresh_mode():
        quantity = account.get_position_state(mmtest_contract).combinedQuantity
        if not state["unloading"] and quantity >= upper_threshold:
            state["unloading"] = True
        if state["unloading"] and quantity <= lower_threshold:
            state["unloading"] = False

    def open_long(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if state["unloading"]:
            return False
        if not is_every_second_client_order(state):
            return False
        if account.get_position_state(mmtest_contract).realizedSide == tse.Side.Short:
            return False
        # The size of the quote is the size of the client order it absorbs, and that is the one field this
        # rule left to the signal.
        order.quantity = value
        return True

    def close_short(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if not state["unloading"]:
            return False
        position = account.get_position_state(mmtest_contract)
        if position.combinedQuantity > order_quantity:
            return False
        if position.realizedSide != tse.Side.Short:
            return False
        order.quantity = value
        return True

    def open_short(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if state["unloading"]:
            return False
        if not is_every_second_client_order(state):
            return False
        if account.get_position_state(mmtest_contract).realizedSide == tse.Side.Long:
            return False
        order.quantity = value
        return True

    def close_long(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if not state["unloading"]:
            return False
        position = account.get_position_state(mmtest_contract)
        if position.combinedQuantity > order_quantity:
            return False
        if position.realizedSide != tse.Side.Long:
            return False
        order.quantity = value
        return True

    def top_up(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if state["unloading"]:
            return False
        position = account.get_position_state(mmtest_contract)
        if position.realizedSide != tse.Side.Long:
            return False
        if position.combinedQuantity >= upper_threshold:
            return False
        order.quantity = value
        order.price = order_price
        order.txnSide = position.realizedSide
        return True

    def top_up_short(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if state["unloading"]:
            return False
        position = account.get_position_state(mmtest_contract)
        if position.realizedSide != tse.Side.Short:
            return False
        if position.combinedQuantity >= upper_threshold:
            return False
        order.quantity = value
        order.price = order_price
        order.txnSide = position.realizedSide
        return True

    def reduce_long(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if not state["unloading"]:
            return False
        position = account.get_position_state(mmtest_contract)
        if position.combinedQuantity <= order_quantity:
            return False
        if position.realizedSide != tse.Side.Long:
            return False
        order.quantity = value
        return True

    def reduce_short(input_label, ts_nanoseconds, value, order):
        refresh_mode()
        if not state["unloading"]:
            return False
        position = account.get_position_state(mmtest_contract)
        if position.combinedQuantity <= order_quantity:
            return False
        if position.realizedSide != tse.Side.Short:
            return False
        order.quantity = value
        return True

    account.add_pattern_formula("MmOpenLong", tse.Duration.Nanoseconds, ["ClientSells"], open_long)
    account.add_pattern_formula("MmCloseShort", tse.Duration.Nanoseconds, ["ClientSells"], close_short)
    account.add_pattern_formula("MmOpenShort", tse.Duration.Nanoseconds, ["ClientBuys"], open_short)
    account.add_pattern_formula("MmCloseLong", tse.Duration.Nanoseconds, ["ClientBuys"], close_long)
    account.add_pattern_formula("MmTopUpLong", tse.Duration.Nanoseconds, ["ClientSells"], top_up)
    account.add_pattern_formula("MmTopUpShort", tse.Duration.Nanoseconds, ["ClientBuys"], top_up_short)
    account.add_pattern_formula("MmReduceLong", tse.Duration.Nanoseconds, ["ClientBuys"], reduce_long)
    account.add_pattern_formula("MmReduceShort", tse.Duration.Nanoseconds, ["ClientSells"], reduce_short)

    # A position changes in exactly four ways, and the type of a rule is the choice of one of them: an entry
    # starts from a flat book, an exit ends at one and has to close the whole position, a flip crosses the
    # side, and a rebalance is every change that keeps the side. That is why growing an inventory and
    # shrinking it short of flat are the same verb here: the two top-up rules and the two reduce rules are all
    # rebalances, and only the last lot of a side leaves through an exit.
    account.add_rule_market("MmBuyOpen", tse.RuleType.Entry, signal_params(tse.Price.Market, tse.Side.Long, tse.Side.Neutral), "MmOpenLong", mmtest_contract)
    account.add_rule_market("MmSellReduce", tse.RuleType.Rebalance, signal_params(tse.Price.Market, tse.Side.Short, tse.Side.Long), "MmReduceLong", mmtest_contract)
    account.add_rule_market("MmSellClose", tse.RuleType.Exit, signal_params(tse.Price.Market, tse.Side.Short, tse.Side.Long), "MmCloseLong", mmtest_contract)
    account.add_rule_market("MmSellOpen", tse.RuleType.Entry, signal_params(tse.Price.Market, tse.Side.Short, tse.Side.Neutral), "MmOpenShort", mmtest_contract)
    account.add_rule_market("MmBuyReduce", tse.RuleType.Rebalance, signal_params(tse.Price.Market, tse.Side.Long, tse.Side.Short), "MmReduceShort", mmtest_contract)
    account.add_rule_market("MmBuyClose", tse.RuleType.Exit, signal_params(tse.Price.Market, tse.Side.Long, tse.Side.Short), "MmCloseShort", mmtest_contract)
    # The two top-up rules are the ones that cannot know their own order in advance, and they are why the
    # undefined forms are per field rather than per rule: the size is the client order's, the direction is
    # whatever the inventory currently is, and the price is a limit instead of a market cross.
    account.add_rule_market("MmBuyRebalance", tse.RuleType.Rebalance, signal_params(tse.Price.Undefined, tse.Side.Undefined, tse.Side.Long), "MmTopUpLong", mmtest_contract)
    account.add_rule_market("MmSellRebalance", tse.RuleType.Rebalance, signal_params(tse.Price.Undefined, tse.Side.Undefined, tse.Side.Short), "MmTopUpShort", mmtest_contract)

    account.add_robot("NaiveMarketMaker", ["MmBuyOpen", "MmBuyRebalance", "MmSellReduce", "MmSellClose", "MmSellOpen", "MmSellRebalance", "MmBuyReduce", "MmBuyClose"])
    account.portfolio_subscribe(price_mkt, mmtest_contract)
    account.start("NaiveMarketMaker")

    client_sides = [tse.Side.Short] * 8 + [tse.Side.Long] * 8 + [tse.Side.Short] * 3
    base = 1000000000
    half = 500000000

    for i in range(len(client_sides)):
        ts = base * (2 * i + 1)
        book_mkt.push_book(mmtest_contract, new_order(ts, client_sides[i], order_price, order_quantity))
        price_mkt.push_trade(mmtest_contract, trade_tick(ts + half, order_price))

    final_quantity = account.get_position_state(mmtest_contract).combinedQuantity
    executed_count = execution.get_count()
    summary = account.get_summary()
    account.close()

    print("market maker: steps=19 executions={} trades={} finalInventory={:.1f} netProfit={:.4f}".format(
        executed_count, summary.totalNumberOfTrades, final_quantity, summary.totalNetProfit))
    return 0


if __name__ == "__main__":
    sys.exit(main())
