#ifndef RAZZSUBGAME5REF_HEADER
#define RAZZSUBGAME5REF_HEADER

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
#include <future>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

#include "Evaluator.h"
#include "RazzCFR.h"
#include "RazzFullMCCFR.h"
#include "RankRemovalKernel.h"

namespace RAZZ {

  class FifthStreetSubgameRef {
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

      FifthStreetSubgameRef(const RazzFullParams & params, const StreetGraph & later, const Spot & spot,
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
          if(pairs[size_t(p)].empty()) throw std::runtime_error("FifthStreetSubgameRef: empty range");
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
          // sixth-street folds
          cx.K6.assign(n0 * n1, 0.0);
          for(size_t i = 0; i < n0; i++) for(size_t j = 0; j < n1; j++) {
            std::array<int, NRANKS> t{};
            t[size_t(pairs[0][i].a)]++; t[size_t(pairs[0][i].b)]++; t[size_t(pairs[1][j].a)]++; t[size_t(pairs[1][j].b)]++;
            double w = cx.C;
            for(int r = 0; r < NRANKS and w > 0; r++) w *= fall(cx.n[size_t(r)], t[size_t(r)]);
            cx.K6[i * n1 + j] = w;
          }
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
            for(size_t m = 0; m < M; m++) if(can[m]) cx.reach[size_t(p)].push_back(int(m));
          }
          for(int p = 0; p < 2; p++) {
            std::vector<RankRemovalKernel::Counts> own, opp;
            std::vector<uint32_t> lo, lp;
            for(int m : cx.reach[size_t(p)]) { own.push_back(cx.ms[size_t(m)]); lo.push_back(cx.low[size_t(p)][size_t(m)]); }
            for(int m : cx.reach[size_t(1 - p)]) { opp.push_back(cx.ms[size_t(m)]); lp.push_back(cx.low[size_t(1 - p)][size_t(m)]); }
            cx.kernel[size_t(p)] = std::make_shared<RankRemovalKernel>(cx.n, own, lo, opp, lp);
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
        for(int it = 0; it < iterations; it++, ++done) {
          for(int p = 0; p < 2; p++)
            cfr5(0, p, std::vector<double>(pairs[size_t(p)].size(), 1.0), std::vector<double>(pairs[size_t(1 - p)].size(), 1.0), double(done + 1));
          if(dcfr) discount(double(done + 1));
        }
      }
      int iterations() const { return done; }

