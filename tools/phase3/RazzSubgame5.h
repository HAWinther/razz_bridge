#ifndef RAZZSUBGAME5_HEADER
#define RAZZSUBGAME5_HEADER

//=====================================================================================
// Fifth street solved on the fly: fifth- and sixth-street betting with exact cards; the seventh cards and the
// showdown without seventh-street betting (in play, sixth and seventh street are re-solved anyway; this solve
// is for the fifth-street decisions).
//
// At the start of fifth street each player has two down cards (91 pairs of ranks, weighted by the blueprint
// likelihoods L) and three upcards. The game: fifth-street betting; each player gets a sixth upcard (public
// chance: every pair of ranks x, y); sixth-street betting (the lower board acts first); each player gets a
// seventh card face down; showdown.
//
// Card removal is exact: a deal (pairs h0, h1, sixth cards x, y, seventh cards z0, z1) has weight
//     f0(h0) f1(h1) prod_r (n_r)_(t_r),   f = L / pair!,
// with n_r the unseen cards of rank r at the start of fifth street and t_r how many of them the deal uses. It
// factors as C(x, y) * prod_r (n'_r)_(...) with n' = n minus the sixth cards, so every pair of sixth cards is a
// context with its own unseen counts n', and the seventh-card showdowns use RankRemovalKernel (O(455)).
//=====================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <random>
#include <stdexcept>
#include <vector>

#include "Evaluator.h"
#include "RazzCFR.h"
#include "RazzFullMCCFR.h"
#include "RankRemovalKernel.h"

namespace RAZZ {

  class FifthStreetSubgame {
    public:
      struct Spot {
        std::array<std::array<int, 3>, 2> ups;   // each player's three upcards (ranks)
        double contribution = 0;                 // each player's contribution when fifth street starts
        int first = 0;                           // who acts first on fifth street
        int bring_in = 0;                        // who brought in (acts second on sixth street when the boards tie)
      };
      struct Node {
        int actor = -1;                          // -1: terminal
        int folder = -1;                         // terminal: who folded (-1: end of the street)
        int line = -1;                           // fifth street, end of the street: which line (0, 1, ...)
        int decision = -1;                       // decision nodes: index among the street's decisions
        double c[2] = {0, 0};
        std::string actions;
        std::vector<int> child;
      };
      struct Pair { int a, b, k; double f; };     // k: the usual pair index (0..90)

      int threads = 1;
      bool dcfr = true;
      int sample = 0;               // > 0: each pass uses this many pairs of sixth cards (at random), weighted up
      uint64_t seed = 1;

