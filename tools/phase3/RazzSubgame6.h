#ifndef RAZZSUBGAME6_HEADER
#define RAZZSUBGAME6_HEADER

//=====================================================================================
// Sixth AND seventh street solved on the fly with exact cards (see RazzSubgame.h for seventh street alone).
//
// At the start of sixth street each player has two hidden down cards (91 possible pairs of ranks) and four
// upcards. The subgame: sixth-street betting; then each player gets a seventh card face down (chance); then
// seventh-street betting and the showdown. Perfect recall: on seventh street a player's hand is (down pair,
// seventh card), up to 91 x 13.
//
// Card removal is exact. The probability of a deal is proportional to
//     L0(pair0) / pair0! * L1(pair1) / pair1! * prod_r (n_r)_(t_r)
// where L are the blueprint likelihoods of the pairs, pair! = 2 for a pair of equal ranks, n_r = cards of rank r
// not showing, t_r = how many of them the two players hold together, and (n)_(t) = n (n-1) ... (n-t+1).
// So the showdown values only depend on the two players' 3-card multisets (up to 455 each), and
// RankRemovalKernel.h computes them in O(455) per ending instead of O(455^2) (about 6x faster overall).
// threads > 1: subtrees near the root of sixth street are solved in parallel (same results).
//=====================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <vector>

#include "Evaluator.h"
#include "RazzCFR.h"
#include "RazzFullMCCFR.h"
#include "RankRemovalKernel.h"

namespace RAZZ {

  class SixthStreetSubgame {
    public:
      struct Spot {
        std::array<std::array<int, 4>, 2> ups;   // each player's four upcards after sixth street's card
        double contribution = 0;                 // each player's contribution when sixth street starts
        int first = 0;                           // who acts first (the same on seventh street: the boards do not change)
      };
      struct TreeNode {
        int street = 6, actor = -1, graph_node = -1, folder = -1;   // actor -1: terminal (folder -1: showdown); street 6 terminal with folder -1 = chance -> child[0]
        double c[2] = {0, 0};
        int initiative = -1;                     // seventh street: who bet or raised last on sixth street (-1: nobody)
        double street_start = 0;                 // each player's contribution when this node's street started
        std::string actions;
        std::vector<int> child;
      };
      struct Pair { int a, b; double f; };            // f = likelihood / pair!
      struct Hand7 { int pair, c, multiset; };       // a seventh-street hand of one player

