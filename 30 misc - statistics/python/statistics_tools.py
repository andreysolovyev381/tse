import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "helpers", "python"))
import tse_helpers as H

tse = H.tse


def main():
    bars = H.load_aapl()

    # The statistics surface works over flat arrays of doubles, so one field of the bar is
    # projected out of the records first. Everything after this line is plain numbers.
    closes = tse.extract(bars, "ohlcv", tse.TickField.OHLCV_CLOSE, lib_path=H.LIB_PATH)

    # One pass fills the whole family of moments; the named calls answer one measure each.
    # Each of them may legitimately have no answer, and then returns None rather than a number:
    # an empty sample has no mean, and a zero-mean one has no variation.
    moments = tse.moments(closes, lib_path=H.LIB_PATH)
    median = tse.median(closes, lib_path=H.LIB_PATH)
    q90 = tse.quantile(closes, 0.9, lib_path=H.LIB_PATH)
    iqr = tse.interquartile_range(closes, lib_path=H.LIB_PATH)

    # Robust measures of scale barely move when a few observations do, which is what makes them
    # worth having next to the standard deviation rather than instead of it.
    mad = tse.median_absolute_deviation(closes, lib_path=H.LIB_PATH)
    qn = tse.rousseeuw_croux_qn(closes, lib_path=H.LIB_PATH)

    # The two trend tests assume nothing about the shape of the series, but the Theil-Sen slope
    # is quadratic in the number of observations, so it is asked over the last sixty days only.
    stamps = [bar.tsNanoseconds for bar in bars]
    offset, length = tse.tail(stamps, closes, n=60, lib_path=H.LIB_PATH)
    window = list(closes[offset:offset + length])
    slope = tse.theil_sen_slope(window, lib_path=H.LIB_PATH)
    mann_kendall = tse.mann_kendall_s(window, lib_path=H.LIB_PATH)

    # The interval for the mean is built on the Student distribution and takes the tick range
    # itself, naming the field as the projection above did.
    band = tse.confidence_interval(
        bars, "ohlcv", tse.TickField.OHLCV_CLOSE, tse.ConfidenceLevel.P95, lib_path=H.LIB_PATH
    )

    # A correlogram is an array rather than a number: one value per lag, lag zero included,
    # where the value is always one.
    correlogram = tse.acf(window, 5, lib_path=H.LIB_PATH)

    print("n={} mean={:.4f} sd={:.4f} median={:.4f} q90={:.4f} iqr={:.4f}".format(
        moments.n, moments.mean, moments.sd, median, q90, iqr))
    print("mad={:.4f} qn={:.4f} slope60={:.6f} mannKendall60={} band95=[{:.4f};{:.4f}] acf1={:.4f}".format(
        mad, qn, slope, mann_kendall, band.lower, band.upper, correlogram[1]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