      FifthStreetSubgame(const RazzFullParams & params, const StreetGraph & later, const Spot & spot,
                         const std::array<std::vector<double>, 2> & pair_likelihood)
        : P(params), G(later), S(spot) {
        n.fill(4);
        for(int p = 0; p < 2; p++) for(int r : S.ups[size_t(p)]) n[size_t(r)]--;
        unseen = 0;
        for(int x : n) unseen += x;
        for(int p = 0; p < 2; p++) {
          int k = 0;
          for(int a = 0; a < NRANKS; a++) for(int b = a; b < NRANKS; b++, k++) {
            const double l = pair_likelihood[size_t(p)][size_t(k)];
            if(l <= 0 or n[size_t(a)] < 1 + (a == b) or n[size_t(b)] < 1) continue;
            pairs[size_t(p)].push_back({a, b, k, l / (a == b ? 2.0 : 1.0)});
          }
          if(pairs[size_t(p)].empty()) throw std::runtime_error("FifthStreetSubgame: empty range");
        }
        const size_t n0 = pairs[0].size(), n1 = pairs[1].size();
        // Fifth-street folds: K5(h0, h1) = prod_r (n_r)_(t_r)
        K5.assign(n0 * n1, 0.0);
        double Z = 0;
        for(size_t i = 0; i < n0; i++) for(size_t j = 0; j < n1; j++) {
          std::array<int, NRANKS> t{};
          t[size_t(pairs[0][i].a)]++; t[size_t(pairs[0][i].b)]++; t[size_t(pairs[1][j].a)]++; t[size_t(pairs[1][j].b)]++;
          double w = 1;
          for(int r = 0; r < NRANKS and w > 0; r++) w *= fall(n[size_t(r)], t[size_t(r)]);
          K5[i * n1 + j] = w;
          Z += pairs[0][i].f * pairs[1][j].f * w;
        }
        norm5 = 1.0 / Z;
        // Trees: fifth street, then one sixth-street tree per fifth-street line and first actor
        build5(0, S.contribution, S.contribution);
        for(int line = 0; line < int(line_contribution.size()); line++) for(int f6 = 0; f6 < 2; f6++) {
          auto & tr = tree6[size_t(line * 2 + f6)];
          int dec = 0;
          build6(tr, 0, f6, line_contribution[size_t(line)], line_contribution[size_t(line)], dec);
          decisions6 = dec;
        }
        // Contexts: every pair of sixth cards
        const auto & H = EVALUATORS::GetRankCountHash();
        const auto & low7 = SevenCardLowTable();
        for(int x = 0; x < NRANKS; x++) for(int y = 0; y < NRANKS; y++) {
          if(n[size_t(x)] < 1 or n[size_t(y)] < 1 + (x == y)) continue;
          Context cx;
          cx.x = x; cx.y = y;
          cx.C = double(n[size_t(x)]) * double(n[size_t(y)] - (x == y));
          cx.n = n; cx.n[size_t(x)]--; cx.n[size_t(y)]--;
          std::array<std::array<int, 4>, 2> board;
          for(int p = 0; p < 2; p++) { for(int k = 0; k < 3; k++) board[size_t(p)][size_t(k)] = S.ups[size_t(p)][size_t(k)]; board[size_t(p)][3] = p == 0 ? x : y; }
          const long long k0 = board_key(board[0]), k1 = board_key(board[1]);
          cx.first6 = k0 != k1 ? (k0 < k1 ? 0 : 1) : 1 - S.bring_in;
          // seventh cards: (pair, card) -> multiset of three ranks; the multisets each player can hold
          std::map<std::array<int, NRANKS>, int> mid;
          for(int p = 0; p < 2; p++) for(size_t i = 0; i < pairs[size_t(p)].size(); i++) for(int z = 0; z < NRANKS; z++) {
            const auto & q = pairs[size_t(p)][i];
            if(cx.n[size_t(q.a)] < 1 + (q.a == q.b) or cx.n[size_t(q.b)] < 1) continue;
            if(cx.n[size_t(z)] - (q.a == z) - (q.b == z) <= 0) continue;
            std::array<int, NRANKS> m{};
            m[size_t(q.a)]++; m[size_t(q.b)]++; m[size_t(z)]++;
            auto it = mid.find(m);
            int id;
            if(it == mid.end()) { id = int(cx.ms.size()); mid[m] = id; cx.ms.push_back(m); } else id = it->second;
            cx.hands7[size_t(p)].push_back({int(i), id});
          }
          const size_t M = cx.ms.size();
          if(M == 0) continue;
          cx.A.assign(M, 1.0);
          for(int p = 0; p < 2; p++) cx.low[size_t(p)].assign(M, 0);
          for(size_t m = 0; m < M; m++) {
            for(int r = 0; r < NRANKS; r++) cx.A[m] *= fall(cx.n[size_t(r)], cx.ms[m][size_t(r)]);
            for(int p = 0; p < 2; p++) {
              std::array<uint8_t, NRANKS> all{};
              for(int r = 0; r < NRANKS; r++) all[size_t(r)] = uint8_t(cx.ms[m][size_t(r)]);
              for(int k = 0; k < 4; k++) all[size_t(board[size_t(p)][size_t(k)])]++;
              cx.low[size_t(p)][m] = low7[H.hash(all, 7)];
            }
          }
          // the multisets each player can hold, for the kernels
          for(int p = 0; p < 2; p++) {
            std::vector<char> can(M, 0);
            for(const auto & h : cx.hands7[size_t(p)]) can[size_t(h.m)] = 1;
            cx.row[size_t(p)].assign(M, -1);
            for(size_t m = 0; m < M; m++) if(can[m]) { cx.row[size_t(p)][m] = int(cx.reach[size_t(p)].size()); cx.reach[size_t(p)].push_back(int(m)); }
          }
          for(int p = 0; p < 2; p++) {
            std::vector<RankRemovalKernel::Counts> own, opp;
            std::vector<uint32_t> lo, lp;
            for(int m : cx.reach[size_t(p)]) { own.push_back(cx.ms[size_t(m)]); lo.push_back(cx.low[size_t(p)][size_t(m)]); }
            for(int m : cx.reach[size_t(1 - p)]) { opp.push_back(cx.ms[size_t(m)]); lp.push_back(cx.low[size_t(1 - p)][size_t(m)]); }
            cx.kernel[size_t(p)] = std::make_shared<RankRemovalKernel>(cx.n, own, lo, opp, lp);
          }
          // the down pairs still possible with these sixth cards, for the fold kernels
          std::array<std::vector<RankRemovalKernel::Counts>, 2> pc;
          for(int p = 0; p < 2; p++) for(size_t i = 0; i < pairs[size_t(p)].size(); i++) {
            const auto & q = pairs[size_t(p)][i];
            if(cx.n[size_t(q.a)] < 1 + (q.a == q.b) or cx.n[size_t(q.b)] < 1) continue;
            RankRemovalKernel::Counts c{}; c[size_t(q.a)]++; c[size_t(q.b)]++;
            pc[size_t(p)].push_back(c);
            cx.valid[size_t(p)].push_back(int(i));
          }
          for(int p = 0; p < 2; p++) {
            cx.A2[size_t(p)].assign(pairs[size_t(p)].size(), 0.0);
            for(int i : cx.valid[size_t(p)]) {
              const auto & q = pairs[size_t(p)][size_t(i)];
              cx.A2[size_t(p)][size_t(i)] = q.a == q.b ? fall(cx.n[size_t(q.a)], 2) : fall(cx.n[size_t(q.a)], 1) * fall(cx.n[size_t(q.b)], 1);
            }
            if(not pc[0].empty() and not pc[1].empty())
              cx.fold_kernel[size_t(p)] = std::make_shared<RankRemovalKernel>(cx.n, pc[size_t(p)], std::vector<uint32_t>(pc[size_t(p)].size(), 0),
                                                                              pc[size_t(1 - p)], std::vector<uint32_t>(pc[size_t(1 - p)].size(), 0));
          }
          contexts.push_back(std::move(cx));
        }
        norm6 = norm5 / (double(unseen - 4) * double(unseen - 5));
        norm7 = norm6 / (double(unseen - 6) * double(unseen - 7));
        // Regrets and averages: fifth street per node; sixth street per (line, context, decision)
        regret5.resize(tree5.size()); sum5.resize(tree5.size());
        for(size_t t = 0; t < tree5.size(); t++) if(tree5[t].actor >= 0) {
          regret5[t].assign(pairs[size_t(tree5[t].actor)].size() * tree5[t].actions.size(), 0.0);
          sum5[t].assign(regret5[t].size(), 0.0);
        }
        stride = std::max(n0, n1) * 3;
        const size_t cells = line_contribution.size() * contexts.size() * size_t(decisions6) * stride;
        regret6.assign(cells, 0.0f);
        sum6.assign(cells, 0.0f);
      }