      SixthStreetSubgame(const RazzFullParams & params, const StreetGraph & later, const Spot & spot,
                         const std::array<std::vector<double>, 2> & pair_likelihood, double min_weight = 1e-9)
        : P(params), G(later), S(spot) {
        std::array<int, NRANKS> visible{};
        for(int p = 0; p < 2; p++) for(int r : S.ups[p]) visible[r]++;
        for(int r = 0; r < NRANKS; r++) n[r] = 4 - visible[r];
        int k = 0;
        for(int a = 0; a < NRANKS; a++) for(int b = a; b < NRANKS; b++) pair_index[a][b] = pair_index[b][a] = k++;
        // multisets of three ranks
        for(int a = 0; a < NRANKS; a++) for(int b = a; b < NRANKS; b++) for(int c = b; c < NRANKS; c++) {
          std::array<int, NRANKS> cnt{};
          cnt[a]++; cnt[b]++; cnt[c]++;
          bool ok = true;
          for(int r = 0; r < NRANKS; r++) ok = ok and cnt[r] <= n[r];
          if(not ok) continue;
          multiset_id[a][b][c] = int(ms.size());
          ms.push_back(cnt);
        }
        // pairs and seventh-street hands
        const auto & H = EVALUATORS::GetRankCountHash();
        const auto & low7 = SevenCardLowTable();
        for(int p = 0; p < 2; p++) {
          double total = 0;
          std::vector<Pair> list;
          for(int a = 0; a < NRANKS; a++) for(int b = a; b < NRANKS; b++) {
            if(n[a] < 1 + (a == b) or n[b] < 1) continue;
            const double w = pair_likelihood[p][pair_index[a][b]] * fall(n[a], a == b ? 2 : 1) * (a == b ? 1 : fall(n[b], 1));
            if(w <= 0) continue;
            list.push_back({a, b, pair_likelihood[p][pair_index[a][b]] / (a == b ? 2.0 : 1.0)});
            total += w;
          }
          for(auto & q : list) {
            const double w = q.f * (q.a == q.b ? 2.0 : 1.0) * fall(n[q.a], q.a == q.b ? 2 : 1) * (q.a == q.b ? 1 : fall(n[q.b], 1));
            if(w >= min_weight * total) pairs[p].push_back(q);
          }
          if(pairs[p].empty()) throw std::runtime_error("SixthStreetSubgame: empty range");
          for(size_t i = 0; i < pairs[p].size(); i++) for(int c = 0; c < NRANKS; c++) {
            const int a = pairs[p][i].a, b = pairs[p][i].b;
            if(n[c] - (a == c) - (b == c) <= 0) continue;
            int r3[3] = {a, b, c};
            std::sort(r3, r3 + 3);
            hands7[p].push_back({int(i), c, multiset_id[r3[0]][r3[1]][r3[2]]});
          }
          lows[p].resize(ms.size());
          for(size_t m = 0; m < ms.size(); m++) {
            std::array<uint8_t, NRANKS> all{};
            for(int r = 0; r < NRANKS; r++) all[r] = uint8_t(ms[m][r]);
            for(int x : S.ups[p]) all[x]++;
            lows[p][m] = low7[H.hash(all, 7)];
          }
        }
        // Showdown and fold values with exact card removal (RankRemovalKernel: no M x M tables)
        const size_t M = ms.size();
        A.assign(M, 1.0);
        std::vector<std::array<int, NRANKS>> counts(M);
        for(size_t m = 0; m < M; m++) {
          for(int r = 0; r < NRANKS; r++) { counts[m][size_t(r)] = ms[m][r]; A[m] *= fall(n[r], ms[m][r]); }
        }
        for(int p = 0; p < 2; p++)
          kernel[p] = std::make_unique<RankRemovalKernel>(n, counts, lows[p], counts, lows[1 - p]);
        // sixth-street fold values: K6(pair0, pair1) * f1, normalisation
        const size_t n0 = pairs[0].size(), n1 = pairs[1].size();
        K6.assign(n0 * n1, 0.0);
        double Z = 0;
        for(size_t i = 0; i < n0; i++) for(size_t j = 0; j < n1; j++) {
          std::array<int, NRANKS> t{};
          t[pairs[0][i].a]++; t[pairs[0][i].b]++; t[pairs[1][j].a]++; t[pairs[1][j].b]++;
          double w = 1;
          for(int r = 0; r < NRANKS and w > 0; r++) w *= fall(n[r], t[r]);
          K6[i * n1 + j] = w;
          Z += pairs[0][i].f * pairs[1][j].f * w;
        }
        norm = 1.0 / Z;
        // the two seventh cards: (unseen - 4) x (unseen - 5) ordered ways, the same for every pair of pairs
        int unseen = 0;
        for(int r = 0; r < NRANKS; r++) unseen += n[r];
        norm7 = norm / (double(unseen - 4) * double(unseen - 5));
        build(0, 6, S.contribution, S.contribution, -1, -1, S.contribution);
        regret.resize(tree.size());
        sum.resize(tree.size());
        for(size_t t = 0; t < tree.size(); t++) if(tree[t].actor >= 0) {
          const size_t nh = tree[t].street == 6 ? pairs[tree[t].actor].size() : hands7[tree[t].actor].size();
          regret[t].assign(nh * tree[t].actions.size(), 0.0);
          sum[t].assign(nh * tree[t].actions.size(), 0.0);
        }
      }

      const std::vector<Pair> & range6(int p) const { return pairs[p]; }
      const std::vector<Hand7> & range7(int p) const { return hands7[p]; }
      const std::vector<TreeNode> & nodes() const { return tree; }
      int num_hands(int p, int street) const { return int(street == 6 ? pairs[p].size() : hands7[p].size()); }

