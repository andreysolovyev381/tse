import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse

_message_counter = {"value": 0}


def new_order(ts_nanoseconds, side, price, quantity):
    _message_counter["value"] += 1
    ident = _message_counter["value"]
    return tse.make_book_message(tse.BookMessageKind.New, ts_nanoseconds, ident, ident, 0, price, quantity, side)


def cancel_order(ts_nanoseconds, resting_id):
    return tse.make_book_message(tse.BookMessageKind.Cancel, ts_nanoseconds, resting_id, resting_id, 0, tse.make_price(0, 0), 0.0, tse.Side.Neutral)


def executed_order(ts_nanoseconds, resting_id, side, price, quantity):
    return tse.make_book_message(tse.BookMessageKind.Executed, ts_nanoseconds, resting_id, resting_id, 0, price, quantity, side)


def price_value(price):
    return price.significand / (10 ** price.scale)


def main():
    ticks = H.load_bidask("btc_orderflow.csv")

    account = H.account("SimulatorBook", tse.StorageRegime.Mem, tse.LogLevel.Off)
    book_mkt = tse.Market("book", tse.MdType.Book, "USD", lib_path=H.LIB_PATH)

    # The book Simulator keeps a mirror of this feed per traded contract and stands the
    # account's own order in the queue of its price level. It needs no price feed: it
    # derives a quote from the top of its mirror and the portfolio marks positions by it.
    options = tse.make_simulator_book_config(1, tse.Duration.Seconds, 1 << 16)
    execution = account.create_simulator_book("Sim", options, 64, -1)

    contract = tse.Contract("BOOKQ", 1, tse.Instrument.Equity, tse.Underlying.Equity, tse.Venue.Undefined, 10000, "USD", lib_path=H.LIB_PATH)
    book = account.create_book(contract, tse.BookLevelKind.L3)

    account.add_input_book_imbalance("Imbalance", 4, tse.Duration.Nanoseconds, book, book_mkt, [contract])

    # The robot joins the bid when the buyers hold a fifth more size than the sellers, and
    # only while it has nothing of its own on the market: the resting listing is what tells
    # it so. The price is left to the signal, which names the best bid of the moment, and a
    # signal price that is not zero makes the order a limit order at that price.
    def join_the_bid(input_label, ts_nanoseconds, value, order):
        if value < 0.2:
            return False
        if execution.resting_count(contract) != 0:
            return False
        top = book.levels_top(tse.Side.Long, 1, tse.BookMissingLevel.Skip)
        if not top:
            return False
        order.price = top[0].price
        order.quantity = 1.0
        return True

    account.add_pattern_formula("JoinTheBid", tse.Duration.Nanoseconds, ["Imbalance"], join_the_bid)
    account.add_rule_market(
        "JoinBid", tse.RuleType.Entry,
        tse.make_rule_params(
            tse.Quantity.Undefined, 0.0,
            tse.Price.Undefined, tse.make_price(0, 0), 0.0, 0.0,
            tse.Side.Long, tse.Side.Neutral, tse.Tif.Day, 10,
        ),
        "JoinTheBid", contract,
    )
    account.add_robot("Robot", ["JoinBid"])

    derived = execution.derived_quote_market()
    account.portfolio_subscribe(derived, contract)

    account.start("Robot")

    # Every snapshot is replayed as the two orders it implies, one per side; the pair the
    # previous snapshot left resting is pulled right after. The price the market actually
    # paid between the snapshots arrives as the execution of the order that stood on that
    # side, and executions are the only messages that fill the account's own resting order.
    resting_bid = 0
    resting_ask = 0
    printed = 0
    for tick in ticks:
        bid = new_order(tick.tsNanoseconds, tse.Side.Long, tick.bid, tick.bidVolume)
        ask = new_order(tick.tsNanoseconds + 1, tse.Side.Short, tick.ask, tick.askVolume)
        book_mkt.push_book(contract, bid)
        book_mkt.push_book(contract, ask)
        if resting_bid != 0:
            if price_value(tick.last) <= price_value(tick.bid):
                book_mkt.push_book(contract, executed_order(tick.tsNanoseconds + 2, resting_bid, tse.Side.Long, tick.bid, tick.bidVolume))
            elif price_value(tick.last) >= price_value(tick.ask):
                book_mkt.push_book(contract, executed_order(tick.tsNanoseconds + 2, resting_ask, tse.Side.Short, tick.ask, tick.askVolume))
            else:
                book_mkt.push_book(contract, cancel_order(tick.tsNanoseconds + 2, resting_bid))
                book_mkt.push_book(contract, cancel_order(tick.tsNanoseconds + 3, resting_ask))
        resting_bid = bid.messageId
        resting_ask = ask.messageId

        # An order of the account holds a place in the queue only once it has reached the
        # market, which is why the admitted listing, not the resting one, is read here.
        if execution.admitted_count(contract) != 0 and printed != 10:
            own = execution.admitted_order(contract, 0)
            place = execution.queue_position(own.clientOrderId.decode())
            if place is not None:
                print(
                    "queue: price={:.2f} ordersAhead={} contractsAhead={:.4f} remaining={:.4f}".format(
                        price_value(place.price), place.ordersAhead, place.contractsAhead, place.remaining
                    )
                )
                printed += 1

    summary = account.get_summary()
    print("netProfit={:.4f} trades={}".format(summary.totalNetProfit, summary.totalNumberOfTrades))

    mirror = execution.book(contract)
    print(
        "mirror before the clear: levels={} arrivals={} resting={}".format(
            mirror.side_snapshot(tse.Side.Long).levelCount, mirror.arrivals(tse.Side.Long), execution.resting_count(contract)
        )
    )
    execution.book_clear(contract)
    print(
        "mirror after the clear: levels={} arrivals={} resting={}".format(
            mirror.side_snapshot(tse.Side.Long).levelCount, mirror.arrivals(tse.Side.Long), execution.resting_count(contract)
        )
    )

    derived.close()
    account.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