      size_t num_contexts() const { return contexts.size(); }
      size_t num_lines() const { return line_contribution.size(); }
      const std::vector<Node> & nodes5() const { return tree5; }
      const std::vector<Pair> & range(int p) const { return pairs[size_t(p)]; }

      void solve(int iterations) {
        if(done == 0) rng.seed(seed);
        for(int it = 0; it < iterations; it++, ++done) {
          for(int p = 0; p < 2; p++) traverse(p, double(done + 1), true);
          if(dcfr) discount(double(done + 1));
        }
      }
      int iterations() const { return done; }

      // Player 0's expected value when both play the current strategies (uniform before any solving)
      double value_now() {
        const auto v = traverse(0, 1.0, false);
        double x = 0;
        for(double y : v) x += y;
        return x;
      }

      // The average fifth-street strategy at a node of tree5 for player `actor`'s pair with usual index k
      // (out: probabilities of the node's actions; uniform for a pair outside the range)
      void strategy5(int t, int k, double * out) const {
        const auto & nd = tree5[size_t(t)];
        const int na = int(nd.actions.size());
        const auto & ps = pairs[size_t(nd.actor)];
        for(size_t h = 0; h < ps.size(); h++) if(ps[h].k == k) {
          double tot = 0;
          for(int a = 0; a < na; a++) tot += sum5[size_t(t)][h * size_t(na) + size_t(a)];
          for(int a = 0; a < na; a++) out[a] = tot > 0 ? sum5[size_t(t)][h * size_t(na) + size_t(a)] / tot : 1.0 / na;
          return;
        }
        for(int a = 0; a < na; a++) out[a] = 1.0 / na;
      }
      // The sixth-street strategy of the solve (the average), for re-solving sixth street from it: the pair of
      // sixth cards (x for player 0, y for player 1), the fifth-street line and the sixth-street actions so far.
      // Returns false if there is no such spot (then out is uniform).
      bool strategy6(const std::string & line5, int x, int y, const std::string & seq6, int k, double * out) const {
        int t = node5(line5);
        const auto & leaf = tree5[size_t(t)];
        int c = -1;
        for(size_t i = 0; i < contexts.size(); i++) if(contexts[i].x == x and contexts[i].y == y) c = int(i);
        if(leaf.actor >= 0 or leaf.folder >= 0 or c < 0) return false;
        const auto & tr = tree6[size_t(leaf.line * 2 + contexts[size_t(c)].first6)];
        int u = 0;
        for(char ch : seq6) { const auto & nd = tr[size_t(u)]; const auto a = nd.actions.find(ch); if(nd.actor < 0 or a == std::string::npos) return false; u = nd.child[a]; }
        const auto & nd = tr[size_t(u)];
        if(nd.actor < 0) return false;
        const int na = int(nd.actions.size());
        const auto & ps = pairs[size_t(nd.actor)];
        for(size_t h = 0; h < ps.size(); h++) if(ps[h].k == k) {
          const float * S = &sum6[cell(leaf.line, c, nd.decision) + h * size_t(na)];
          double tot = 0;
          for(int a = 0; a < na; a++) tot += double(S[a]);
          for(int a = 0; a < na; a++) out[a] = tot > 0 ? double(S[a]) / tot : 1.0 / na;
          return true;
        }
        for(int a = 0; a < na; a++) out[a] = 1.0 / na;
        return false;
      }
      // The fifth-street node reached by a line of action characters ("", "b", "kbr", ...)
      int node5(const std::string & seq) const {
        int t = 0;
        for(char c : seq) {
          const auto & nd = tree5[size_t(t)];
          const auto k = nd.actions.find(c);
          if(k == std::string::npos) throw std::runtime_error("FifthStreetSubgame: no node for " + seq);
          t = nd.child[k];
        }
        return t;
      }

