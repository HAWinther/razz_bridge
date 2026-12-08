// Phase 1: what does PokerCFR's simplified (abstracted) play cost from fifth street on?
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
  const int fifth_iterations = std::stoi(get(opt, "fifth-iterations", "0"));   // > 0: fifth street from RazzSubgame5.h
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
    solver.set_threads(threads);
    solver.set_player_updates("alternating");
    std::string mode = exact_iterations > 0 ? get(opt, "update-mode", "parallel_cached") : "serial";
    try { solver.set_update_mode(mode, memory, false); }
    catch(const std::exception & e) { mode = "serial"; solver.set_update_mode(mode, memory, false); }   // too much memory for cached updates
    const double build_s = seconds_since(t0);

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
    solver.played_policy = blueprint_policy;
    const json q_blueprint = solver.quality();
    const double blueprint_s = seconds_since(t0);

    // Re-solve sixth and seventh street at every sixth-street root (5th-street line x sixth-street cards), with
    // the ranges the blueprint's 5th-street play leaves, and write the solutions into the solver's average table.
    using Policy = std::function<std::vector<double>(const razz::RankFifthSolver::Block &)>;
    // Fifth street played by `fifth`, sixth and seventh street re-solved at every sixth-street root
    auto resolve_with = [&](const Policy & fifth, size_t & resolved_roots) -> json {
      std::fill(solver.average.begin(), solver.average.end(), razz::RankTableReal(0));
      // Reach of each holding along every 5th-street line, under the blueprint
      std::map<size_t, std::array<std::vector<double>, 2>> reach;   // tree node -> reach per seat
      std::array<std::vector<double>, 2> ones{std::vector<double>(solver.spec.holes[0].size(), 1.0), std::vector<double>(solver.spec.holes[1].size(), 1.0)};
      std::function<void(size_t, std::array<std::vector<double>, 2>)> walk = [&](size_t id, std::array<std::vector<double>, 2> r) {
        const auto & t = solver.trees[0][id];
        if(t.terminal) return;
        if(t.street == 6) { reach[id] = r; return; }
        const auto & b = solver.block(-1, id);
        const auto pol = fifth(b);
        const size_t na = t.actions.size();
        for(size_t a = 0; a < na; a++) {
          auto r2 = r;
          for(size_t h = 0; h < b.n; h++) r2[size_t(t.actor)][h] *= pol[h * na + a];
          walk(t.children[a], r2);
        }
      };
      walk(solver.root_node, ones);
      std::vector<std::pair<size_t, size_t>> jobs;   // (context, sixth-street root node)
      for(size_t c = 0; c < solver.contexts.size(); c++) for(auto & [id, r] : reach) jobs.push_back({c, id});
      std::atomic<size_t> next{0}, done{0};
      auto worker = [&]() {
        for(size_t j; (j = next++) < jobs.size(); ) {
          const auto [c, id] = jobs[j];
          std::array<std::vector<double>, 2> post;
          for(int p = 0; p < 2; p++) {
            post[size_t(p)] = solver.spec.prior[size_t(p)];
            for(size_t h = 0; h < post[size_t(p)].size(); h++) post[size_t(p)][h] *= reach[id][size_t(p)][h];
          }
          std::unique_ptr<razz::RankFifthSolver> view;
          try { view = std::make_unique<razz::RankFifthSolver>(solver, c, id, post, memory); }
          catch(const std::exception &) { continue; }   // a line one player never takes: never reached, keep the blueprint
          view->set_threads(1);
          view->set_player_updates("alternating");
          for(int it = 0; it < resolve_iterations; it++) view->iteration();
          for(const auto & vb : view->blocks) {
            const auto & pb = solver.block(int(c), vb.node);
            const size_t na = view->node(0, vb.node).actions.size();
            if(pb.n != vb.n) throw std::runtime_error("Sixth subtree layout differs");
            for(size_t h = 0; h < vb.n; h++) {
              double total = 0;
              for(size_t a = 0; a < na; a++) total += std::max(0., double(view->average[vb.offset + h * na + a]));
              for(size_t a = 0; a < na; a++)
                solver.average[pb.offset + h * na + a] = razz::RankTableReal(total > 0 ? std::max(0., double(view->average[vb.offset + h * na + a])) / total : 1.0 / double(na));
            }
          }
          done++;
        }
      };
      std::vector<std::thread> pool;
      for(int k = 0; k < threads; k++) pool.emplace_back(worker);
      for(auto & th : pool) th.join();
      resolved_roots = done;
      // Roots no one reaches keep zeros in the table: the policy below falls back to the blueprint there
      solver.played_policy = [&](const razz::RankFifthSolver::Block & b) {
        const auto & t = solver.node(b.context, b.node);
        if(t.street == 5) return fifth(b);
        const size_t na = t.actions.size();
        std::vector<double> p(b.n * na);
        double any = 0;
        for(size_t i = 0; i < p.size(); i++) any += (p[i] = double(solver.average[b.offset + i]));
        return any > 0 ? p : blueprint_policy(b);
      };
      auto q = solver.quality();
      std::fill(solver.average.begin(), solver.average.end(), razz::RankTableReal(0));
      return q;
    };
    json q_resolved = nullptr, q_fifth = nullptr;
    size_t resolved_roots = 0, fifth_roots = 0;
    double fifth_solve_s = 0;
    if(resolve_iterations > 0 and not skip_blueprint_resolve) q_resolved = resolve_with(blueprint_policy, resolved_roots);
    if(resolve_iterations > 0 and fifth_iterations > 0) {
      RAZZ::FifthStreetSubgame::Spot F;
      for(int q = 0; q < 2; q++) for(int k = 0; k < 3; k++) F.ups[size_t(q)][size_t(k)] = board[size_t(q)][size_t(k)];
      F.contribution = contribution; F.first = 0; F.bring_in = s.bring_in == f ? 0 : 1;
      std::array<std::vector<double>, 2> Lk;
      for(int q = 0; q < 2; q++) {   // the ranges the Spot Solver got: zero where a pair is impossible
        Lk[size_t(q)] = L[size_t(q)];
      }
      const auto tf = Clock::now();
      RAZZ::FifthStreetSubgame fifth(params, later, F, Lk);
      fifth.threads = threads;
      fifth.solve(fifth_iterations);
      fifth_solve_s = seconds_since(tf);
      Policy fifth_policy = [&](const razz::RankFifthSolver::Block & b) {
        const auto & t = solver.node(b.context, b.node);
        const size_t na = t.actions.size();
        const Parsed h = parse_history(t.history);
        const int node = fifth.node5(h.line.count(5) ? h.line.at(5) : "");
        std::vector<double> out(b.n * na);
        double pr[3];
        for(size_t hh = 0; hh < b.n; hh++) {
          const razz::RankPrivate & hp = solver.spec.holes[size_t(t.actor)][hh];
          std::vector<int> r2;
          for(int r = 0; r < 13; r++) for(int c = 0; c < hp.count[size_t(r)]; c++) r2.push_back(r);
          int k = 0;
          for(int a = 0; a < 13; a++) for(int bb = a; bb < 13; bb++, k++) if(a == r2[0] and bb == r2[1]) goto found;
          found:
          fifth.strategy5(node, k, pr);
          for(size_t a = 0; a < na; a++) out[hh * na + a] = pr[a];
        }
        return out;
      };
      q_fifth = resolve_with(fifth_policy, fifth_roots);
    }
    const double resolved_s = seconds_since(t0);

    // Optionally the exact solution of the whole game from fifth street
    json q_exact = nullptr, curve = json::array();
    if(exact_iterations > 0) {
      solver.played_policy = nullptr;
      std::fill(solver.average.begin(), solver.average.end(), razz::RankTableReal(0));
      for(int it = 1; it <= exact_iterations; it++) {
        solver.iteration();
        if(it == exact_iterations or ((it & (it - 1)) == 0 and it >= 16)) {
          auto q = solver.quality();
          curve.push_back({{"iterations", it}, {"exploitability", q["exploitability_chips"].get<double>() / SCALE}, {"seconds", seconds_since(t0)}});
          q_exact = q;
          std::cerr << "  exact " << it << " it: exploitability " << curve.back()["exploitability"] << " (" << seconds_since(t0) << " s)\n";
        }
      }
    }
    solver.played_policy = nullptr;
    auto summary = [](const json & q) {
      return json{{"value_seat0", q["value_seat0"].get<double>() / SCALE},
                  {"best_response_values", {q["best_response_values"][0].get<double>() / SCALE, q["best_response_values"][1].get<double>() / SCALE}},
                  {"exploitability", q["exploitability_chips"].get<double>() / SCALE}};
    };
    json r = {{"hand", hands}, {"line", line}, {"boards", boards}, {"contribution", contribution},
              {"range_sizes", {ranges[0].size(), ranges[1].size()}},
              {"blueprint", summary(q_blueprint)},
              {"resolved", q_resolved.is_null() ? json(nullptr) : summary(q_resolved)}, {"resolve_iterations", resolve_iterations},
              {"resolved_roots", resolved_roots},
              {"fifth", q_fifth.is_null() ? json(nullptr) : summary(q_fifth)}, {"fifth_iterations", fifth_iterations},
              {"seconds_fifth_solve", fifth_solve_s},
              {"exact", q_exact.is_null() ? json(nullptr) : summary(q_exact)}, {"exact_curve", curve},
              {"information_sets", solver.information_sets}, {"update_mode", mode}, {"seconds_build", build_s}, {"seconds_blueprint", blueprint_s - build_s},
              {"seconds_resolve", resolved_s - blueprint_s}, {"seconds", seconds_since(t0)}};
    std::cerr << "  exploitability (small bets per hand reaching 5th): blueprint " << r["blueprint"]["exploitability"]
              << ", 6th+7th re-solved " << (r["resolved"].is_null() ? json("-") : r["resolved"]["exploitability"])
              << ", 5th solved + 6th/7th re-solved " << (r["fifth"].is_null() ? json("-") : r["fifth"]["exploitability"]) << " (5th solve " << fifth_solve_s << " s)"
              << ", exact solve " << (r["exact"].is_null() ? json("-") : r["exact"]["exploitability"]) << " (" << r["seconds"] << " s)\n";
    results.push_back(r);
    std::ofstream(out_path) << json{{"hands_sampled", hands}, {"hands_reaching_fifth", int(results.size())}, {"spots", results}}.dump(1) << "\n";
  }
  return 0;
}