      // Player 0's expected value when both play the current strategies (uniform before any solving)
      double value_now() {
        frozen = true;
        const auto v = cfr5(0, 0, std::vector<double>(pairs[0].size(), 1.0), std::vector<double>(pairs[1].size(), 1.0), 1.0);
        frozen = false;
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
      // The fifth-street node reached by a line of action characters ("", "b", "kbr", ...)
      int node5(const std::string & seq) const {
        int t = 0;
        for(char c : seq) {
          const auto & nd = tree5[size_t(t)];
          const auto k = nd.actions.find(c);
          if(k == std::string::npos) throw std::runtime_error("FifthStreetSubgameRef: no node for " + seq);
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
        std::vector<double> K6;
        std::vector<std::array<int, NRANKS>> ms;
        std::vector<double> A;
        std::array<std::vector<uint32_t>, 2> low;
        std::array<std::vector<Hand7>, 2> hands7;
        std::array<std::vector<int>, 2> reach;
        std::array<std::shared_ptr<RankRemovalKernel>, 2> kernel;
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

      // Fifth street
      std::vector<double> cfr5(int t, int p, const std::vector<double> & mine, const std::vector<double> & theirs, double weight) {
        const auto & nd = tree5[size_t(t)];
        const int o = 1 - p;
        if(nd.actor < 0 and nd.folder >= 0) {   // a fold on fifth street
          std::vector<double> v(pairs[size_t(p)].size(), 0.0);
          const size_t n0 = pairs[0].size(), n1 = pairs[1].size();
          for(size_t i = 0; i < n0; i++) for(size_t j = 0; j < n1; j++) {
            const double w = K5[i * n1 + j];
            if(w == 0) continue;
            if(p == 0) v[i] += w * pairs[1][j].f * theirs[j]; else v[j] += w * pairs[0][i].f * theirs[i];
          }
          const double u = (nd.folder == p ? -nd.c[p] : nd.c[o]) * norm5;
          for(size_t h = 0; h < v.size(); h++) v[h] *= u * pairs[size_t(p)][h].f;
          return v;
        }
        if(nd.actor < 0) return sixth(nd.line, p, mine, theirs, weight);
        const int na = int(nd.actions.size()), ap = nd.actor;
        const size_t nh = pairs[size_t(ap)].size();
        std::vector<double> sigma(nh * size_t(na));
        current(regret5[size_t(t)].data(), nh, na, sigma.data());
        if(ap == p) {
          std::vector<std::vector<double>> cv(static_cast<size_t>(na));
          std::vector<double> v(nh, 0.0);
          for(int a = 0; a < na; a++) {
            std::vector<double> m2(nh);
            for(size_t h = 0; h < nh; h++) m2[h] = mine[h] * sigma[h * size_t(na) + size_t(a)];
            cv[size_t(a)] = cfr5(nd.child[size_t(a)], p, m2, theirs, weight);
            for(size_t h = 0; h < nh; h++) v[h] += sigma[h * size_t(na) + size_t(a)] * cv[size_t(a)][h];
          }
          auto & R = regret5[size_t(t)];
          auto & Sm = sum5[size_t(t)];
          if(not frozen) for(size_t h = 0; h < nh; h++) for(int a = 0; a < na; a++) {
            const size_t i = h * size_t(na) + size_t(a);
            R[i] += cv[size_t(a)][h] - v[h];
            Sm[i] += weight * weight * mine[h] * sigma[i];
          }
          return v;
        }
        std::vector<double> v(pairs[size_t(p)].size(), 0.0);
        for(int a = 0; a < na; a++) {
          std::vector<double> t2(nh);
          for(size_t h = 0; h < nh; h++) t2[h] = theirs[h] * sigma[h * size_t(na) + size_t(a)];
          const auto cv = cfr5(nd.child[size_t(a)], p, mine, t2, weight);
          for(size_t h = 0; h < v.size(); h++) v[h] += cv[h];
        }
        return v;
      }
      // The end of a fifth-street line: every pair of sixth cards (in parallel)
      std::vector<double> sixth(int line, int p, const std::vector<double> & mine, const std::vector<double> & theirs, double weight) {
        const size_t nc = contexts.size();
        const int T = std::max(1, threads);
        std::vector<std::vector<double>> part(size_t(T), std::vector<double>(pairs[size_t(p)].size(), 0.0));
        std::atomic<size_t> next{0};
        auto work = [&](int w) {
          for(size_t c; (c = next++) < nc; ) {
            const auto v = cfr6(line, int(c), 0, p, mine, theirs, weight);
            for(size_t h = 0; h < v.size(); h++) part[size_t(w)][h] += v[h];
          }
        };
        if(T == 1) work(0);
        else {
          std::vector<std::future<void>> jobs;
          for(int w = 1; w < T; w++) jobs.push_back(std::async(std::launch::async, work, w));
          work(0);
          for(auto & j : jobs) j.get();
        }
        for(int w = 1; w < T; w++) for(size_t h = 0; h < part[0].size(); h++) part[0][h] += part[size_t(w)][h];
        return part[0];
      }
      std::vector<double> cfr6(int line, int c, int t, int p, const std::vector<double> & mine, const std::vector<double> & theirs, double weight) {
        const Context & cx = contexts[size_t(c)];
        const auto & tr = tree6[size_t(line * 2 + cx.first6)];
        const auto & nd = tr[size_t(t)];
        const int o = 1 - p;
        if(nd.actor < 0) {
          std::vector<double> v(pairs[size_t(p)].size(), 0.0);
          if(nd.folder >= 0) {   // a fold on sixth street
            const size_t n0 = pairs[0].size(), n1 = pairs[1].size();
            for(size_t i = 0; i < n0; i++) for(size_t j = 0; j < n1; j++) {
              const double w = cx.K6[i * n1 + j];
              if(w == 0) continue;
              if(p == 0) v[i] += w * pairs[1][j].f * theirs[j]; else v[j] += w * pairs[0][i].f * theirs[i];
            }
            const double u = (nd.folder == p ? -nd.c[p] : nd.c[o]) * norm6;
            for(size_t h = 0; h < v.size(); h++) v[h] *= u * pairs[size_t(p)][h].f;
            return v;
          }
          // the seventh cards and the showdown
          const size_t M = cx.ms.size();
          std::vector<double> R(M, 0.0);
          for(const auto & hh : cx.hands7[size_t(o)]) R[size_t(hh.m)] += pairs[size_t(o)][size_t(hh.pair)].f * theirs[size_t(hh.pair)];
          const auto & rows = cx.reach[size_t(p)], & cols = cx.reach[size_t(o)];
          std::vector<double> vin(cols.size()), out;
          for(size_t b = 0; b < cols.size(); b++) vin[b] = R[size_t(cols[b])] * cx.A[size_t(cols[b])];
          cx.kernel[size_t(p)]->apply(vin, &out, nullptr);   // + where p wins
          std::vector<double> w(M, 0.0);
          for(size_t a = 0; a < rows.size(); a++) w[size_t(rows[a])] = cx.A[size_t(rows[a])] * out[a];
          const double u = nd.c[0] * cx.C * norm7;   // contributions are equal at a showdown
          for(const auto & hh : cx.hands7[size_t(p)]) v[size_t(hh.pair)] += w[size_t(hh.m)];
          for(size_t h = 0; h < v.size(); h++) v[h] *= u * pairs[size_t(p)][h].f;
          return v;
        }
        const int na = int(nd.actions.size()), ap = nd.actor;
        const size_t nh = pairs[size_t(ap)].size();
        float * R = &regret6[cell(line, c, nd.decision)];
        float * Sm = &sum6[cell(line, c, nd.decision)];
        std::vector<double> sigma(nh * size_t(na));
        current(R, nh, na, sigma.data());
        if(ap == p) {
          std::vector<std::vector<double>> cv(static_cast<size_t>(na));
          std::vector<double> v(nh, 0.0);
          for(int a = 0; a < na; a++) {
            std::vector<double> m2(nh);
            for(size_t h = 0; h < nh; h++) m2[h] = mine[h] * sigma[h * size_t(na) + size_t(a)];
            cv[size_t(a)] = cfr6(line, c, nd.child[size_t(a)], p, m2, theirs, weight);
            for(size_t h = 0; h < nh; h++) v[h] += sigma[h * size_t(na) + size_t(a)] * cv[size_t(a)][h];
          }
          if(not frozen) for(size_t h = 0; h < nh; h++) for(int a = 0; a < na; a++) {
            const size_t i = h * size_t(na) + size_t(a);
            R[i] += float(cv[size_t(a)][h] - v[h]);
            Sm[i] += float(weight * weight * mine[h] * sigma[i]);
          }
          return v;
        }
        std::vector<double> v(pairs[size_t(p)].size(), 0.0);
        for(int a = 0; a < na; a++) {
          std::vector<double> t2(nh);
          for(size_t h = 0; h < nh; h++) t2[h] = theirs[h] * sigma[h * size_t(na) + size_t(a)];
          const auto cv = cfr6(line, c, nd.child[size_t(a)], p, mine, t2, weight);
          for(size_t h = 0; h < v.size(); h++) v[h] += cv[h];
        }
        return v;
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
      bool frozen = false;
  };

}

#endif