    private:
      struct Hand7 { int pair, m; };
      struct Context {
        int x = 0, y = 0, first6 = 0;
        double C = 0;
        std::array<int, NRANKS> n{};
        std::vector<std::array<int, NRANKS>> ms;
        std::vector<double> A;
        std::array<std::vector<uint32_t>, 2> low;
        std::array<std::vector<Hand7>, 2> hands7;
        std::array<std::vector<int>, 2> reach;
        std::array<std::vector<int>, 2> row;     // multiset -> its row in reach[p] (-1: p cannot hold it)
        std::array<std::shared_ptr<RankRemovalKernel>, 2> kernel;     // seventh-card showdowns (multisets of three)
        std::array<std::shared_ptr<RankRemovalKernel>, 2> fold_kernel;  // sixth-street folds (the down pairs)
        std::array<std::vector<double>, 2> A2;                          // prod_r (n'_r)_(pair_r) per pair (0: impossible here)
        std::array<std::vector<int>, 2> valid;                          // the pairs possible with these sixth cards
      };

      static double fall(int nn, int t) { double w = 1; for(int i = 0; i < t; i++) w *= double(nn - i); return nn >= t ? w : 0.0; }
      // PokerCFR's acting order (RazzFullGame::first_to_act): lower is better
      static long long board_key(const std::array<int, 4> & b) {
        std::array<int, NRANKS> cnt{};
        int maxc = 0;
        for(int r : b) maxc = std::max(maxc, ++cnt[size_t(r)]);
        int distinct = 0;
        for(int c : cnt) distinct += c > 0;
        long long v = (4 - distinct) * 10 + maxc;
        for(int c = 4; c >= 1; c--) for(int r = NRANKS - 1; r >= 0; r--) if(cnt[size_t(r)] == c) v = v * 14 + r + 1;
        for(int k = distinct; k < 4; k++) v *= 14;
        return v;
      }

