#include "tse_helpers.hpp"

#include <cstdio>
#include <vector>

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	tse::Contract const tsla {"TSLA", 1, tse::Instrument::equity, tse::Underlying::equity, tse::Venue::NASDAQ, 100000, "USD"};

	// A client who already holds a position hands it to the account at creation: seeding
	// lets the work start from an accumulated position, with no trade and no journal row.
	// The engine treats a seeded position as a real one, so a closing or reducing rule passes.
	std::vector<tse::SeededPosition> const seeds
	{
		tse::SeededPosition
		{
			tsla.handle(), 10.0, tse::Price {100, 0}, 1000000000LL, tse::Price {110, 0}, 2000000000LL, tse::Side::long_
		}
	};
	tse::Account account {"SeededPosition", tse::StorageRegime::mem, "USD", -1, seeds};

	tse::PositionState const state {account.getPositionState(tsla)};
	std::printf
	(
		"seededQuantity=%.1f seededSide=%d acquisitionPrice=%.4f marketPrice=%.4f journalRows=%zu\n",
		state.realizedQuantity,
		static_cast<int>(state.realizedSide),
		helpers::priceValue(state.acquisitionPrice),
		helpers::priceValue(state.marketPrice),
		account.getTrades().size()
	);
	return 0;
}
