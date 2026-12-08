// Solves the spots of an export_spots file with PokerCFR's subgame solvers (RazzSubgame6.h for sixth street,
// RazzSubgame.h for seventh street) and reports seat 0's value and the exploitability after each budget.
//
//   solve_pokercfr spots/set1.json results/set1_pokercfr.json [iterations, e.g. 50,100,200,400,1000]
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>

#include "json.hpp"
#include "RazzSubgame.h"
#include "RazzSubgame6.h"

using json = nlohmann::json;

namespace {
int rank_of(char c) { return int(std::string("A23456789TJQK").find(c)); }
std::vector<int> budgets(const std::string & s) {
  std::vector<int> out; std::stringstream ss(s); std::string x;
  while(std::getline(ss, x, ',')) out.push_back(std::stoi(x));
  return out;
}
}

// The ranges both solvers get: likelihoods relative to the largest, tiny ones (< 1e-9) dropped
std::array<std::vector<double>, 2> clean_ranges(const json & spot) {
  std::array<std::vector<double>, 2> L;
  for(int p = 0; p < 2; p++) {
    L[p] = spot["likelihood"][p].get<std::vector<double>>();
    double mx = 0;
    for(double x : L[p]) mx = std::max(mx, x);
    for(double & x : L[p]) { x /= mx; if(x < 1e-9) x = 0; }
  }
  return L;
}

int main(int argc, char ** argv) {
  if(argc < 3) { std::cerr << "usage: solve_pokercfr spots.json out.json [budgets]\n"; return 1; }
  const json in = json::parse(std::ifstream(argv[1]));
  const auto steps = budgets(argc > 3 ? argv[3] : "50,100,200,400,1000");
  RAZZ::RazzFullParams params;
  const auto later = RAZZ::StreetGraph::Build(false, params.cap);
  json out = json::array();
  int k = 0;
  for(const auto & spot : in["spots"]) {
    const int street = spot["street"];
    const auto L = clean_ranges(spot);
    std::array<std::array<int, 4>, 2> ups;
    for(int p = 0; p < 2; p++) for(int i = 0; i < 4; i++) ups[size_t(p)][size_t(i)] = rank_of(spot["boards"][p].get<std::string>()[size_t(i)]);
    const double contribution = std::round(10 * spot["contribution"].get<double>()) / 10;
    json r = {{"index", k++}, {"street", street}, {"curve", json::array()}};
    const auto t0 = std::chrono::steady_clock::now();
    auto run = [&](auto & sg) {
      int done = 0;
      for(int b : steps) {
        sg.solve(b - done);
        done = b;
        const auto e = sg.evaluate(sg.average());
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        r["curve"].push_back({{"iterations", b}, {"value_seat0", e.value}, {"exploitability", e.exploitability}, {"seconds", sec}});
        std::cerr << "spot " << r["index"] << " (" << street << "th) " << b << " it: value " << e.value << ", exploitability " << e.exploitability << " (" << sec << " s)\n";
      }
    };
    if(street == 6) {
      RAZZ::SixthStreetSubgame::Spot S; S.ups = ups; S.contribution = contribution; S.first = 0;
      RAZZ::SixthStreetSubgame sg(params, later, S, L, 0.0);
      run(sg);
    } else {
      RAZZ::SeventhStreetSubgame::Spot S; S.ups = ups; S.contribution = contribution; S.first = 0;
      RAZZ::SeventhStreetSubgame sg(params, later, S, L, 0.0);
      run(sg);
    }
    out.push_back(r);
    std::ofstream(argv[2]) << out.dump(1) << "\n";
  }
  return 0;
}
