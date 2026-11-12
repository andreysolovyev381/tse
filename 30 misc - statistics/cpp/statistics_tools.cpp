#include "tse_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <utility>
#include <vector>

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	std::vector<tse::OhlcvTick> const bars {helpers::loadAapl()};

	// The statistics surface works over flat arrays of doubles, so one field of the bar is
	// projected out of the records first. Everything after this line is plain numbers.
	std::vector<double> const closes {tse::extract(bars, tse::TickField::ohlcvClose)};

	// One pass fills the whole family of moments; the named calls answer one measure each.
	// Each of them may legitimately have no answer, which is why they return an optional
	// rather than a number: an empty sample has no mean, and a zero-mean one has no variation.
	std::optional<tse::StatMoments> const moments {tse::moments(closes)};
	std::optional<double> const median {tse::median(closes)};
	std::optional<double> const q90 {tse::quantile(closes, 0.9)};
	std::optional<double> const iqr {tse::interquartileRange(closes)};

	// Robust measures of scale barely move when a few observations do, which is what makes them
	// worth having next to the standard deviation rather than instead of it.
	std::optional<double> const mad {tse::medianAbsoluteDeviation(closes)};
	std::optional<double> const qn {tse::rousseeuwCrouxQn(closes)};

	// The two trend tests assume nothing about the shape of the series, but the Theil-Sen slope
	// is quadratic in the number of observations, so it is asked over the last sixty days only.
	std::pair<std::size_t, std::size_t> const lastQuarter {tse::tail(bars, 60u)};
	std::vector<double> const window
	{
		closes.begin() + static_cast<std::ptrdiff_t>(lastQuarter.first),
		closes.begin() + static_cast<std::ptrdiff_t>(lastQuarter.first + lastQuarter.second)
	};
	std::optional<double> const slope {tse::theilSenSlope(window)};
	std::optional<std::int64_t> const mannKendall {tse::mannKendallS(window)};

	// The interval for the mean is built on the Student distribution and takes the tick range
	// itself, naming the field as the projection above did.
	std::optional<tse::Interval> const band
		{tse::confidenceInterval(bars, tse::TickField::ohlcvClose, tse::ConfidenceLevel::P95)};

	// A correlogram is an array rather than a number: one value per lag, lag zero included,
	// where the value is always one.
	std::vector<double> const correlogram {tse::acf(window, 5u)};

	std::printf
	(
		"n=%llu mean=%.4f sd=%.4f median=%.4f q90=%.4f iqr=%.4f\n",
		static_cast<unsigned long long>(moments.value().n),
		moments.value().mean,
		moments.value().sd,
		median.value(),
		q90.value(),
		iqr.value()
	);
	std::printf
	(
		"mad=%.4f qn=%.4f slope60=%.6f mannKendall60=%lld band95=[%.4f;%.4f] acf1=%.4f\n",
		mad.value(),
		qn.value(),
		slope.value(),
		static_cast<long long>(mannKendall.value()),
		band.value().lower,
		band.value().upper,
		correlogram[1]
	);
	return 0;
}
