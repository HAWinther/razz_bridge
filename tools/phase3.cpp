// Phase 3 (built on phase1.cpp): safe against unsafe re-solving of sixth and seventh street.
//
// For hands sampled from the blueprint that reach fifth street, both players' ranges come from the blueprint
// (Bayes on their 3rd/4th-street actions). The Razz Spot Solver's engine (included unchanged from
// ~/Claude/razz/engine) builds the exact fifth-to-seventh-street game for those ranges, and measures with exact
// best responses:
//   blueprint  the blueprint playing 5th, 6th and 7th street
//   resolved   the blueprint on 5th street, then 6th and 7th street re-solved for the actual ranges, for every
//              5th-street line and sixth-street cards (what the browser pages do; --resolve-iterations, as the
//              pages: 40), with the Spot Solver's sixth-street subtree solver
//   exact      (optional, --exact-iterations) the whole game from 5th street solved; slow at full ranges
// Exploitability = half the sum of the two best responses' gains, in small bets per hand reaching 5th street.
//
//   phase1 --web ../PokerCFR/web/data/strategy --data ../PokerCFR/data --spots 10 --seed 1
//          --resolve-iterations 40 --exact-iterations 0 --threads 2 --out results/phase1.json
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <atomic>
#include <thread>

#include "rank_fifth.h"
#include "blueprint.h"
#include "RazzSubgame5.h"
#include "RazzSubgame6.h"

using Game = RAZZ::RazzFullGame;
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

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
constexpr int SCALE = 10;   // the Spot Solver's chips per small bet
double seconds_since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

struct Decision { Game::State before; int action; };

std::vector<double> likelihoods(const Game & game, const Blueprint & bp, const std::vector<Decision> & history, int p) {
  std::vector<double> L(91, 1.0);
  int k = 0;
  for(int a = 0; a < 13; a++) for(int b = a; b < 13; b++, k++) {
    double l = 1;
    for(const auto & d : history) {
      if(game.current_player(d.before) != p) continue;
      Game::State s = d.before;
      s.card[7 * p] = uint8_t(a);
      s.card[7 * p + 1] = uint8_t(b + 13);
      game.update_card_keys(s);
      l *= bp.probabilities(s)[size_t(d.action)];
      if(l == 0) break;
    }
    L[size_t(k)] = l;
  }
  return L;
}

char action_char(const std::string & a) {
  if(a == "check") return 'k';
  if(a == "bet") return 'b';
  if(a == "call") return 'c';
  if(a == "fold") return 'f';
  if(a == "raise") return 'r';
  throw std::runtime_error("Unexpected action " + a);
}
// The Spot Solver's history "5:0:bet;5:1:call;" -> per street the action characters, and the players
struct Parsed { std::map<int, std::string> line; std::map<int, int> last_aggressor; };
Parsed parse_history(const std::string & h) {
  Parsed out;
  size_t i = 0;
  while(i < h.size()) {
    const size_t j = h.find(';', i);
    const std::string e = h.substr(i, j - i);
    const int street = e[0] - '0', player = e[2] - '0';
    const char c = action_char(e.substr(4));
    out.line[street] += c;
    if(c == 'b' or c == 'r') out.last_aggressor[street] = player;
    i = j + 1;
  }
  return out;
}

int graph_node(const RAZZ::StreetGraph & g, const std::string & seq) {
  int node = 0;
  for(char c : seq) {
    const auto & n = g.nodes[size_t(node)];
    const auto k = n.actions.find(c);
    if(k == std::string::npos or n.next[k] < 0) throw std::runtime_error("No PokerCFR node for " + seq);
    node = n.next[k];
  }
  return node;
}
}

