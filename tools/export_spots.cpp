// Samples hands from the PokerCFR blueprint and writes sixth- and seventh-street spots, with both players'
// ranges from the blueprint (Bayes on their actions), in a format both solvers can read.
//
//   export_spots --strategy ../PokerCFR/strategies/razz_v2_11B.mccfr --data ../PokerCFR/data
//                --sixth 10 --seventh 10 --seed 1 --out spots/set1.json
//
// Seats: seat 0 is the player who acts first on the spot's street (both solvers then agree on the order).
// Range weights are the blueprint likelihoods of each pair of down cards (per physical combination).
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "MCCFR.h"
#include "RazzFullMCCFR.h"

using Game = RAZZ::RazzFullGame;
using Solver = MCCFR::Solver<Game>;

namespace {
std::map<std::string, std::string> parse(int argc, char ** argv) {
  std::map<std::string, std::string> o;
  for(int i = 1; i + 1 < argc; i += 2) o[std::string(argv[i]).substr(2)] = argv[i + 1];
  return o;
}
std::string get(const std::map<std::string, std::string> & o, const std::string & k, const std::string & d) {
  auto it = o.find(k); return it == o.end() ? d : it->second;
}
const char * RANKS = "A23456789TJQK";

struct Decision { Game::State before; int action; };

// Likelihood of player p's actions so far for every pair of down-card ranks (91, a <= b)
std::vector<double> likelihoods(const Game & game, const Solver & solver, const std::vector<Decision> & history, int p) {
  std::vector<double> L(91, 1.0);
  int k = 0;
  for(int a = 0; a < 13; a++) for(int b = a; b < 13; b++, k++) {
    double l = 1;
    for(const auto & d : history) {
      if(game.current_player(d.before) != p) continue;
      Game::State s = d.before;
      s.card[7 * p] = uint8_t(a);            // suits do not matter after the bring-in (decided by upcards)
      s.card[7 * p + 1] = uint8_t(b + 13);
      game.update_card_keys(s);
      const int na = game.num_actions(s);
      l *= solver.average_strategy(game.infoset(s), na)[size_t(d.action)];
      if(l == 0) break;
    }
    L[size_t(k)] = l;
  }
  return L;
}

std::string history_string(const Game & game, const std::vector<Decision> & h) {
  std::string out;
  int street = 3;
  for(const auto & d : h) {
    if(d.before.street != street) { out += '|'; street = d.before.street; }
    out += game.action_char(d.before, d.action);
  }
  return out;
}
}

int main(int argc, char ** argv) {
  const auto opt = parse(argc, argv);
  const std::string data = get(opt, "data", "../PokerCFR/data");
  RAZZ::RazzFullParams params;   // ante 0.2, bring-in 0.3, bets 1/2, cap 4 (PokerCFR's defaults)
  const auto equity4 = RAZZ::EquityTable4v2::LoadOrCompute(data + "/razz4_equity.bin");
  const auto late = RAZZ::LateEquityTable::LoadOrCompute(data + "/razz_late_equity.bin");
  Game game(params, equity4, late, RAZZ::RazzAbstraction::named(get(opt, "abstraction", "v2")));
  Solver solver(game);
  solver.load(get(opt, "strategy", "../PokerCFR/strategies/razz_v2_11B.mccfr"));
  std::cerr << "Loaded the blueprint (" << solver.iterations() << " iterations)\n";

  int want[8] = {0, 0, 0, 0, 0, 0, std::stoi(get(opt, "sixth", "10")), std::stoi(get(opt, "seventh", "10"))};
  std::mt19937_64 rng(std::stoull(get(opt, "seed", "1")));
  std::ostringstream js;
  js << std::setprecision(17) << "{\"source\":\"PokerCFR blueprint v2\",\"units\":\"small bets\",\"spots\":[";
  bool first_spot = true;
  int hands = 0;
  while(want[6] > 0 or want[7] > 0) {
    hands++;
    Game::State s = game.deal(rng);
    std::vector<Decision> history;
    // Which street this hand is used for: alternate so that a hand gives one spot at most
    const int target = want[6] > 0 and (want[7] == 0 or hands % 2) ? 6 : 7;
    while(not game.is_terminal(s) and s.street < target) {
      const int na = game.num_actions(s);
      const auto st = solver.average_strategy(game.infoset(s), na);
      std::discrete_distribution<int> pick(st.begin(), st.end());
      const int a = pick(rng);
      history.push_back({s, a});
      game.apply(s, a);
    }
    if(game.is_terminal(s) or s.street != target) continue;
    want[target]--;
    const int f = s.first;
    std::array<std::vector<double>, 2> L;
    for(int p = 0; p < 2; p++) L[p] = likelihoods(game, solver, history, p);
    if(not first_spot) js << ",";
    first_spot = false;
    js << "{\"street\":" << target << ",\"hand\":" << hands << ",\"line\":\"" << history_string(game, history) << "\",";
    js << "\"contribution\":" << s.c[0] << ",\"boards\":[";
    for(int seat = 0; seat < 2; seat++) {
      const int p = seat == 0 ? f : 1 - f;
      js << (seat ? ",\"" : "\"");
      for(int k = 2; k < 6; k++) js << RANKS[Game::rank(s.card[7 * p + k])];
      js << "\"";
    }
    js << "],\"actual\":[";
    for(int seat = 0; seat < 2; seat++) {
      const int p = seat == 0 ? f : 1 - f;
      js << (seat ? ",\"" : "\"") << RANKS[Game::rank(s.card[7 * p])] << RANKS[Game::rank(s.card[7 * p + 1])];
      if(target == 7) js << RANKS[Game::rank(s.card[7 * p + 6])];
      js << "\"";
    }
    js << "],\"likelihood\":[";
    for(int seat = 0; seat < 2; seat++) {
      const int p = seat == 0 ? f : 1 - f;
      js << (seat ? ",[" : "[");
      for(size_t k = 0; k < 91; k++) js << (k ? "," : "") << L[size_t(p)][k];
      js << "]";
    }
    js << "]}";
    std::cerr << "spot " << (target == 6 ? "6th" : "7th") << " from hand " << hands << ": " << history_string(game, history) << "\n";
  }
  js << "]}\n";
  std::ofstream(get(opt, "out", "spots.json")) << js.str();
  return 0;
}
