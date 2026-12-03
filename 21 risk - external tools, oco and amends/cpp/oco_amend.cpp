#include "tse_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

	std::string const symbol {"Symbol_1_Close"};

	std::map<std::string, tse::Contract> declaredContracts;

	inline auto const recordContract = [](std::string const& contractSymbol, tse::Contract contract) -> void
	{
		declaredContracts.insert_or_assign(contractSymbol, std::move(contract));
	};

	inline auto const contractOf = [](std::string const& contractSymbol) -> tse::Contract const&
	{
		return declaredContracts.at(contractSymbol);
	};


	// The two moments of the story: at the first one the robot puts an order on the book,
	// at the second one it changes its mind about that order.
	std::int64_t constexpr enterCheckPoint {1000000000LL};
	std::int64_t constexpr amendCheckPoint {2000000000LL};
	std::int64_t constexpr hugeCoolDown {1000000000000000LL};

	tse::TradeInputProcessor priceProcessor()
	{
		return []
		(
			tse::Storage const& storage,
			TseContractHandle,
			tse::TradeTick const& tick
		) -> bool
		{
			storage.push(helpers::priceValue(tick.price));
			return true;
		};
	}

	struct Rig final {
		tse::Account account;
		tse::Market market;
	};

	Rig makeRig
	(
		std::string label,
		std::string fireLabel
	)
	{
		tse::Account account {std::move(label), tse::StorageRegime::mem, "USD"};
		tse::Market market {"price", tse::MdType::trade, "USD"};
		account.createSimulator("sim", helpers::simulatorConfig(), 64, -1);
		recordContract(symbol, tse::Contract {symbol, 1, tse::Instrument::equity, tse::Underlying::undefined, tse::Venue::undefined, 100000, "USD"});
		account.addInputTrade("Px", 2, tse::Duration::nanoseconds, priceProcessor(), market, {contractOf(symbol)});
		account.addPatternTimestamp("EnterAt", tse::Duration::nanoseconds, {"Px"}, enterCheckPoint, hugeCoolDown);
		account.addPatternTimestamp(std::move(fireLabel), tse::Duration::nanoseconds, {"Px"}, amendCheckPoint, hugeCoolDown);
		return Rig {std::move(account), std::move(market)};
	}

	void pushPrice
	(
		tse::Market const& market,
		std::int64_t const tsNanoseconds,
		tse::Price const price
	)
	{
		market.pushTrade(contractOf(symbol), tse::TradeTick {tsNanoseconds, price, 1.0, tse::Side::trade});
	}

	enum class AmendKind {
		cancel,
		modify,
		replace
	};

	double runAmendScenario
	(
		std::string label,
		AmendKind const kind
	)
	{
		Rig rig {makeRig(std::move(label), "AmendAt")};
		rig.account.addRuleMarket
		(
			"Enter", tse::RuleType::entry,
			tse::RuleParams
			{
				tse::QuantityMode::fixed, 10.0,
				tse::PriceType::limit, tse::Price {99, 0}, 0.0, 0.0,
				tse::Side::long_, tse::Side::neutral, tse::Tif::day, 10
			},
			"EnterAt", contractOf(symbol)
		);
		// Three ways to change your mind about an order already resting at the venue: withdraw it,
		// shrink it, or pull it and post a fresh one at a different price.
		if (kind == AmendKind::cancel) {
			rig.account.addRuleCancel("Amend", contractOf(symbol), 10.0, tse::Price {10, 0}, "AmendAt");
		}
		if (kind == AmendKind::modify) {
			rig.account.addRuleModify("Amend", contractOf(symbol), 4.0, tse::Price {99, 0}, "AmendAt");
		}
		if (kind == AmendKind::replace) {
			rig.account.addRuleReplace("Amend", contractOf(symbol), 4.0, tse::Price {98, 0}, "AmendAt");
		}
		rig.account.addRobot("AmendRobot", {"Enter", "Amend"});
		rig.account.start("AmendRobot");

		pushPrice(rig.market, enterCheckPoint, tse::Price {100, 0});
		pushPrice(rig.market, amendCheckPoint, tse::Price {100, 0});
		return rig.account.getPositionState(contractOf(symbol)).combinedQuantity;
	}

	tse::Summary runOcoScenario()
	{
		Rig rig {makeRig("RiskManagementExternalTools OcoPair", "OcoAt")};
		rig.account.addRuleMarket("Enter", tse::RuleType::entry, helpers::entryParams(100.0), "EnterAt", contractOf(symbol));
		// Stop and target left resting at the venue as one pair: whichever is hit first cancels
		// the other, so the position can never be closed twice.
		rig.account.addRuleOco
		(
			"OCO", contractOf(symbol),
			tse::VenueRiskSpec
			{
				tse::VenueRiskLeg {true, 0, 0.02},
				tse::VenueRiskLeg {true, 0, 0.03},
				tse::Tif::gtc
			},
			"OcoAt"
		);
		rig.account.addRobot("OcoRobot", {"Enter", "OCO"});
		rig.account.start("OcoRobot");

		pushPrice(rig.market, enterCheckPoint, tse::Price {100, 0});
		pushPrice(rig.market, 1200000000LL, tse::Price {100, 0});
		pushPrice(rig.market, amendCheckPoint, tse::Price {100, 0});
		pushPrice(rig.market, 3000000000LL, tse::Price {97, 0});
		pushPrice(rig.market, 4000000000LL, tse::Price {97, 0});

		return rig.account.getSummary();
	}

}

int main()
{
	tse::setLogLevel(tse::LogLevel::none);

	double const afterCancel {runAmendScenario("RiskManagementExternalTools AmendCancel", AmendKind::cancel)};
	double const afterModify {runAmendScenario("RiskManagementExternalTools AmendModify", AmendKind::modify)};
	double const afterReplace {runAmendScenario("RiskManagementExternalTools AmendReplace", AmendKind::replace)};
	tse::Summary const oco {runOcoScenario()};

	std::printf
	(
		"oco_amend: afterCancel=%.1f afterModify=%.1f afterReplace=%.1f ocoNetProfit=%.2f ocoTrades=%lld\n",
		afterCancel, afterModify, afterReplace, oco.totalNetProfit, static_cast<long long>(oco.totalNumberOfTrades)
	);
	return 0;
}
