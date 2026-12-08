// Checks the fast sixth-street solver (RankRemovalKernel) against PokerCFR's original on the phase-0 spots:
// the same values and exploitability after the same iterations, and the time per iteration.
//   bench_subgame6 spots/set1.json [iterations] [threads]
#include <chrono>
#include <fstream>
#include <iostream>
#include "json.hpp"
#include "RazzSubgame6.h"
#include "RazzSubgame6Fast.h"
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
static double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

int main(int argc, char ** argv) {
  const json in = json::parse(std::ifstream(argv[1]));
  const int iterations = argc > 2 ? std::stoi(argv[2]) : 200;
  const int threads = argc > 3 ? std::stoi(argv[3]) : 1;
  RAZZ::RazzFullParams params;
  const auto later = RAZZ::StreetGraph::Build(false, params.cap);
  double exact_worst = 0, worst = 0, t_old = 0, t_new = 0;
  int k = 0;
  for(const auto & spot : in["spots"]) {
    const int idx = k++;
    if(spot["street"] != 6) continue;
    std::array<std::vector<double>, 2> L;
    for(int p = 0; p < 2; p++) {
      L[p] = spot["likelihood"][p].get<std::vector<double>>();
      const double mx = *std::max_element(L[p].begin(), L[p].end());
      for(double & x : L[p]) { x /= mx; if(x < 1e-9) x = 0; }
    }
    RAZZ::SixthStreetSubgame::Spot S;
    for(int p = 0; p < 2; p++) for(int i = 0; i < 4; i++) S.ups[size_t(p)][size_t(i)] = int(std::string("A23456789TJQK").find(spot["boards"][p].get<std::string>()[size_t(i)]));
    S.contribution = std::round(10 * spot["contribution"].get<double>()) / 10;
    RAZZ::SixthStreetSubgameFast::Spot F;
    F.ups = S.ups; F.contribution = S.contribution; F.first = 0;
    auto t0 = Clock::now();
    RAZZ::SixthStreetSubgame a(params, later, S, L, 0.0);
    a.solve(iterations);
    const auto ra = a.evaluate(a.average());
    const double ta = since(t0);
    t0 = Clock::now();
    RAZZ::SixthStreetSubgameFast b(params, later, F, L, 0.0);
    b.threads = threads;
    b.solve(iterations);
    const auto rb = b.evaluate(b.average());
    const double tb = since(t0);
    // The same strategy evaluated by both: only rounding may differ
    const auto rc = b.evaluate(a.average());
    exact_worst = std::max({exact_worst, std::abs(ra.value - rc.value), std::abs(ra.exploitability - rc.exploitability)});
    const double d = std::max(std::abs(ra.value - rb.value), std::abs(ra.exploitability - rb.exploitability));
    worst = std::max(worst, d);
    t_old += ta; t_new += tb;
    std::cout << "spot " << idx << ": value " << ra.value << " / " << rb.value << ", exploitability " << ra.exploitability << " / " << rb.exploitability
              << ", difference " << d << "; " << ta << " s / " << tb << " s (" << ta / tb << "x)\n";
  }
  std::cout << "same strategy, both solvers' evaluation: largest difference " << exact_worst << "\n";
  std::cout << "after solving separately: largest difference " << worst << "; total " << t_old << " s / " << t_new << " s (" << t_old / t_new << "x faster)\n";
}