      // Discounted CFR (alpha 1.5, beta 0, gamma 2; Brown & Sandholm 2019) instead of CFR+: converges faster here
      bool dcfr = true;
      int threads = 1;           // > 1: subtrees near the root of sixth street are solved in parallel
      int parallel_depth = 2;

      // Safe re-solving (Burch, Johanson & Bowling 2014; Brown & Sandholm 2017): protect player `safe` against an
      // opponent who reached this spot differently than the ranges say. At the root the opponent may, with each
      // pair, take the value `alt` (its best-response value against the original strategy, from
      // best_response_values) instead of entering; the re-solved strategy then does no worse than the original
      // against any of the opponent's pairs. The opponent's ranges become the gadget's prior.
      void set_safe(int protected_player, const std::vector<double> & alt_values) {
        safe = protected_player;
        alt = alt_values;
        if(safe >= 0 and alt.size() != pairs[size_t(1 - safe)].size()) throw std::runtime_error("SixthStreetSubgame: alternative values per pair needed");
        gadget.assign(alt.size() * 2, 0.0);
      }
      // How often the opponent enters (with the gadget), per pair
      std::vector<double> entering() const {
        std::vector<double> e(gadget.size() / 2, 1.0);
        for(size_t h = 0; h < e.size(); h++) {
          const double a = std::max(0.0, gadget[2 * h]), b = std::max(0.0, gadget[2 * h + 1]);
          e[h] = a + b > 0 ? a / (a + b) : 0.5;
        }
        return e;
      }

      void solve(int iterations) {
        for(int it = 0; it < iterations; it++, ++done) {
          for(int p = 0; p < 2; p++) {
            std::vector<double> mine(pairs[p].size(), 1.0), theirs(pairs[1 - p].size(), 1.0);
            if(safe < 0) { cfr(0, p, mine, theirs, double(done + 1)); continue; }
            const auto e = entering();
            if(p == safe) { cfr(0, p, mine, e, double(done + 1)); continue; }
            const auto cv = cfr(0, p, e, theirs, double(done + 1));   // the opponent: enter or take the alternative
            for(size_t h = 0; h < cv.size(); h++) {
              const double v = e[h] * cv[h] + (1 - e[h]) * alt[h];
              gadget[2 * h] += cv[h] - v;
              gadget[2 * h + 1] += alt[h] - v;
            }
          }
          if(dcfr) discount(double(done + 1));
        }
      }
      int iterations() const { return done; }

      // Strategy: probs(player, tree node, hand index (a pair on 6th, a Hand7 on 7th), out)
      using Strategy = std::function<void(int, int, int, double *)>;
      Strategy average() const {
        return [this](int, int t, int h, double * out) {
          const int na = int(tree[size_t(t)].actions.size());
          double tot = 0;
          for(int a = 0; a < na; a++) tot += sum[size_t(t)][size_t(h) * na + a];
          for(int a = 0; a < na; a++) out[a] = tot > 0 ? sum[size_t(t)][size_t(h) * na + a] / tot : 1.0 / na;
        };
      }
      // Each pair's value for player p when p best-responds to s (per pair, as the solver's values: with the
      // pair's prior and the normalisation)
      std::vector<double> best_response_values(int p, const Strategy & s) const {
        return walk(0, p, s, std::vector<double>(pairs[size_t(1 - p)].size(), 1.0), true, nullptr, {});
      }
      // Each pair's counterfactual value for player p when both follow s
      std::vector<double> counterfactual_values(int p, const Strategy & s) const {
        return walk(0, p, s, std::vector<double>(pairs[size_t(1 - p)].size(), 1.0), false, nullptr, {});
      }
      struct Result { double value = 0, exploitability = 0; };
      Result evaluate(const Strategy & s) const {
        Result r;
        const auto v0 = walk(0, 0, s, std::vector<double>(pairs[1].size(), 1.0), false, &r.value, std::vector<double>(pairs[0].size(), 1.0));
        (void)v0;
        double b0 = 0, b1 = 0;
        for(double x : walk(0, 0, s, std::vector<double>(pairs[1].size(), 1.0), true, nullptr, {})) b0 += x;
        for(double x : walk(0, 1, s, std::vector<double>(pairs[0].size(), 1.0), true, nullptr, {})) b1 += x;
        r.exploitability = 0.5 * ((b0 - r.value) + (b1 + r.value));
        return r;
      }

