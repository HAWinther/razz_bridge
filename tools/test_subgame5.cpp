// Checks RazzSubgame5.h: (1) its expected value under uniform play against a simulation with real cards;
// (2) solving: the fifth-street strategy settles and the value is stable; time per iteration.
#include <chrono>
#include <iostream>
#include <random>
#include "RazzSubgame5.h"

using namespace RAZZ;
int main(int argc, char ** argv) {
  RazzFullParams params;
  const auto later = StreetGraph::Build(false, params.cap);
  FifthStreetSubgame::Spot S;
  S.ups = {{{11, 8, 3}, {0, 12, 2}}};   // Q94 vs AK3
  S.contribution = 2.2; S.first = 0; S.bring_in = 0;
  std::mt19937_64 rng(3);
  std::array<std::vector<double>, 2> L{std::vector<double>(91), std::vector<double>(91)};
  std::uniform_real_distribution<double> U(0, 1);
  for(int p = 0; p < 2; p++) for(auto & x : L[size_t(p)]) x = U(rng) < 0.4 ? 0.0 : U(rng);
  FifthStreetSubgame sg(params, later, S, L);
  std::cout << sg.num_lines() << " fifth-street lines, " << sg.num_contexts() << " pairs of sixth cards\n";
  const double exact = sg.value_now();

  // Simulation: deal the down pairs by likelihood x card combinations (rejection), the rest uniformly
  // from the deck, play uniformly random actions, no seventh-street betting.
  const auto & H = EVALUATORS::GetRankCountHash();
  const auto & low7 = SevenCardLowTable();
  double sum = 0, sum2 = 0;
  const int N = std::stoi(argc > 1 ? argv[1] : "3000000");
  double maxL[2] = {0, 0};
  for(int p = 0; p < 2; p++) for(double x : L[size_t(p)]) maxL[p] = std::max(maxL[p], x);
  int pi[13][13]; { int k = 0; for(int a = 0; a < 13; a++) for(int b = a; b < 13; b++, k++) pi[a][b] = pi[b][a] = k; }
  for(int it = 0; it < N; ) {
    std::array<int, 52> deck; for(int i = 0; i < 52; i++) deck[size_t(i)] = i;
    std::array<int, 13> used{};
    // remove the upcards (by rank, any suits)
    std::vector<int> d;
    std::array<int, 13> up{}; for(int p = 0; p < 2; p++) for(int r : S.ups[size_t(p)]) up[size_t(r)]++;
    for(int c = 0; c < 52; c++) { const int r = c % 13; if(used[size_t(r)] < up[size_t(r)]) { used[size_t(r)]++; continue; } d.push_back(c); }
    std::shuffle(d.begin(), d.end(), rng);
    // d[0..1] player 0's down cards, d[2..3] player 1's, d[4], d[5] sixth cards, d[6], d[7] seventh cards
    bool ok = true;
    for(int p = 0; p < 2; p++) { const double l = L[size_t(p)][size_t(pi[d[size_t(2 * p)] % 13][d[size_t(2 * p + 1)] % 13])]; if(U(rng) * maxL[p] >= l) ok = false; }
    if(not ok) continue;
    it++;
    // betting: uniformly random through fifth and sixth street
    double c[2] = {S.contribution, S.contribution};
    int folder = -1;
    for(int street = 5; street <= 6 and folder < 0; street++) {
      int first = S.first;
      if(street == 6) {
        auto key = [&](int p) { std::array<int, 13> cnt{}; int maxc = 0; for(int r : S.ups[size_t(p)]) maxc = std::max(maxc, ++cnt[size_t(r)]); maxc = std::max(maxc, ++cnt[size_t(d[size_t(4 + p)] % 13)]);
          int distinct = 0; for(int x : cnt) distinct += x > 0; long long v = (4 - distinct) * 10 + maxc;
          for(int cc = 4; cc >= 1; cc--) for(int r = 12; r >= 0; r--) if(cnt[size_t(r)] == cc) v = v * 14 + r + 1; for(int k = distinct; k < 4; k++) v *= 14; return v; };
        const long long k0 = key(0), k1 = key(1);
        first = k0 != k1 ? (k0 < k1 ? 0 : 1) : 1 - S.bring_in;
      }
      int g = 0;
      while(true) {
        const auto & nd = later.nodes[size_t(g)];
        const int actor = nd.actor == 0 ? first : 1 - first;
        const size_t a = size_t(rng() % nd.actions.size());
        const char ch = nd.actions[a];
        const double top = std::max(c[0], c[1]);
        if(ch == 'f') { folder = actor; break; }
        if(ch == 'b' or ch == 'r') c[actor] = top + params.big_bet;
        if(ch == 'c') c[actor] = top;
        if(nd.next[a] < 0) break;
        g = nd.next[a];
      }
    }
    double u0;
    if(folder >= 0) u0 = folder == 0 ? -c[0] : c[1];
    else {
      uint32_t lo[2];
      for(int p = 0; p < 2; p++) {
        std::array<uint8_t, 13> all{};
        for(int r : S.ups[size_t(p)]) all[size_t(r)]++;
        all[size_t(d[size_t(2 * p)] % 13)]++; all[size_t(d[size_t(2 * p + 1)] % 13)]++; all[size_t(d[size_t(4 + p)] % 13)]++; all[size_t(d[size_t(6 + p)] % 13)]++;
        lo[p] = low7[H.hash(all, 7)];
      }
      u0 = lo[0] < lo[1] ? c[1] : lo[0] > lo[1] ? -c[0] : 0.0;
    }
    sum += u0; sum2 += u0 * u0;
  }
  const double mean = sum / N, se = std::sqrt((sum2 / N - mean * mean) / N);
  std::cout << "uniform play, player 0's value: exact " << exact << ", simulation " << mean << " +- " << se << " (" << std::abs(exact - mean) / se << " standard errors)\n";

  for(int T : {1, 2}) {
    FifthStreetSubgame s2(params, later, S, L);
    s2.threads = T;
    auto t0 = std::chrono::steady_clock::now();
    s2.solve(20);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << T << " thread(s): " << sec / 20 * 1000 << " ms per iteration; value after 20 iterations " << s2.value_now() << "\n";
  }
}
