// PokerCFR's blueprint as the browser pages use it: web/data/strategy/s3..s7.bin(.gz), 3 bytes per information
// set (probabilities x 250; 255 in the first byte: never visited -> uniform). Same numbering as RazzFullGame.
#pragma once
#include <array>
#include <stdexcept>
#include <string>
#include <vector>
#include <zlib.h>

#include "RazzFullMCCFR.h"

class Blueprint {
  public:
    explicit Blueprint(const RAZZ::RazzFullGame & g, const std::string & dir) : game(g) {
      for(int st = 3; st <= 7; st++) {
        const std::string path = dir + "/s" + std::to_string(st) + ".bin.gz";
        gzFile f = gzopen(path.c_str(), "rb");
        if(not f) throw std::runtime_error("Cannot open " + path);
        std::vector<uint8_t> & b = bytes[size_t(st)];
        uint8_t buf[1 << 16];
        int n;
        while((n = gzread(f, buf, sizeof buf)) > 0) b.insert(b.end(), buf, buf + n);
        gzclose(f);
        const auto L = g.layout();
        if(b.size() != 3 * (L.start[size_t(st) + 1] - L.start[size_t(st)])) throw std::runtime_error("Unexpected size of " + path);
      }
    }
    // Action probabilities at a state (the player to act, as the blueprint plays)
    std::array<double, 3> probabilities(const RAZZ::RazzFullGame::State & s) const {
      const size_t I = game.infoset(s);
      const int st = s.street, na = game.num_actions(s);
      const uint8_t * p = &bytes[size_t(st)][3 * (I - game.layout().start[size_t(st)])];
      std::array<double, 3> out{0, 0, 0};
      double total = 0;
      if(p[0] != 255) for(int a = 0; a < na; a++) total += (out[size_t(a)] = p[a]);
      if(total <= 0) for(int a = 0; a < na; a++) out[size_t(a)] = 1.0 / na;
      else for(int a = 0; a < na; a++) out[size_t(a)] /= total;
      return out;
    }
  private:
    const RAZZ::RazzFullGame & game;
    std::array<std::vector<uint8_t>, 8> bytes;
};