      int build5(int g, double c0, double c1) {
        const int id = int(tree5.size());
        tree5.push_back({});
        const auto & nd = G.nodes[size_t(g)];
        const int actor = nd.actor == 0 ? S.first : 1 - S.first;
        std::vector<int> child;
        for(size_t a = 0; a < nd.actions.size(); a++) {
          const char ch = nd.actions[a];
          double c[2] = {c0, c1};
          const double top = std::max(c0, c1);
          if(ch == 'f') { Node t; t.folder = actor; t.c[0] = c0; t.c[1] = c1; tree5.push_back(t); child.push_back(int(tree5.size()) - 1); continue; }
          if(ch == 'b' or ch == 'r') c[actor] = top + P.big_bet;
          if(ch == 'c') c[actor] = top;
          if(nd.next[a] >= 0) child.push_back(build5(nd.next[a], c[0], c[1]));
          else {
            Node t; t.line = int(line_contribution.size()); t.c[0] = c[0]; t.c[1] = c[1];
            line_contribution.push_back(c[0]);
            tree6.resize(line_contribution.size() * 2);
            tree5.push_back(t); child.push_back(int(tree5.size()) - 1);
          }
        }
        Node & me = tree5[size_t(id)];
        me.actor = actor; me.actions = nd.actions; me.child = child; me.c[0] = c0; me.c[1] = c1;
        return id;
      }
      int build6(std::vector<Node> & tr, int g, int first, double c0, double c1, int & dec) {
        const int id = int(tr.size());
        tr.push_back({});
        const auto & nd = G.nodes[size_t(g)];
        const int actor = nd.actor == 0 ? first : 1 - first;
        const int my_dec = dec++;
        std::vector<int> child;
        for(size_t a = 0; a < nd.actions.size(); a++) {
          const char ch = nd.actions[a];
          double c[2] = {c0, c1};
          const double top = std::max(c0, c1);
          if(ch == 'f') { Node t; t.folder = actor; t.c[0] = c0; t.c[1] = c1; tr.push_back(t); child.push_back(int(tr.size()) - 1); continue; }
          if(ch == 'b' or ch == 'r') c[actor] = top + P.big_bet;
          if(ch == 'c') c[actor] = top;
          if(nd.next[a] >= 0) child.push_back(build6(tr, nd.next[a], first, c[0], c[1], dec));
          else { Node t; t.c[0] = c[0]; t.c[1] = c[1]; tr.push_back(t); child.push_back(int(tr.size()) - 1); }   // showdown
        }
        Node & me = tr[size_t(id)];
        me.actor = actor; me.actions = nd.actions; me.child = child; me.c[0] = c0; me.c[1] = c1; me.decision = my_dec;
        return id;
      }

      void discount(double t) {
        const double pos = std::pow(t, 1.5) / (std::pow(t, 1.5) + 1);
        for(auto & R : regret5) for(auto & r : R) r *= r > 0 ? pos : 0.5;
        for(auto & r : regret6) r *= r > 0 ? float(pos) : 0.5f;
      }

