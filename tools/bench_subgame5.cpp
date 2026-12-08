// The batched FifthStreetSubgame (PokerCFR razz/RazzSubgame5.h) against the first, recursive version
// (RazzSubgame5Ref.h): the same values and strategies, and the time per iteration.
#include <chrono>
#include <iostream>
#include <random>
#include "RazzSubgame5.h"
#include "RazzSubgame5Ref.h"
using namespace RAZZ;
using Clock = std::chrono::steady_clock;
int main(int argc, char ** argv) {
  const int iters = argc > 1 ? std::stoi(argv[1]) : 10, threads = argc > 2 ? std::stoi(argv[2]) : 1;
  RazzFullParams params;
  const auto later = StreetGraph::Build(false, params.cap);
  std::mt19937_64 rng(3);
  std::uniform_real_distribution<double> U(0, 1);
  for(double zeros : {0.4, 0.0}) {
    std::array<std::vector<double>, 2> L{std::vector<double>(91), std::vector<double>(91)};
    for(auto & l : L) for(auto & x : l) x = U(rng) < zeros ? 0.0 : U(rng);
    FifthStreetSubgame::Spot S; S.ups = {{{11, 8, 3}, {0, 12, 2}}}; S.contribution = 2.2;
    FifthStreetSubgameRef::Spot R; R.ups = S.ups; R.contribution = S.contribution;
    FifthStreetSubgame a(params, later, S, L); a.threads = threads;
    FifthStreetSubgameRef b(params, later, R, L); b.threads = threads;
    std::cout << "ranges " << a.range(0).size() << " x " << a.range(1).size() << ": uniform value " << a.value_now() << " / " << b.value_now() << "\n";
    auto t0 = Clock::now(); a.solve(iters); const double ta = std::chrono::duration<double>(Clock::now() - t0).count();
    t0 = Clock::now(); b.solve(iters); const double tb = std::chrono::duration<double>(Clock::now() - t0).count();
    double d = 0, pa[3], pb[3];
    for(size_t t = 0; t < a.nodes5().size(); t++) if(a.nodes5()[t].actor >= 0)
      for(const auto & q : a.range(a.nodes5()[t].actor)) { a.strategy5(int(t), q.k, pa); b.strategy5(int(t), q.k, pb); for(size_t k = 0; k < a.nodes5()[t].actions.size(); k++) d = std::max(d, std::abs(pa[k] - pb[k])); }
    std::cout << "  after " << iters << " iterations: value " << a.value_now() << " / " << b.value_now() << ", largest fifth-street strategy difference " << d
              << "; " << ta / iters * 1000 << " ms / " << tb / iters * 1000 << " ms per iteration (" << tb / ta << "x faster)\n";
  }
}
