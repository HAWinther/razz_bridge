const fs = require('fs'), zlib = require('zlib');
const NEW = require('/home/claude/gh/PokerCFR/web/src/razz_engine.js');
const OLD = require('/tmp/razz_engine_orig.js');
const man = JSON.parse(fs.readFileSync('/home/claude/gh/PokerCFR/web/data/strategy/manifest.json'));
const later = man.graphs.later, params = man.params;
const spots = JSON.parse(fs.readFileSync('razz_bridge/spots/set1.json')).spots;
const R = "A23456789TJQK";
const iters = +(process.argv[2] || 40);
let tOld = 0, tNew = 0, worst = 0;
spots.forEach((sp, i) => {
  if (sp.street !== 6) return;
  const L = sp.likelihood.map(l => { const m = Math.max(...l); return l.map(x => x / m < 1e-9 ? 0 : x / m); });
  const spot = { ups: sp.boards.map(b => [...b].map(c => R.indexOf(c))), contribution: Math.round(10 * sp.contribution) / 10, first: 0 };
  let t0 = Date.now(); const a = OLD.SixthStreet(later, params, spot, L, 0); a.solve(iters); const ta = Date.now() - t0;
  t0 = Date.now(); const b = NEW.SixthStreet(later, params, spot, L, 0); b.solve(iters); const tb = Date.now() - t0;
  const sa = a.exportSolution().sum, sb = b.exportSolution().sum;
  let d = 0;
  sa.forEach((x, t) => { if (!x) return; const na = a.tree[t].actions.length;
    for (let h = 0; h < x.length / na; h++) { let ta2 = 0, tb2 = 0; for (let k = 0; k < na; k++) { ta2 += x[h * na + k]; tb2 += sb[t][h * na + k]; }
      for (let k = 0; k < na; k++) if (ta2 > 0) d = Math.max(d, Math.abs(x[h * na + k] / ta2 - sb[t][h * na + k] / tb2)); } });
  worst = Math.max(worst, d); tOld += ta; tNew += tb;
  console.log(`spot ${i}: ${ta} ms / ${tb} ms (${(ta / tb).toFixed(1)}x), largest strategy difference ${d.toExponential(1)}`);
});
console.log(`${iters} iterations: total ${tOld} ms / ${tNew} ms (${(tOld / tNew).toFixed(1)}x faster); largest difference ${worst.toExponential(1)}`);