      // One pass for player p (the traverser): reaches forward, then all terminal values of each pair of sixth
      // cards at once (batched kernels), then values and regrets backward. Returns p's values at the root.
      std::vector<double> traverse(int p, double weight, bool learn) {
        const int o = 1 - p;
        const size_t np = pairs[size_t(p)].size(), no = pairs[size_t(o)].size(), nl = line_contribution.size();
        // 1. Fifth street forward: both reaches at the end of every line
        std::vector<std::vector<double>> mineL(nl), theirsL(nl);
        std::function<void(int, const std::vector<double> &, const std::vector<double> &)> fwd5 = [&](int t, const std::vector<double> & mine, const std::vector<double> & theirs) {
          const auto & nd = tree5[size_t(t)];
          if(nd.actor < 0) { if(nd.folder < 0) { mineL[size_t(nd.line)] = mine; theirsL[size_t(nd.line)] = theirs; } return; }
          const int na = int(nd.actions.size());
          const size_t nh = pairs[size_t(nd.actor)].size();
          std::vector<double> sigma(nh * size_t(na));
          current(regret5[size_t(t)].data(), nh, na, sigma.data());
          for(int a = 0; a < na; a++) {
            auto m2 = mine, t2 = theirs;
            auto & r = nd.actor == p ? m2 : t2;
            for(size_t h = 0; h < nh; h++) r[h] *= sigma[h * size_t(na) + size_t(a)];
            fwd5(nd.child[size_t(a)], m2, t2);
          }
        };
        fwd5(0, std::vector<double>(np, 1.0), std::vector<double>(no, 1.0));
        // 2. Every pair of sixth cards (or a sample), in parallel: values at the end of each fifth-street line
        std::vector<int> chosen(contexts.size());
        for(size_t c = 0; c < chosen.size(); c++) chosen[c] = int(c);
        double scale = 1;
        if(learn and sample > 0 and size_t(sample) < chosen.size()) {
          for(size_t k = 0; k < size_t(sample); k++) std::swap(chosen[k], chosen[k + size_t(rng() % (chosen.size() - k))]);
          scale = double(chosen.size()) / sample;
          chosen.resize(size_t(sample));
        }
        const size_t nc = chosen.size();
        const int T = std::max(1, threads);
        std::vector<std::vector<std::vector<double>>> part(size_t(T), std::vector<std::vector<double>>(nl, std::vector<double>(np, 0.0)));
        std::atomic<size_t> next{0};
        auto work = [&](int w) {
          for(size_t c; (c = next++) < nc; ) context_pass(chosen[c], p, mineL, theirsL, weight, learn, scale, part[size_t(w)]);
        };
        if(T == 1) work(0);
        else {
          std::vector<std::future<void>> jobs;
          for(int w = 1; w < T; w++) jobs.push_back(std::async(std::launch::async, work, w));
          work(0);
          for(auto & j : jobs) j.get();
        }
        for(int w = 1; w < T; w++) for(size_t l = 0; l < nl; l++) for(size_t h = 0; h < np; h++) part[0][l][h] += part[size_t(w)][l][h];
        const auto & lineV = part[0];
        // 3. Fifth street backward
        std::function<std::vector<double>(int, const std::vector<double> &, const std::vector<double> &)> bwd5 =
            [&](int t, const std::vector<double> & mine, const std::vector<double> & theirs) -> std::vector<double> {
          const auto & nd = tree5[size_t(t)];
          if(nd.actor < 0 and nd.folder < 0) return lineV[size_t(nd.line)];
          if(nd.actor < 0) {   // a fold on fifth street
            std::vector<double> v(np, 0.0);
            const size_t n0 = pairs[0].size(), n1 = pairs[1].size();
            for(size_t i = 0; i < n0; i++) for(size_t j = 0; j < n1; j++) {
              const double w = K5[i * n1 + j];
              if(w == 0) continue;
              if(p == 0) v[i] += w * pairs[1][j].f * theirs[j]; else v[j] += w * pairs[0][i].f * theirs[i];
            }
            const double u = (nd.folder == p ? -nd.c[p] : nd.c[o]) * norm5;
            for(size_t h = 0; h < np; h++) v[h] *= u * pairs[size_t(p)][h].f;
            return v;
          }
          const int na = int(nd.actions.size()), ap = nd.actor;
          const size_t nh = pairs[size_t(ap)].size();
          std::vector<double> sigma(nh * size_t(na));
          current(regret5[size_t(t)].data(), nh, na, sigma.data());
          std::vector<double> v(np, 0.0);
          if(ap == p) {
            std::vector<std::vector<double>> cv(static_cast<size_t>(na));
            for(int a = 0; a < na; a++) {
              std::vector<double> m2(nh);
              for(size_t h = 0; h < nh; h++) m2[h] = mine[h] * sigma[h * size_t(na) + size_t(a)];
              cv[size_t(a)] = bwd5(nd.child[size_t(a)], m2, theirs);
              for(size_t h = 0; h < nh; h++) v[h] += sigma[h * size_t(na) + size_t(a)] * cv[size_t(a)][h];
            }
            if(learn) {
              auto & R = regret5[size_t(t)];
              auto & Sm = sum5[size_t(t)];
              for(size_t h = 0; h < nh; h++) for(int a = 0; a < na; a++) {
                const size_t i = h * size_t(na) + size_t(a);
                R[i] += cv[size_t(a)][h] - v[h];
                Sm[i] += weight * weight * mine[h] * sigma[i];
              }
            }
            return v;
          }
          for(int a = 0; a < na; a++) {
            std::vector<double> t2(nh);
            for(size_t h = 0; h < nh; h++) t2[h] = theirs[h] * sigma[h * size_t(na) + size_t(a)];
            const auto cv = bwd5(nd.child[size_t(a)], mine, t2);
            for(size_t h = 0; h < np; h++) v[h] += cv[h];
          }
          return v;
        };
        return bwd5(0, std::vector<double>(np, 1.0), std::vector<double>(no, 1.0));
      }