    private:
      static double fall(int nn, int t) { double w = 1; for(int i = 0; i < t; i++) w *= double(nn - i); return nn >= t ? w : 0.0; }

      int build(int gnode, int street, double c0, double c1, int aggressor, int initiative, double street_start) {
        const int id = int(tree.size());
        tree.push_back({});
        const auto & gn = G.nodes[size_t(gnode)];
        TreeNode t;
        t.street = street;
        t.graph_node = gnode;
        t.actor = gn.actor == 0 ? S.first : 1 - S.first;
        t.c[0] = c0; t.c[1] = c1;
        t.initiative = initiative;
        t.street_start = street_start;
        t.actions = gn.actions;
        for(size_t a = 0; a < gn.actions.size(); a++) {
          const char ch = gn.actions[a];
          double c[2] = {c0, c1};
          const double top = std::max(c0, c1);
          if(ch == 'f') { t.child.push_back(leaf(street, t.actor, c0, c1)); continue; }
          int agg = aggressor;
          if(ch == 'b' or ch == 'r') { c[t.actor] = top + P.big_bet; agg = t.actor; }
          if(ch == 'c') c[t.actor] = top;
          if(gn.next[a] >= 0) t.child.push_back(build(gn.next[a], street, c[0], c[1], agg, initiative, street_start));
          else if(street == 6) {
            // sixth street over: deal the seventh cards (chance node), then seventh street
            const int chance = leaf(6, -1, c[0], c[1]);
            const int root7 = build(0, 7, c[0], c[1], -1, agg, c[0]);
            tree[size_t(chance)].child.push_back(root7);
            t.child.push_back(chance);
          } else t.child.push_back(leaf(7, -1, c[0], c[1]));
        }
        tree[size_t(id)] = t;
        return id;
      }
      int leaf(int street, int folder, double c0, double c1) {
        TreeNode t;
        t.street = street; t.folder = folder; t.c[0] = c0; t.c[1] = c1;
        tree.push_back(t);
        return int(tree.size()) - 1;
      }
      bool is_chance(int t) const { return tree[size_t(t)].actor < 0 and tree[size_t(t)].street == 6 and tree[size_t(t)].folder < 0; }

