#include "Layout/AdaptiveInterline.h"

#include <iostream>
#include <stdexcept>

using namespace digitalkhatt::layout;

namespace {
void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

auto solve(std::vector<int> clearances, int limit = 150) {
  InterlineOptions opt;
  opt.enabled = true;
  opt.exceptionalLimit = limit;
  auto result = balanceIntervals(static_cast<int>(clearances.size()), opt,
      [&](int i, int delta) { return clearances.at(i) + delta; });
  int sum = 0;
  for (size_t i = 0; i < result.size(); ++i) {
    const auto& change = result[i];
    sum += change.delta;
    require(std::abs(change.delta) <= limit, "Exceeded exceptional limit");
    require(change.belowMinimum == (clearances[i] + change.delta < 15), "Wrong residual flag");
    require(clearances[i] < 15 || !change.belowMinimum, "Created a new collision");
  }
  require(sum == 0, "Moved last baseline");
  return result;
}
}

int main() {
  try {
    require(solve({120, 100})[0].delta == 0, "Clear intervals must stay fixed");
    require(solve({-15})[0].belowMinimum, "No spare space between locked endpoints");
    auto optical = solve({300, 40, 300});
    require(optical[1].delta == 35 && std::abs(optical[0].delta - optical[2].delta) == 1,
            "Share the preferred adjustment evenly");
    require(solve({200, -5, 200})[1].delta == 70, "Normal limit on optical improvement");
    require(solve({40, -5})[1].delta == 20, "Use available space for hard clearance");
    require(solve({19, -5})[0].delta == 0, "Roll back an unfunded transfer");
    auto multiple = solve({-60, 500, -80, 500});
    require(!multiple[0].belowMinimum && !multiple[2].belowMinimum, "Repair multiple intervals");
    auto strict = solve({500, -229, 500});
    require(strict[1].delta == 150 && strict[1].belowMinimum, "Report an unresolved overlap");
    auto extended = solve({500, -229, 500}, 250);
    require(extended[1].delta == 244 && !extended[1].belowMinimum, "Only use necessary extra space");
    auto curved = balanceIntervals(2, {}, [](int i, int d) {
      return i ? 300 + d : -2 - std::abs(d - 130);
    });
    require(curved[0].delta == 130 && curved[0].belowMinimum, "Retain the best feasible gap");
  } catch (const std::exception& ex) {
    std::cerr << ex.what() << '\n';
    return 1;
  }
}