      // One pair of sixth cards: for every fifth-street line, the opponent's reach at each sixth-street ending,
      // the endings' values in two batches (folds, showdowns), then values and regrets backward
      void context_pass(int c, int p, const std::vector<std::vector<double>> & mineL, const std::vector<std::vector<double>> & theirsL,
                        double weight, bool learn, double scale, std::vector<std::vector<double>> & out) {
        const Context & cx = contexts[size_t(c)];
        const int o = 1 - p;
        const size_t np = pairs[size_t(p)].size(), no = pairs[size_t(o)].size(), nl = line_contribution.size();
        struct End { size_t line; int t; bool fold; };
        std::vector<End> ends;
        std::vector<std::vector<double>> reach;
        for(size_t l = 0; l < nl; l++) {
          if(mineL[l].empty()) continue;
          const auto & tr = tree6[l * 2 + size_t(cx.first6)];
          std::function<void(int, const std::vector<double> &)> fwd = [&](int t, const std::vector<double> & theirs) {
            const auto & nd = tr[size_t(t)];
            if(nd.actor < 0) { ends.push_back({l, t, nd.folder >= 0}); reach.push_back(theirs); return; }
            const int na = int(nd.actions.size());
            if(nd.actor == p) { for(int a = 0; a < na; a++) fwd(nd.child[size_t(a)], theirs); return; }
            std::vector<double> sigma(no * size_t(na));
            current(&regret6[cell(int(l), c, nd.decision)], no, na, sigma.data());
            for(int a = 0; a < na; a++) {
              std::vector<double> t2(no);
              for(size_t h = 0; h < no; h++) t2[h] = theirs[h] * sigma[h * size_t(na) + size_t(a)];
              fwd(nd.child[size_t(a)], t2);
            }
          };
          fwd(0, theirsL[l]);
        }
        const size_t E = ends.size();
        std::vector<double> val(E * np, 0.0);
        std::vector<size_t> fi, si;
        for(size_t e = 0; e < E; e++) (ends[e].fold ? fi : si).push_back(e);
        if(not fi.empty() and cx.fold_kernel[size_t(p)]) {
          const size_t K = fi.size();
          const auto & vo = cx.valid[size_t(o)], & vp = cx.valid[size_t(p)];
          std::vector<double> in(vo.size() * K), res(vp.size() * K);
          for(size_t k = 0; k < K; k++) for(size_t j = 0; j < vo.size(); j++) { const size_t q = size_t(vo[j]); in[j * K + k] = pairs[size_t(o)][q].f * cx.A2[size_t(o)][q] * reach[fi[k]][q]; }
          cx.fold_kernel[size_t(p)]->apply_batch(in.data(), K, res.data(), false);
          for(size_t k = 0; k < K; k++) {
            const auto & nd = tree6[ends[fi[k]].line * 2 + size_t(cx.first6)][size_t(ends[fi[k]].t)];
            const double u = (nd.folder == p ? -nd.c[p] : nd.c[o]) * norm6 * cx.C;
            for(size_t i = 0; i < vp.size(); i++) { const size_t h = size_t(vp[i]); val[fi[k] * np + h] = u * pairs[size_t(p)][h].f * cx.A2[size_t(p)][h] * res[i * K + k]; }
          }
        }
        if(not si.empty()) {
          const size_t K = si.size();
          const auto & rows = cx.reach[size_t(p)], & cols = cx.reach[size_t(o)];
          thread_local std::vector<double> in, res, rk;
          in.assign(cols.size() * K, 0.0);
          res.resize(rows.size() * K);
          rk.resize(no * K);   // the opponent's reach per pair, ending-major -> pair-major
          for(size_t k = 0; k < K; k++) { const auto & r = reach[si[k]]; for(size_t j = 0; j < no; j++) rk[j * K + k] = r[j] * pairs[size_t(o)][j].f; }
          const auto & ocol = cx.row[size_t(o)];
          for(const auto & hh : cx.hands7[size_t(o)]) {
            double * dst = &in[size_t(ocol[size_t(hh.m)]) * K];
            const double * src = &rk[size_t(hh.pair) * K];
            for(size_t k = 0; k < K; k++) dst[k] += src[k];
          }
          for(size_t b = 0; b < cols.size(); b++) { const double A = cx.A[size_t(cols[b])]; for(size_t k = 0; k < K; k++) in[b * K + k] *= A; }
          cx.kernel[size_t(p)]->apply_batch(in.data(), K, res.data(), true);   // + where p wins
          for(size_t a = 0; a < rows.size(); a++) { const double A = cx.A[size_t(rows[a])]; for(size_t k = 0; k < K; k++) res[a * K + k] *= A; }
          const auto & prow = cx.row[size_t(p)];
          for(const auto & hh : cx.hands7[size_t(p)]) { const double * src = &res[size_t(prow[size_t(hh.m)]) * K]; for(size_t k = 0; k < K; k++) val[si[k] * np + size_t(hh.pair)] += src[k]; }
          for(size_t k = 0; k < K; k++) {
            const auto & nd = tree6[ends[si[k]].line * 2 + size_t(cx.first6)][size_t(ends[si[k]].t)];
            const double u = nd.c[0] * cx.C * norm7;
            for(size_t h = 0; h < np; h++) val[si[k] * np + h] *= u * pairs[size_t(p)][h].f;
          }
        }
        if(scale != 1) for(double & x : val) x *= scale;   // a sample of the pairs of sixth cards: weighted up
        size_t e = 0;
        for(size_t l = 0; l < nl; l++) {
          if(mineL[l].empty()) continue;
          const auto & tr = tree6[l * 2 + size_t(cx.first6)];
          std::function<std::vector<double>(int, const std::vector<double> &)> bwd = [&](int t, const std::vector<double> & mine) -> std::vector<double> {
            const auto & nd = tr[size_t(t)];
            if(nd.actor < 0) { const size_t k = e++; return std::vector<double>(val.begin() + std::ptrdiff_t(k * np), val.begin() + std::ptrdiff_t((k + 1) * np)); }
            const int na = int(nd.actions.size());
            std::vector<double> v(np, 0.0);
            if(nd.actor != p) {
              for(int a = 0; a < na; a++) { const auto cv = bwd(nd.child[size_t(a)], mine); for(size_t h = 0; h < np; h++) v[h] += cv[h]; }
              return v;
            }
            float * R = &regret6[cell(int(l), c, nd.decision)];
            float * Sm = &sum6[cell(int(l), c, nd.decision)];
            std::vector<double> sigma(np * size_t(na));
            current(R, np, na, sigma.data());
            std::vector<std::vector<double>> cv(static_cast<size_t>(na));
            for(int a = 0; a < na; a++) {
              std::vector<double> m2(np);
              for(size_t h = 0; h < np; h++) m2[h] = mine[h] * sigma[h * size_t(na) + size_t(a)];
              cv[size_t(a)] = bwd(nd.child[size_t(a)], m2);
              for(size_t h = 0; h < np; h++) v[h] += sigma[h * size_t(na) + size_t(a)] * cv[size_t(a)][h];
            }
            if(learn) for(size_t h = 0; h < np; h++) for(int a = 0; a < na; a++) {
              const size_t i = h * size_t(na) + size_t(a);
              R[i] += float(cv[size_t(a)][h] - v[h]);
              Sm[i] += float(weight * weight * mine[h] * sigma[i]);
            }
            return v;
          };
          const auto v = bwd(0, mineL[l]);
          for(size_t h = 0; h < np; h++) out[l][h] += v[h];
        }
      }