      // Terminal values for player p's hands (pairs on 6th, Hand7 on 7th), given the opponent's reach
      std::vector<double> terminal(int t, int p, const std::vector<double> & theirs) const {
        const auto & nd = tree[size_t(t)];
        const int o = 1 - p;
        if(nd.street == 6) {   // a fold on sixth street
          const size_t n0 = pairs[0].size(), n1 = pairs[1].size();
          std::vector<double> v(pairs[p].size(), 0.0);
          for(size_t i = 0; i < n0; i++) for(size_t j = 0; j < n1; j++) {
            const double w = K6[i * n1 + j];
            if(p == 0) v[i] += w * pairs[1][j].f * theirs[j]; else v[j] += w * pairs[0][i].f * theirs[i];
          }
          const double u = (nd.folder == p ? -nd.c[p] : nd.c[o]) * norm;
          for(size_t i = 0; i < v.size(); i++) v[i] *= u * pairs[p][i].f;
          return v;
        }
        // seventh street: aggregate the opponent by multiset, then the kernel
        const size_t M = ms.size();
        std::vector<double> R(M, 0.0), w;
        for(size_t h = 0; h < hands7[o].size(); h++) R[size_t(hands7[o][h].multiset)] += pairs[o][size_t(hands7[o][h].pair)].f * theirs[h];
        for(size_t m = 0; m < M; m++) R[m] *= A[m];
        double u;
        if(nd.folder >= 0) {
          kernel[p]->apply(R, nullptr, &w);
          u = nd.folder == p ? -nd.c[p] : nd.c[o];
        } else {
          kernel[p]->apply(R, &w, nullptr);   // + where p wins
          u = nd.c[0];                         // contributions are equal at a showdown
        }
        std::vector<double> v(hands7[p].size());
        for(size_t h = 0; h < v.size(); h++) v[h] = u * norm7 * pairs[p][size_t(hands7[p][h].pair)].f * A[size_t(hands7[p][h].multiset)] * w[size_t(hands7[p][h].multiset)];
        return v;
      }
      // Sixth-street reach (per pair) -> seventh-street reach (per Hand7): the card itself is in K
      std::vector<double> expand(int p, const std::vector<double> & r6) const {
        std::vector<double> r7(hands7[p].size());
        for(size_t h = 0; h < r7.size(); h++) r7[h] = r6[size_t(hands7[p][h].pair)];
        return r7;
      }
      std::vector<double> collapse(int p, const std::vector<double> & v7) const {
        std::vector<double> v6(pairs[p].size(), 0.0);
        for(size_t h = 0; h < v7.size(); h++) v6[size_t(hands7[p][h].pair)] += v7[h];
        return v6;
      }
      void discount(double t) {
        const double pos = std::pow(t, 1.5) / (std::pow(t, 1.5) + 1);
        for(auto & r : gadget) r *= r > 0 ? pos : 0.5;
        for(auto & R : regret) for(auto & r : R) r *= r > 0 ? pos : 0.5;
      }
      void current(int t, int h, double * out) const {
        const int na = int(tree[size_t(t)].actions.size());
        double tot = 0;
        for(int a = 0; a < na; a++) tot += std::max(0.0, regret[size_t(t)][size_t(h) * na + a]);
        for(int a = 0; a < na; a++) out[a] = tot > 0 ? std::max(0.0, regret[size_t(t)][size_t(h) * na + a]) / tot : 1.0 / na;
      }
      std::vector<double> cfr(int t, int p, const std::vector<double> & mine, const std::vector<double> & theirs, double weight, int depth = 0) {
        const auto & nd = tree[size_t(t)];
        if(is_chance(t)) return collapse(p, cfr(nd.child[0], p, expand(p, mine), expand(1 - p, theirs), weight, depth + 1));
        if(nd.actor < 0) return terminal(t, p, theirs);
        const int na = int(nd.actions.size()), ap = nd.actor;
        const size_t nh = size_t(num_hands(ap, nd.street));
        std::vector<double> sigma(nh * na);
        for(size_t h = 0; h < nh; h++) current(t, int(h), &sigma[h * na]);
        if(ap == p) {
          std::vector<std::vector<double>> cv(na), m2(na, std::vector<double>(nh));
          std::vector<double> v(nh, 0.0);
          for(int a = 0; a < na; a++) for(size_t h = 0; h < nh; h++) m2[a][h] = mine[h] * sigma[h * na + a];
          children(nd, depth, cv, [&](int a) { return cfr(nd.child[a], p, m2[a], theirs, weight, depth + 1); });
          for(int a = 0; a < na; a++) for(size_t h = 0; h < nh; h++) v[h] += sigma[h * na + a] * cv[a][h];
          for(size_t h = 0; h < nh; h++) for(int a = 0; a < na; a++) {
            auto & r = regret[size_t(t)][h * na + a];
            r = dcfr ? r + cv[a][h] - v[h] : std::max(0.0, r + cv[a][h] - v[h]);
            sum[size_t(t)][h * na + a] += (dcfr ? weight * weight : weight) * mine[h] * sigma[h * na + a];
          }
          return v;
        }
        std::vector<double> v(size_t(num_hands(p, nd.street)), 0.0);
        std::vector<std::vector<double>> cv(na), t2(na, std::vector<double>(nh));
        for(int a = 0; a < na; a++) for(size_t h = 0; h < nh; h++) t2[a][h] = theirs[h] * sigma[h * na + a];
        children(nd, depth, cv, [&](int a) { return cfr(nd.child[a], p, mine, t2[a], weight, depth + 1); });
        for(int a = 0; a < na; a++) for(size_t h = 0; h < v.size(); h++) v[h] += cv[a][h];
        return v;
      }
      // The children of a node: on sixth street near the root in parallel (each subtree has its own nodes)
      template <class F> void children(const TreeNode & nd, int depth, std::vector<std::vector<double>> & cv, F && f) {
        const int na = int(nd.actions.size());
        if(threads <= 1 or nd.street != 6 or depth >= parallel_depth) { for(int a = 0; a < na; a++) cv[size_t(a)] = f(a); return; }
        std::vector<std::future<std::vector<double>>> jobs;
        for(int a = 1; a < na; a++) jobs.push_back(std::async(std::launch::async, f, a));
        cv[0] = f(0);
        for(int a = 1; a < na; a++) cv[size_t(a)] = jobs[size_t(a - 1)].get();
      }
      // Values for player p's hands against s; best = true: p plays a best response; value: if set, player 0's
      // value with both following s (then `mine` is p's reach)
      std::vector<double> walk(int t, int p, const Strategy & s, const std::vector<double> & theirs, bool best, double * value, const std::vector<double> & mine) const {
        const auto & nd = tree[size_t(t)];
        if(is_chance(t)) {
          const auto v7 = walk(nd.child[0], p, s, expand(1 - p, theirs), best, value, mine.empty() ? mine : expand(p, mine));
          return collapse(p, v7);
        }
        if(nd.actor < 0) {
          auto v = terminal(t, p, theirs);
          if(value) for(size_t h = 0; h < v.size(); h++) *value += mine[h] * v[h];
          return v;
        }
        const int na = int(nd.actions.size()), ap = nd.actor;
        const size_t nh = size_t(num_hands(ap, nd.street));
        double st[8];
        std::vector<double> v(size_t(num_hands(p, nd.street)), best and ap == p ? -1e300 : 0.0);
        for(int a = 0; a < na; a++) {
          if(ap == p) {
            std::vector<double> m2;
            if(value) { m2 = mine; for(size_t h = 0; h < nh; h++) { s(ap, t, int(h), st); m2[h] *= st[a]; } }
            const auto cv = walk(nd.child[a], p, s, theirs, best, value, m2);
            for(size_t h = 0; h < nh; h++) {
              if(best) v[h] = std::max(v[h], cv[h]);
              else { s(ap, t, int(h), st); v[h] += st[a] * cv[h]; }
            }
          } else {
            std::vector<double> t2 = theirs;
            for(size_t h = 0; h < nh; h++) { s(ap, t, int(h), st); t2[h] *= st[a]; }
            const auto cv = walk(nd.child[a], p, s, t2, best, value, mine);
            for(size_t h = 0; h < v.size(); h++) v[h] += cv[h];
          }
        }
        return v;
      }

      RazzFullParams P;
      const StreetGraph & G;
      Spot S;
      std::array<int, NRANKS> n{};
      int pair_index[NRANKS][NRANKS];
      int multiset_id[NRANKS][NRANKS][NRANKS];
      std::vector<std::array<int, NRANKS>> ms;
      std::array<std::vector<Pair>, 2> pairs;
      std::array<std::vector<Hand7>, 2> hands7;
      std::array<std::vector<uint32_t>, 2> lows;
      std::vector<double> K6;  // sixth-street fold values
      std::vector<double> A;   // prod_r (n_r)_(m_r) per multiset
      std::array<std::unique_ptr<RankRemovalKernel>, 2> kernel;
      double norm = 1, norm7 = 1;
      std::vector<TreeNode> tree;
      std::vector<std::vector<double>> regret, sum;
      int safe = -1;                  // the protected player (-1: plain re-solving)
      std::vector<double> alt, gadget; // the opponent's alternative values; gadget regrets (enter, take) per pair
      int done = 0;
  };
}

#endif
