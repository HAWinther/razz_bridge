#ifndef RANKREMOVALKERNEL_HEADER
#define RANKREMOVALKERNEL_HEADER

//=====================================================================================
// Showdown and fold values with exact card removal in O(M) instead of O(M^2).
//
// Own hands x and opponent hands y are multisets of ranks (at most 3 cards here), drawn from n_r unseen cards
// of each rank r. The number of ways both can be dealt together is
//     prod_r (n_r)_(x_r + y_r) = A_x * B_y * prod_r (1 + g_r(x_r, y_r)),
//     A_x = prod_r (n_r)_(x_r),  B_y = prod_r (n_r)_(y_r),  g_r(a, b) = (n_r - a)_b / (n_r)_b - 1,
// where (n)_k = n (n-1) ... (n-k+1) and g_r = 0 unless both hold rank r. Expanding the product over the ranks of
// x (at most 3, so at most 8 subsets S) gives
//     sum_y v_y prod_r (1 + g_r) = sum_{S subset of ranks(x)} sum_{y holding every rank of S} v_y prod_{r in S} g_r(x_r, y_r),
// and the inner sum only depends on S and on how many cards of each rank in S the opponent holds. So the
// opponent's hands are grouped into buckets (S, counts on S), each sorted by hand strength; with running totals,
// every own hand needs about 20 bucket lookups, and the positions where the opponent's hands become better or
// worse are found once, when the kernel is built.
//
//   apply(v, signed_out, unsigned_out): for every own hand x
//     unsigned_out[x] = sum_y v_y prod_r (1 + g_r(x_r, y_r))
//     signed_out[x]   = the same with +1 where x is better (lower) than y, -1 where worse, 0 for a tie
// The caller multiplies by its own factors (A_x, B_y inside v, likelihoods, normalisation).
//=====================================================================================

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace RAZZ {

  class RankRemovalKernel {
    public:
      static constexpr int R = 13;
      using Counts = std::array<int, R>;

      RankRemovalKernel(const std::array<int, R> & unseen, const std::vector<Counts> & own, const std::vector<uint32_t> & own_low,
                        const std::vector<Counts> & opp, const std::vector<uint32_t> & opp_low) {
        n = unseen;
        nopp = opp.size();
        // Buckets of the opponent's hands: key = the ranks of S with the opponent's counts there
        std::map<uint64_t, int> id;
        std::vector<std::vector<int>> members;
        auto key_of = [](const std::vector<std::pair<int, int>> & rc) { uint64_t k = 1; for(auto [r, c] : rc) k = k * 64 + uint64_t(r * 4 + c); return k; };
        auto bucket = [&](uint64_t k) {
          auto it = id.find(k);
          if(it != id.end()) return it->second;
          const int b = int(members.size());
          id[k] = b;
          members.emplace_back();
          return b;
        };
        bucket(key_of({}));   // bucket 0: every hand
        std::map<uint64_t, std::vector<std::pair<int, std::vector<std::pair<int, int>>>>> by_ranks;   // rank set -> (bucket, counts)
        for(size_t y = 0; y < opp.size(); y++) {
          std::vector<std::pair<int, int>> rc;
          for(int r = 0; r < R; r++) if(opp[y][size_t(r)] > 0) rc.push_back({r, opp[y][size_t(r)]});
          const unsigned m = unsigned(rc.size());
          for(unsigned mask = 0; mask < (1u << m); mask++) {
            std::vector<std::pair<int, int>> sub;
            for(unsigned j = 0; j < m; j++) if(mask & (1u << j)) sub.push_back(rc[j]);
            const uint64_t k = key_of(sub);
            const bool fresh = id.find(k) == id.end();
            const int b = bucket(k);
            members[size_t(b)].push_back(int(y));
            if(fresh and not sub.empty()) {
              std::vector<std::pair<int, int>> ranks_only;
              for(auto [r, c] : sub) ranks_only.push_back({r, 0});
              by_ranks[key_of(ranks_only)].push_back({b, sub});
            }
          }
        }
        // Flatten, each bucket sorted by the opponent's strength
        start.assign(members.size() + 1, 0);
        for(size_t b = 0; b < members.size(); b++) {
          auto & ms = members[b];
          std::stable_sort(ms.begin(), ms.end(), [&](int a, int c) { return opp_low[size_t(a)] < opp_low[size_t(c)]; });
          start[b + 1] = start[b] + ms.size();
          for(int y : ms) { order.push_back(y); low_sorted.push_back(opp_low[size_t(y)]); }
        }
        // Terms of every own hand
        term_start.assign(own.size() + 1, 0);
        for(size_t x = 0; x < own.size(); x++) {
          std::vector<int> ranks;
          for(int r = 0; r < R; r++) if(own[x][size_t(r)] > 0) ranks.push_back(r);
          const unsigned m = unsigned(ranks.size());
          for(unsigned mask = 0; mask < (1u << m); mask++) {
            std::vector<std::pair<int, int>> ranks_only;
            for(unsigned j = 0; j < m; j++) if(mask & (1u << j)) ranks_only.push_back({ranks[j], 0});
            auto add = [&](int b, double coef) {
              Term t;
              t.coef = coef;
              t.base = uint32_t(start[size_t(b)] + size_t(b));
              t.len = uint32_t(start[size_t(b) + 1] - start[size_t(b)]);
              const auto first = low_sorted.begin() + std::ptrdiff_t(start[size_t(b)]), last = low_sorted.begin() + std::ptrdiff_t(start[size_t(b) + 1]);
              t.lt = uint32_t(std::lower_bound(first, last, own_low[x]) - first);   // opponent hands better than x
              t.le = uint32_t(std::upper_bound(first, last, own_low[x]) - first);   // ... better or equal
              terms.push_back(t);
            };
            if(ranks_only.empty()) { add(0, 1.0); continue; }
            auto it = by_ranks.find(key_of(ranks_only));
            if(it == by_ranks.end()) continue;
            for(const auto & [b, counts] : it->second) {
              double coef = 1;
              for(auto [r, c] : counts) coef *= g(r, own[x][size_t(r)], c);
              if(coef != 0) add(b, coef);
            }
          }
          term_start[x + 1] = terms.size();
        }
      }

      size_t num_terms() const { return terms.size(); }

      // v: one value per opponent hand. Either output may be null.
      void apply(const std::vector<double> & v, std::vector<double> * signed_out, std::vector<double> * unsigned_out) const {
        const size_t nb = start.size() - 1;
        thread_local std::vector<double> prefix;   // running totals (one buffer per thread)
        prefix.resize(order.size() + nb);
        // Running totals per bucket: prefix[start[b] + b + k] = sum of the first k members
        for(size_t b = 0; b < nb; b++) {
          double s = 0;
          double * P = &prefix[start[b] + b];
          P[0] = 0;
          for(size_t k = start[b]; k < start[b + 1]; k++) { s += v[size_t(order[k])]; P[k - start[b] + 1] = s; }
        }
        const size_t nx = term_start.size() - 1;
        if(signed_out) signed_out->resize(nx);
        if(unsigned_out) unsigned_out->resize(nx);
        const double * P = prefix.data();
        const Term * T = terms.data();
        if(signed_out and not unsigned_out) {
          for(size_t x = 0; x < nx; x++) {
            double sg = 0;
            for(size_t k = term_start[x]; k < term_start[x + 1]; k++) {
              const Term & t = T[k];
              const double * Q = P + t.base;
              sg += t.coef * ((Q[t.len] - Q[t.le]) - Q[t.lt]);
            }
            (*signed_out)[x] = sg;
          }
          return;
        }
        if(unsigned_out and not signed_out) {
          for(size_t x = 0; x < nx; x++) {
            double us = 0;
            for(size_t k = term_start[x]; k < term_start[x + 1]; k++) us += T[k].coef * P[T[k].base + T[k].len];
            (*unsigned_out)[x] = us;
          }
          return;
        }
        for(size_t x = 0; x < nx; x++) {
          double sg = 0, us = 0;
          for(size_t k = term_start[x]; k < term_start[x + 1]; k++) {
            const Term & t = T[k];
            const double * Q = P + t.base;
            us += t.coef * Q[t.len];
            sg += t.coef * ((Q[t.len] - Q[t.le]) - Q[t.lt]);
          }
          if(signed_out) (*signed_out)[x] = sg;
          if(unsigned_out) (*unsigned_out)[x] = us;
        }
      }

    private:
      struct Term { double coef; uint32_t base, len, lt, le; };   // base: the bucket's running totals in prefix
      std::array<int, R> n{};
      size_t nopp = 0;
      std::vector<size_t> start;           // bucket b's members: order[start[b] .. start[b + 1])
      std::vector<int> order;
      std::vector<uint32_t> low_sorted;
      std::vector<Term> terms;
      std::vector<size_t> term_start;

      static double fall(int nn, int k) { double w = 1; for(int i = 0; i < k; i++) w *= double(nn - i); return nn >= k ? w : 0.0; }
      double g(int r, int a, int b) const { return fall(n[size_t(r)] - a, b) / fall(n[size_t(r)], b) - 1.0; }
  };

}

#endif