      template <class T> static void current(const T * R, size_t nh, int na, double * out) {
        for(size_t h = 0; h < nh; h++) {
          double tot = 0;
          for(int a = 0; a < na; a++) tot += std::max(0.0, double(R[h * size_t(na) + size_t(a)]));
          for(int a = 0; a < na; a++) out[h * size_t(na) + size_t(a)] = tot > 0 ? std::max(0.0, double(R[h * size_t(na) + size_t(a)])) / tot : 1.0 / na;
        }
      }
      size_t cell(int line, int c, int decision) const {
        return ((size_t(line) * contexts.size() + size_t(c)) * size_t(decisions6) + size_t(decision)) * stride;
      }

      RazzFullParams P;
      const StreetGraph & G;
      Spot S;
      std::array<int, NRANKS> n{};
      int unseen = 0;
      std::array<std::vector<Pair>, 2> pairs;
      std::vector<double> K5;
      double norm5 = 1, norm6 = 1, norm7 = 1;
      std::vector<Node> tree5;
      std::vector<double> line_contribution;
      std::vector<std::vector<Node>> tree6;
      int decisions6 = 0;
      std::vector<Context> contexts;
      std::vector<std::vector<double>> regret5, sum5;
      std::vector<float> regret6, sum6;
      size_t stride = 0;
      int done = 0;
      std::mt19937_64 rng{1};
  };

}

#endif