int main(int argc, char ** argv) {
  const auto opt = parse(argc, argv);
  const std::string data = get(opt, "data", "../PokerCFR/data");
  RAZZ::RazzFullParams params;
  const auto equity4 = RAZZ::EquityTable4v2::LoadOrCompute(data + "/razz4_equity.bin");
  const auto late = RAZZ::LateEquityTable::LoadOrCompute(data + "/razz_late_equity.bin");
  const Game game(params, equity4, late, RAZZ::RazzAbstraction::named("v2"));
  const Blueprint bp(game, get(opt, "web", "../PokerCFR/web/data/strategy"));
  const auto & later = game.graph(5);
  std::cerr << "Blueprint loaded\n";

  const int nspots = std::stoi(get(opt, "spots", "10"));
  const int skip = std::stoi(get(opt, "skip", "0"));
  const bool do_safe_blueprint = get(opt, "safe-blueprint", "1") == "1";
  const int fifth_iterations = std::stoi(get(opt, "fifth-iterations", "25"));
  const bool skip_blueprint_resolve = get(opt, "skip-blueprint-resolve", "0") == "1";
  const int resolve_iterations = std::stoi(get(opt, "resolve-iterations", "40")), exact_iterations = std::stoi(get(opt, "exact-iterations", "0"));
  const int threads = std::stoi(get(opt, "threads", "2"));
  const size_t memory = std::stoul(get(opt, "memory-mb", "6000"));
  std::mt19937_64 rng(std::stoull(get(opt, "seed", "1")));
  json results = json::array();
  int hands = 0, reached[9] = {};
  const std::string out_path = get(opt, "out", "phase1.json");
  while(int(results.size()) < nspots) {
    hands++;
    Game::State s = game.deal(rng);
    std::vector<Decision> history;
    while(not game.is_terminal(s) and s.street < 5) {
      const auto st = bp.probabilities(s);
      std::discrete_distribution<int> pick(st.begin(), st.begin() + game.num_actions(s));
      const int a = pick(rng);
      history.push_back({s, a});
      game.apply(s, a);
    }
    if(game.is_terminal(s)) continue;
    const int f = s.first;                         // seat 0 = PokerCFR player f (acts first on fifth street)
    auto player_of = [f](int seat) { return seat == 0 ? f : 1 - f; };
    std::array<std::vector<double>, 2> L;
    for(int seat = 0; seat < 2; seat++) {
      L[size_t(seat)] = likelihoods(game, bp, history, player_of(seat));
      const double mx = *std::max_element(L[size_t(seat)].begin(), L[size_t(seat)].end());
      for(double & x : L[size_t(seat)]) { x /= mx; if(x < 1e-9) x = 0; }
    }
    // The spot for the Spot Solver
    std::array<std::array<int, 3>, 2> board;
    std::array<int, 13> inventory; inventory.fill(4);
    json boards = json::array(), ranges = json::array();
    for(int seat = 0; seat < 2; seat++) {
      json b = json::array();
      for(int k = 0; k < 3; k++) {
        board[size_t(seat)][size_t(k)] = Game::rank(s.card[size_t(7 * player_of(seat) + 2 + k)]);
        inventory[size_t(board[size_t(seat)][size_t(k)])]--;
        b.push_back(std::string(1, RANKS[board[size_t(seat)][size_t(k)]]));
      }
      boards.push_back(b);
    }
    for(int seat = 0; seat < 2; seat++) {
      json r = json::array();
      int k = 0;
      for(int a = 0; a < 13; a++) for(int b = a; b < 13; b++, k++) {
        const double w = L[size_t(seat)][size_t(k)];
        if(w <= 0 or inventory[size_t(a)] < 1 + (a == b) or inventory[size_t(b)] < 1) continue;
        r.push_back({{"ranks", {std::string(1, RANKS[a]), std::string(1, RANKS[b])}}, {"weight", w}});
      }
      ranges.push_back(r);
    }
    const double contribution = std::round(10 * s.c[0]) / 10;
    const int paid = int(std::lround(SCALE * contribution));
    const json spot = {{"game", "rank-hu-fifth-v1"}, {"boards", boards}, {"ranges", ranges},
                       {"paid", {paid, paid}}, {"bet", 2 * SCALE}, {"bet_cap", 4}};
    std::string line;
    { int street = 3; for(const auto & d : history) { if(d.before.street != street) { line += '|'; street = d.before.street; } line += game.action_char(d.before, d.action); } }
    std::cerr << "spot " << results.size() << " (hand " << hands << "): " << boards.dump() << " " << line << " contribution " << contribution << "\n";

    if(int(results.size()) < skip) {   // reproduce the sampling of an earlier run without solving again
      results.push_back({{"hand", hands}, {"skipped", true}});
      continue;
    }
    const auto t0 = Clock::now();
    razz::RankFifthSolver solver(spot, "dcfr", memory, 200000000, [] {}, false, true);
    solver.set_threads(1);
    solver.set_player_updates("alternating");
    solver.set_update_mode("serial", memory, false);
    // The blueprint as a policy of the Spot Solver's game
    const int initiative5 = s.initiative < 0 ? -1 : (s.initiative == f ? 0 : 1);   // last aggressor on 4th street (seat)
    auto blueprint_policy = [&](const razz::RankFifthSolver::Block & b) {
      const auto & t = solver.node(b.context, b.node);
      const size_t na = t.actions.size();
      const Parsed h = parse_history(t.history);
      Game::State x = s;   // a template: street, node, first, initiative, street start
      x.street = uint8_t(t.street);
      x.node = int8_t(graph_node(later, h.line.count(t.street) ? h.line.at(t.street) : ""));
      x.first = int8_t(t.street == 5 ? 0 : solver.contexts[size_t(b.context)].shape);
      int init = initiative5;
      if(t.street > 5) init = h.last_aggressor.count(t.street - 1) ? h.last_aggressor.at(t.street - 1) : -1;
      x.initiative = int8_t(init);
      double start = contribution;
      for(int st = 5; st < t.street; st++) if(h.line.count(st)) for(char c : h.line.at(st)) start += (c == 'b' or c == 'r') ? 2 : 0;
      x.street_start = float(start);
      // Cards: seat q's cards at positions 7q..7q+6 (down, down, up3, up4, up5, up6, down7)
      for(int q = 0; q < 2; q++) {
        x.card[size_t(7 * q)] = uint8_t(26); x.card[size_t(7 * q + 1)] = uint8_t(39);
        for(int k = 0; k < 3; k++) x.card[size_t(7 * q + 2 + k)] = uint8_t(board[size_t(q)][size_t(k)]);
        if(t.street >= 6) x.card[size_t(7 * q + 5)] = uint8_t(solver.contexts[size_t(b.context)].sixth[size_t(q)]);
      }
      if(game.current_player(x) != t.actor) throw std::runtime_error("Acting player differs between the two games");
      std::vector<double> out(b.n * na);
      const int p = t.actor;
      for(size_t hh = 0; hh < b.n; hh++) {
        const razz::RankPrivate & hp = t.street < 7 ? solver.spec.holes[size_t(p)][hh]
                                                    : solver.spec.holes[size_t(p)][size_t(solver.contexts[size_t(b.context)].seventh->types[size_t(p)][hh].hole_index)];
        std::vector<int> pr;
        for(int r = 0; r < 13; r++) for(int c = 0; c < hp.count[size_t(r)]; c++) pr.push_back(r);
        Game::State y = x;
        y.card[size_t(7 * p)] = uint8_t(pr[0]);
        y.card[size_t(7 * p + 1)] = uint8_t(pr[1] + 13);
        if(t.street == 7) y.card[size_t(7 * p + 6)] = uint8_t(solver.contexts[size_t(b.context)].seventh->types[size_t(p)][hh].seventh + 26);
        game.update_card_keys(y);
        const auto pb = bp.probabilities(y);
        for(size_t a = 0; a < na; a++) out[hh * na + a] = pb[a];
      }
      return out;
    };
    // The root information set of the real hand, computed both ways
    {
      Game::State y = s;   // PokerCFR's own state at the start of fifth street
      const int p0 = player_of(0);
      Game::State z = s;
      z.first = 0;
      // rebuild z with seats as players
      for(int q = 0; q < 2; q++) for(int k = 0; k < 7; k++) z.card[size_t(7 * q + k)] = s.card[size_t(7 * player_of(q) + k)];
      z.initiative = int8_t(initiative5);
      game.update_card_keys(z);
      const auto a = bp.probabilities(y), b2 = bp.probabilities(z);
      if(game.current_player(y) != p0 or std::abs(a[0] - b2[0]) > 1e-12 or std::abs(a[1] - b2[1]) > 1e-12)
        throw std::runtime_error("Seat mapping check failed");
    }

    // Fifth street from FifthStreetSubgame (as the C++ tools and the pages play now)
    RAZZ::FifthStreetSubgame::Spot F;
    for(int q = 0; q < 2; q++) for(int k = 0; k < 3; k++) F.ups[size_t(q)][size_t(k)] = board[size_t(q)][size_t(k)];
    F.contribution = contribution; F.first = 0; F.bring_in = s.bring_in == f ? 0 : 1;
    RAZZ::FifthStreetSubgame fifth(params, later, F, L);
    fifth.threads = threads;
    fifth.solve(fifth_iterations);
    auto pair_of_hole = [&](const razz::RankPrivate & hp) { std::vector<int> r2; for(int r = 0; r < 13; r++) for(int c = 0; c < hp.count[size_t(r)]; c++) r2.push_back(r); return std::make_pair(r2[0], r2[1]); };
    auto pidx = [](int a, int b) { if(a > b) std::swap(a, b); return 13 * a - a * (a - 1) / 2 + (b - a); };
    auto fifth_policy = [&](const razz::RankFifthSolver::Block & b) {
      const auto & t = solver.node(b.context, b.node);
      const size_t na = t.actions.size();
      const Parsed h = parse_history(t.history);
      const int node = fifth.node5(h.line.count(5) ? h.line.at(5) : "");
      std::vector<double> out(b.n * na);
      double pr[3];
      for(size_t hh = 0; hh < b.n; hh++) {
        const auto [a, bb] = pair_of_hole(solver.spec.holes[size_t(t.actor)][hh]);
        fifth.strategy5(node, pidx(a, bb), pr);
        for(size_t k = 0; k < na; k++) out[hh * na + k] = pr[k];
      }
      return out;
    };
    // Reach of each hole pair along every fifth-street line under that play
    std::map<size_t, std::array<std::vector<double>, 2>> reach;
    std::function<void(size_t, std::array<std::vector<double>, 2>)> walk5 = [&](size_t id, std::array<std::vector<double>, 2> r) {
      const auto & t = solver.trees[0][id];
      if(t.terminal) return;
      if(t.street == 6) { reach[id] = r; return; }
      const auto & b = solver.block(-1, id);
      const auto pol = fifth_policy(b);
      const size_t na = t.actions.size();
      for(size_t a = 0; a < na; a++) { auto r2 = r; for(size_t h = 0; h < b.n; h++) r2[size_t(t.actor)][h] *= pol[h * na + a]; walk5(t.children[a], r2); }
    };
    walk5(solver.root_node, {std::vector<double>(solver.spec.holes[0].size(), 1.0), std::vector<double>(solver.spec.holes[1].size(), 1.0)});
    // PokerCFR's state at the start of fifth street with seats as players (for the blueprint's information sets)
    Game::State z = s;
    for(int q = 0; q < 2; q++) for(int k = 0; k < 7; k++) z.card[size_t(7 * q + k)] = s.card[size_t(7 * player_of(q) + k)];
    z.first = 0; z.bring_in = int8_t(s.bring_in == f ? 0 : 1); z.initiative = int8_t(initiative5);
    // Every sixth-street root: re-solve unsafe (one solve) or safe (one solve per protected seat), write the
    // solutions into the Spot Solver's average table, measure with its exact best responses
    std::vector<std::pair<size_t, size_t>> jobs;
    for(size_t c = 0; c < solver.contexts.size(); c++) for(auto & [id, r] : reach) jobs.push_back({c, id});
    std::atomic<int> skipped_first{0}, never{0};
    // mode 0: unsafe; 1: safe, the opponent's alternative = its best response to the blueprint; 2: safe, the
    // alternative = its value in the fifth-street solve (both follow that solve's sixth-street strategy and check
    // seventh street down, the fifth-street solve's model): continual re-solving
    auto run = [&](int mode) -> json {
      const bool safe = mode > 0;
      std::fill(solver.average.begin(), solver.average.end(), razz::RankTableReal(0));
      std::atomic<size_t> next{0};
      auto worker = [&]() {
        for(size_t j; (j = next++) < jobs.size(); ) {
          const auto [c, id] = jobs[j];
          const auto & ctx = solver.contexts[c];
          // the hole pairs' likelihoods: the fifth-street ranges times this line's reach
          std::array<std::vector<double>, 2> L91{std::vector<double>(91, 0.0), std::vector<double>(91, 0.0)};
          bool empty = false;
          for(int q = 0; q < 2; q++) {
            double tot = 0;
            for(size_t h = 0; h < solver.spec.holes[size_t(q)].size(); h++) {
              const auto [a, bb] = pair_of_hole(solver.spec.holes[size_t(q)][h]);
              const double w = solver.spec.prior[size_t(q)][h] * reach[id][size_t(q)][h];
              L91[size_t(q)][size_t(pidx(a, bb))] = w; tot += w;
            }
            if(tot <= 0) empty = true;
          }
          if(empty) { never++; continue; }
          // PokerCFR's state at the start of sixth street on this line with these sixth cards
          Game::State g6 = z;
          g6.card[5] = uint8_t(ctx.sixth[0]); g6.card[12] = uint8_t(ctx.sixth[1] + 13);
          game.update_card_keys(g6);
          const Parsed hist = parse_history(solver.trees[0][id].history);
          for(char ch : hist.line.count(5) ? hist.line.at(5) : "") {
            int k = 0; while(game.action_char(g6, k) != ch) k++;
            game.apply(g6, k);
          }
          if(g6.street != 6 or g6.first != ctx.shape) { skipped_first++; continue; }   // a tie broken differently: keep the blueprint
          RAZZ::SixthStreetSubgame::Spot sp;
          for(int q = 0; q < 2; q++) for(int k = 0; k < 4; k++) sp.ups[size_t(q)][size_t(k)] = Game::rank(g6.card[size_t(7 * q + 2 + k)]);
          sp.contribution = g6.c[0]; sp.first = g6.first;
          // PokerCFR states at the subgame's nodes, for the blueprint strategy
          RAZZ::SixthStreetSubgame probe(params, later, sp, L91, 0.0);
          const auto & tree = probe.nodes();
          std::vector<Game::State> at(tree.size(), g6);
          std::vector<std::string> path6(tree.size());
          std::function<void(int, const Game::State &, const std::string &)> states = [&](int t, const Game::State & x, const std::string & pth) {
            at[size_t(t)] = x; path6[size_t(t)] = pth;
            const auto & nd = tree[size_t(t)];
            if(nd.actor < 0) { if(not nd.child.empty()) states(nd.child[0], x, pth + "|"); return; }   // chance: the state already is on seventh street
            for(size_t a = 0; a < nd.actions.size(); a++) {
              Game::State y = x; int k = 0; while(game.action_char(y, k) != nd.actions[a]) k++;
              game.apply(y, k);
              states(nd.child[a], y, pth + nd.actions[a]);
            }
          };
          states(0, g6, "");
          const std::string line5 = hist.line.count(5) ? hist.line.at(5) : "";
          auto bp6 = [&](const RAZZ::SixthStreetSubgame & sg, int pl, int t, int h, double * out) {
            Game::State x = at[size_t(t)];
            const auto & r6 = sg.range6(pl);
            int pair = h, c7 = -1;
            if(x.street == 7) { pair = sg.range7(pl)[size_t(h)].pair; c7 = sg.range7(pl)[size_t(h)].c; }
            x.card[size_t(7 * pl)] = uint8_t(r6[size_t(pair)].a); x.card[size_t(7 * pl + 1)] = uint8_t(r6[size_t(pair)].b + 13);
            if(c7 >= 0) x.card[size_t(7 * pl + 6)] = uint8_t(c7 + 26);
            game.update_card_keys(x);
            if(game.current_player(x) != pl) throw std::runtime_error("phase3: acting player differs");
            const auto p = bp.probabilities(x);
            for(int a = 0; a < game.num_actions(x); a++) out[a] = p[size_t(a)];
          };
          std::array<std::unique_ptr<RAZZ::SixthStreetSubgame>, 2> sol;
          if(not safe) {
            sol[0] = std::make_unique<RAZZ::SixthStreetSubgame>(params, later, sp, L91, 0.0);
            sol[0]->solve(resolve_iterations);
          } else for(int a = 0; a < 2; a++) {
            sol[size_t(a)] = std::make_unique<RAZZ::SixthStreetSubgame>(params, later, sp, L91, 0.0);
            auto & sg = *sol[size_t(a)];
            if(mode == 1) {
              const RAZZ::SixthStreetSubgame::Strategy orig = [&](int pl, int t, int h, double * out) { bp6(sg, pl, t, h, out); };
              sg.set_safe(a, sg.best_response_values(1 - a, orig));
            } else {
              const RAZZ::SixthStreetSubgame::Strategy prev = [&](int pl, int t, int h, double * out) {
                const auto & nd = tree[size_t(t)];
                const int na = int(nd.actions.size());
                if(at[size_t(t)].street == 7) { for(int k = 0; k < na; k++) out[k] = nd.actions[size_t(k)] == 'k' or nd.actions[size_t(k)] == 'c' ? 1.0 : 0.0; return; }
                int pair = h;
                const auto & r6 = sg.range6(pl);
                if(not fifth.strategy6(line5, ctx.sixth[0], ctx.sixth[1], path6[size_t(t)], pidx(r6[size_t(pair)].a, r6[size_t(pair)].b), out)) bp6(sg, pl, t, h, out);
              };
              sg.set_safe(a, sg.counterfactual_values(1 - a, prev));
            }
            sg.solve(resolve_iterations);
          }
          // write into the Spot Solver's blocks of this subtree
          std::function<void(size_t, int)> fill = [&](size_t sid, int t) {
            const auto & st = solver.trees[size_t(ctx.shape)][sid];
            if(st.terminal) return;
            const auto & nd = tree[size_t(t)];
            if(nd.actor < 0) { fill(sid, nd.child[0]); return; }   // the chance node of the subgame
            if(nd.actor != st.actor) throw std::runtime_error("phase3: actors differ");
            const auto & sg = *sol[safe ? size_t(st.actor) : 0];
            const auto avg = sg.average();
            const auto & b = solver.block(int(c), sid);
            const size_t na = st.actions.size();
            double pr[3];
            for(size_t hh = 0; hh < b.n; hh++) {
              int a, bb, z7 = -1;
              if(st.street == 6) std::tie(a, bb) = pair_of_hole(solver.spec.holes[size_t(st.actor)][hh]);
              else { const auto & ty = ctx.seventh->types[size_t(st.actor)][hh]; std::tie(a, bb) = pair_of_hole(solver.spec.holes[size_t(st.actor)][size_t(ty.hole_index)]); z7 = ty.seventh; }
              const auto & r6 = sg.range6(st.actor);
              int i6 = -1;
              for(size_t i = 0; i < r6.size(); i++) if(r6[i].a == std::min(a, bb) and r6[i].b == std::max(a, bb)) i6 = int(i);
              int idx = i6;
              if(st.street == 7 and i6 >= 0) { idx = -1; const auto & r7 = sg.range7(st.actor); for(size_t i = 0; i < r7.size(); i++) if(r7[i].pair == i6 and r7[i].c == z7) idx = int(i); }
              if(idx < 0) { for(size_t k = 0; k < na; k++) solver.average[b.offset + hh * na + k] = razz::RankTableReal(1.0 / double(na)); continue; }   // a holding the ranges rule out
              avg(st.actor, t, idx, pr);
              for(size_t k = 0; k < na; k++) solver.average[b.offset + hh * na + k] = razz::RankTableReal(pr[k]);
            }
            for(size_t a = 0; a < na; a++) fill(st.children[a], nd.child[a]);
          };
          fill(id, 0);
        }
      };
      std::vector<std::thread> pool;
      for(int k = 0; k < threads; k++) pool.emplace_back(worker);
      for(auto & th : pool) th.join();
      solver.played_policy = [&](const razz::RankFifthSolver::Block & b) {
        const auto & t = solver.node(b.context, b.node);
        if(t.street == 5) return fifth_policy(b);
        const size_t na = t.actions.size();
        std::vector<double> p(b.n * na);
        double any = 0;
        for(size_t i = 0; i < p.size(); i++) any += (p[i] = double(solver.average[b.offset + i]));
        return any > 0 ? p : blueprint_policy(b);
      };
      auto q = solver.quality();
      solver.played_policy = nullptr;
      return q;
    };
    const json q_unsafe = run(0);
    const double unsafe_s = seconds_since(t0);
    const json q_safe = do_safe_blueprint ? run(1) : json(nullptr);
    const json q_cont = run(2);
    auto summary = [](const json & q) {
      return json{{"value_seat0", q["value_seat0"].get<double>() / SCALE},
                  {"best_response_values", {q["best_response_values"][0].get<double>() / SCALE, q["best_response_values"][1].get<double>() / SCALE}},
                  {"exploitability", q["exploitability_chips"].get<double>() / SCALE}};
    };
    json r = {{"hand", hands}, {"line", line}, {"boards", boards}, {"contribution", contribution},
              {"range_sizes", {ranges[0].size(), ranges[1].size()}},
              {"unsafe", summary(q_unsafe)}, {"safe_blueprint", q_safe.is_null() ? json(nullptr) : summary(q_safe)}, {"safe_continual", summary(q_cont)}, {"fifth_iterations", fifth_iterations},
              {"resolve_iterations", resolve_iterations}, {"roots", jobs.size()}, {"roots_tie_skipped", skipped_first.load()}, {"roots_never_reached", never.load()},
              {"seconds_unsafe", unsafe_s}, {"seconds", seconds_since(t0)}};
    std::cerr << "  exploitability (small bets per hand reaching 5th): unsafe re-solving " << r["unsafe"]["exploitability"]
              << ", safe (blueprint) " << (r["safe_blueprint"].is_null() ? json("-") : r["safe_blueprint"]["exploitability"]) << ", safe (continual) " << r["safe_continual"]["exploitability"] << " (" << r["seconds"] << " s)\n";
    results.push_back(r);
    std::ofstream(out_path) << json{{"hands_sampled", hands}, {"hands_reaching_fifth", int(results.size())}, {"spots", results}}.dump(1) << "\n";
  }
  return 0;
}
