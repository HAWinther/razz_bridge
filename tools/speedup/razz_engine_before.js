// The razz game and its information sets, exactly as RazzFullMCCFR.h numbers them (checked against C++ test vectors).
const RazzEngine = (() => {
  const GROUP = [0, 0, 0, 0, 0, 1, 2, 3, 4, 4, 5, 5, 6];
  const POT_LIMITS = [1, 2, 3.5, 5.5, 8.5, 13];
  const f = Math.fround;
  const pairIdx = (a, b) => { if (a > b) [a, b] = [b, a]; return 13 * a - a * (a - 1) / 2 + (b - a); };
  // index of a sorted 4-rank multiset (lexicographic order, at most 4 of a rank)
  const M4 = new Int32Array(13 ** 4).fill(-1);
  { let n = 0; const rec = (cur, from) => {
      if (cur.length === 4) { M4[((cur[0] * 13 + cur[1]) * 13 + cur[2]) * 13 + cur[3]] = n++; return; }
      for (let r = from; r < 13; r++) { if (cur.filter(x => x === r).length >= 4) continue; cur.push(r); rec(cur, r); cur.pop(); }
    }; rec([], 0); }
  const idx4 = rs => { const s = [...rs].sort((x, y) => x - y); return M4[((s[0] * 13 + s[1]) * 13 + s[2]) * 13 + s[3]]; };
  function shape(counts, maxn) {
    let n = 0, hi = 0, sec = 0;
    for (let r = 0; r < 13 && n < maxn; r++) if (counts[r]) { sec = hi; hi = r; n++; }
    if (n === 1) sec = hi;
    return (n - 1) * 169 + hi * 13 + sec;
  }
  const counts = rs => { const c = new Array(13).fill(0); for (const r of rs) c[r]++; return c; };
  const bc26 = (r1, r2) => Math.max(r1, r2) * 2 + (r1 === r2 ? 1 : 0);
  function bc14(ups) { let hi = 0, paired = false; const c = new Array(13).fill(0); for (const r of ups) { hi = Math.max(hi, r); paired = paired || c[r]++ > 0; } return GROUP[hi] * 2 + (paired ? 1 : 0); }
  function potLevel(c) { let l = 0; while (l < 6 && c > f(f(POT_LIMITS[l]) + f(1e-4))) l++; return l; }
  const upcards = street => Math.min(street, 6) - 2;
  function boardKey(ups) {
    const cnt = new Array(13).fill(0); let maxc = 0;
    for (const r of ups) maxc = Math.max(maxc, ++cnt[r]);
    const distinct = cnt.filter(x => x > 0).length;
    let v = (ups.length - distinct) * 10 + maxc;
    for (let c = 4; c >= 1; c--) for (let r = 12; r >= 0; r--) if (cnt[r] === c) v = v * 14 + r + 1;
    for (let k = distinct; k < 4; k++) v *= 14;
    return v;
  }

  function create(M, bins) {
    const L = M.layout, P = M.params, G = { 3: M.graphs.third, later: M.graphs.later };
    const graph = st => st === 3 ? G[3] : G.later;
    const NO = 5 * 169, NB = 4 * 169;
    // first information set of each street (older exports give the sizes of the v1 layout instead)
    const st0 = L.start || [0, L.size3, L.size3 + L.size4, L.size3 + L.size4 + L.size_late, L.size3 + L.size4 + 2 * L.size_late];
    const starts = { 3: st0[0], 4: st0[1], 5: st0[2], 6: st0[3], 7: st0[4] };
    const nfeatures = street => L.late_features && street < 7 ? 6 : 1;
    // v2 features on 5th/6th street: made low (5 different ranks) x dead outs (ranks A-8 you lack, showing on the opponent's board: 0, 1, 2+)
    // v3 seventh street: your low class (made: 5th and 4th lowest ranks; four ranks: the 4th lowest) and the opponent's board
    function lowClass7(own) {
      const d = []; for (let r = 0; r < 13; r++) if (own[r]) d.push(r);
      if (d.length >= 5) { const hi = d[4], sec = d[3]; return (hi - 4) * (hi - 3) / 2 + (sec - 3); }
      if (d.length === 4) return 45 + (d[3] - 3);
      return 55;
    }
    function board7(board) {
      let n = 0, hi = 0; for (let r = 0; r < 13; r++) if (board[r]) { n++; hi = r; }
      return (n >= 4 ? 0 : n === 3 ? 1 : 2) * 7 + GROUP[hi];
    }
    function lateFeature(own, opp) {
      let distinct = 0, dead = 0;
      for (let r = 0; r < 13; r++) distinct += own[r] > 0;
      for (let r = 0; r <= 7; r++) if (!own[r]) dead += opp[r];
      return (distinct >= 5 ? 3 : 0) + Math.min(dead, 2);
    }
    const S = { 3: bins.s3, 4: bins.s4, 5: bins.s5, 6: bins.s6, 7: bins.s7 };
    const betSize = st => st <= 4 ? P.small_bet : P.big_bet;

    function newHand(up0, up1, bringIn) {
      const a = f(P.ante);
      return { ups: [[up0], [up1]], street: 3, node: 0, first: bringIn, bringIn, line3: -1, initiative: -1, aggressor: -1,
        c: [a, a], streetStart: a, folder: -1, needDeal: false };
    }
    const clone = s => ({ ...s, ups: [s.ups[0].slice(), s.ups[1].slice()], c: s.c.slice() });
    const node = s => graph(s.street).nodes[s.node];
    const actor = s => node(s).actor === 0 ? s.first : 1 - s.first;
    const actions = s => node(s).actions;
    const isOver = s => s.folder >= 0 || s.street >= 8;
    function firstToAct(s) {
      const nup = upcards(s.street);
      const k0 = boardKey(s.ups[0].slice(0, nup)), k1 = boardKey(s.ups[1].slice(0, nup));
      if (k0 !== k1) return k0 < k1 ? 0 : 1;
      return 1 - s.bringIn;
    }
    function apply(s0, ch) {
      const s = clone(s0), n = node(s), pl = actor(s), a = n.actions.indexOf(ch);
      if (a < 0) throw new Error("Action " + ch + " is not possible here");
      const top = Math.max(s.c[0], s.c[1]);
      if (ch === "i") s.c[pl] = f(P.ante + P.bring_in);
      else if (ch === "C") { s.c[pl] = f(P.ante + P.small_bet); s.aggressor = pl; }
      else if (ch === "b" || ch === "r") { s.c[pl] = f(top + f(betSize(s.street))); s.aggressor = pl; }
      else if (ch === "c") s.c[pl] = top;
      else if (ch === "f") { s.folder = pl; return s; }
      const next = n.next[a];
      if (next >= 0) { s.node = next; return s; }
      if (s.street === 3) s.line3 = G[3].lines[n.seq + ch];
      s.initiative = s.aggressor; s.aggressor = -1;
      s.street++; s.node = 0; s.streetStart = s.c[0];
      if (s.street <= 6) s.needDeal = true;
      else if (s.street === 7) s.first = firstToAct(s);
      return s;
    }
    function deal(s0, r0, r1) {
      const s = clone(s0);
      s.ups[0].push(r0); s.ups[1].push(r1); s.needDeal = false; s.first = firstToAct(s);
      return s;
    }
    // Information set (street and index within the street's table) of player pl holding `hidden` down cards
    function infoset(s, pl, hidden) {
      const op = 1 - pl, nd = node(s), ibi = s.bringIn === pl ? 1 : 0, ifirst = s.first === pl ? 1 : 0;
      const mine = s.ups[pl], theirs = s.ups[op];
      if (s.street === 3) {
        const key = (pairIdx(hidden[0], hidden[1]) * 13 + mine[0]) * 13 + theirs[0];
        return (key * 2 + ibi) * L.n3 + s.node;
      }
      if (s.street === 4) {
        const bucket = bins.bucket4[idx4([hidden[0], hidden[1], mine[0], mine[1]]) * 91 + pairIdx(theirs[0], theirs[1])];
        const key = (bucket * 26 + bc26(mine[0], mine[1])) * 26 + bc26(theirs[0], theirs[1]);
        return (((key * 2 + ibi) * L.lines3 + s.line3) * 2 + ifirst) * L.nl + s.node;
      }
      const nup = upcards(s.street), myUps = mine.slice(0, nup), opUps = theirs.slice(0, nup);
      const own = counts([...hidden, ...myUps]), opp = counts(opUps);
      const init0 = s.initiative < 0 ? 0 : (s.initiative === pl ? 1 : 2);
      if (s.street === 7 && L.classes7) {
        const key7 = (lowClass7(own) * 21 + board7(opp)) * 14 + bc14(myUps);
        return (((key7 * 7 + potLevel(s.streetStart)) * 3 + init0) * 2 + ifirst) * L.nl + s.node;
      }
      const so = shape(own, 5), sb = shape(opp, 4);
      const bucket = bins.late[(s.street - 5) * NO * NB + so * NB + sb];
      const F = nfeatures(s.street), feat = F > 1 ? lateFeature(own, opp) : 0;
      const key = ((bucket * F + feat) * 14 + bc14(myUps)) * 14 + bc14(opUps);
      const init = s.initiative < 0 ? 0 : (s.initiative === pl ? 1 : 2);
      return (((key * 7 + potLevel(s.streetStart)) * 3 + init) * 2 + ifirst) * L.nl + s.node;
    }
    const globalIndex = (s, pl, hidden) => starts[s.street] + infoset(s, pl, hidden);
    // Average strategy of player pl holding `hidden`: {p: [...], visited}
    function strategy(s, pl, hidden) {
      const na = actions(s).length, I = infoset(s, pl, hidden), t = S[s.street], b0 = t[I * 3];
      if (b0 === 255) return { p: new Array(na).fill(1 / na), visited: false };
      let sum = 0; const p = [];
      for (let a = 0; a < na; a++) { p.push(t[I * 3 + a]); sum += t[I * 3 + a]; }
      return { p: p.map(x => sum > 0 ? x / sum : 1 / na), visited: true };
    }
    return { newHand, apply, deal, actor, actions, isOver, infoset, globalIndex, strategy, upcards, params: P, manifest: M };
  }
  // A-5 low of 5 to 7 ranks (straights and flushes do not count): a number, smaller = better
  function lowValue(ranks) {
    let best = Infinity;
    const n = ranks.length, pick = [];
    const rec = (from) => {
      if (pick.length === 5) {
        const cnt = new Array(13).fill(0); for (const i of pick) cnt[ranks[i]]++;
        const groups = []; for (let r = 0; r < 13; r++) if (cnt[r]) groups.push([cnt[r], r]);
        groups.sort((x, y) => y[0] - x[0] || y[1] - x[1]);
        const pattern = groups.map(g => g[0]).join("");
        const cat = { "11111": 0, "2111": 1, "221": 2, "311": 3, "32": 4, "41": 5 }[pattern];
        let v = cat; for (const [c, r] of groups) for (let k = 0; k < c; k++) v = v * 13 + r;
        if (v < best) best = v;
        return;
      }
      for (let i = from; i < n; i++) { pick.push(i); rec(i + 1); pick.pop(); }
    };
    rec(0);
    return best;
  }
  // Name of a low, e.g. "8-6-4-2-A" or "pair of 7s"
  function lowName(ranks) {
    const R = "A23456789TJQK", d = [...new Set(ranks)].sort((a, b) => a - b);
    if (d.length >= 5) return d.slice(0, 5).reverse().map(r => R[r]).join("-");
    return d.length === 4 ? "one pair" : d.length === 3 ? "two pair" : "trips or worse";
  }

  // ---------------------------------------------------------------------------------------------------------
  // Seventh street solved on the fly with exact cards (a port of RazzSubgame.h, checked against it).
  //   later: the manifest's later-street betting graph; params: stakes; spot: {ups: [[4 ranks], [4 ranks]],
  //   contribution, first}; L: [91 likelihoods of player 0's down pairs, ... of player 1's].
  // Returns an object with solve(iterations) and strategy(player, graphNode, [3 hidden ranks]) -> probs or null.
  // Hands below minWeight x the range total are left out, except those in include[p] (e.g. the actual cards).
  function SeventhStreet(later, params, spot, L, minWeight = 1e-9, include = [[], []]) {
    const choose = (n, k) => { if (k < 0 || k > n) return 0; let r = 1; for (let i = 0; i < k; i++) r = r * (n - i) / (i + 1); return r; };
    const avail = new Array(13).fill(4);
    for (const u of spot.ups) for (const r of u) avail[r]--;
    const ways = (av, cnt) => { let w = 1; for (let r = 0; r < 13; r++) if (cnt[r]) w *= choose(av[r], cnt[r]); return w; };
    const hands = [[], []];
    for (let p = 0; p < 2; p++) {
      let total = 0; const list = [];
      for (let a = 0; a < 13; a++) for (let b = a; b < 13; b++) for (let c = b; c < 13; c++) {
        const cnt = new Array(13).fill(0); cnt[a]++; cnt[b]++; cnt[c]++;
        let ok = true; for (let r = 0; r < 13; r++) ok = ok && cnt[r] <= avail[r];
        if (!ok) continue;
        const l = (L[p][pairIdx(a, b)] + L[p][pairIdx(a, c)] + L[p][pairIdx(b, c)]) / 3;
        const w = l * ways(avail, cnt);
        if (w <= 0) continue;
        list.push({ r: [a, b, c], cnt, weight: w, low: lowValue([a, b, c, ...spot.ups[p]]) });
        total += w;
      }
      const keep = new Set((include[p] || []).map(r => [...r].sort((x, y) => x - y).join(",")));
      for (const h of list) if (h.weight >= minWeight * total || keep.has(h.r.join(","))) hands[p].push(h);
      if (!hands[p].length) throw new Error("empty range");
    }
    const n0 = hands[0].length, n1 = hands[1].length;
    const J = new Float64Array(n0 * n1), Sg = new Float64Array(n0 * n1);
    let tot = 0;
    for (let i = 0; i < n0; i++) for (let j = 0; j < n1; j++) {
      const left = avail.map((x, r) => x - hands[0][i].cnt[r]);
      let ok = true; for (let r = 0; r < 13; r++) ok = ok && hands[1][j].cnt[r] <= left[r];
      if (!ok) continue;
      const w = hands[0][i].weight * hands[1][j].weight / ways(avail, hands[1][j].cnt) * ways(left, hands[1][j].cnt);
      J[i * n1 + j] = w; tot += w;
    }
    for (let k = 0; k < J.length; k++) J[k] /= tot;
    for (let i = 0; i < n0; i++) for (let j = 0; j < n1; j++) {
      const a = hands[0][i].low, b = hands[1][j].low;
      Sg[i * n1 + j] = J[i * n1 + j] * (a < b ? 1 : a > b ? -1 : 0);
    }
    // The betting tree
    const tree = [];
    const terminal = (folder, c0, c1) => { tree.push({ actor: -1, folder, c: [c0, c1] }); return tree.length - 1; };
    function build(g, c0, c1) {
      const id = tree.length; tree.push(null);
      const n = later.nodes[g], actor = n.actor === 0 ? spot.first : 1 - spot.first, child = [];
      for (let a = 0; a < n.actions.length; a++) {
        const ch = n.actions[a], c = [c0, c1], top = Math.max(c0, c1);
        if (ch === "f") { child.push(terminal(actor, c0, c1)); continue; }
        if (ch === "b" || ch === "r") c[actor] = top + params.big_bet;
        if (ch === "c") c[actor] = top;
        child.push(n.next[a] >= 0 ? build(n.next[a], c[0], c[1]) : terminal(-1, c[0], c[1]));
      }
      tree[id] = { actor, graphNode: g, actions: n.actions, child, c: [c0, c1], folder: -1 };
      return id;
    }
    build(0, spot.contribution, spot.contribution);
    const byGraph = new Map(); tree.forEach((t, i) => { if (t.actor >= 0) byGraph.set(t.graphNode, i); });
    const regret = tree.map(t => t.actor >= 0 ? new Float64Array(hands[t.actor].length * t.actions.length) : null);
    const sum = tree.map(t => t.actor >= 0 ? new Float64Array(hands[t.actor].length * t.actions.length) : null);
    function matvec(p, M, v) {
      if (p === 0) { const out = new Float64Array(n0); for (let i = 0; i < n0; i++) { let s = 0; const o = i * n1; for (let j = 0; j < n1; j++) s += M[o + j] * v[j]; out[i] = s; } return out; }
      const out = new Float64Array(n1);
      for (let i = 0; i < n0; i++) { const x = v[i]; if (x === 0) continue; const o = i * n1; for (let j = 0; j < n1; j++) out[j] += M[o + j] * x; }
      return out;
    }
    function terminalValues(t, p, theirs) {
      const n = tree[t];
      if (n.folder >= 0) { const v = matvec(p, J, theirs), u = n.folder === p ? -n.c[p] : n.c[1 - p]; for (let k = 0; k < v.length; k++) v[k] *= u; return v; }
      const v = matvec(p, Sg, theirs), u = (p === 0 ? 1 : -1) * n.c[0]; for (let k = 0; k < v.length; k++) v[k] *= u; return v;
    }
    function current(t, h, out) {
      const na = tree[t].actions.length, R = regret[t]; let s = 0;
      for (let a = 0; a < na; a++) s += Math.max(0, R[h * na + a]);
      for (let a = 0; a < na; a++) out[a] = s > 0 ? Math.max(0, R[h * na + a]) / s : 1 / na;
    }
    function cfr(t, p, mine, theirs, weight) {
      const n = tree[t];
      if (n.actor < 0) return terminalValues(t, p, theirs);
      const na = n.actions.length, ap = n.actor, nh = hands[ap].length, sigma = new Float64Array(nh * na), tmp = new Float64Array(na);
      for (let h = 0; h < nh; h++) { current(t, h, tmp); for (let a = 0; a < na; a++) sigma[h * na + a] = tmp[a]; }
      if (ap === p) {
        const cv = [], v = new Float64Array(nh);
        for (let a = 0; a < na; a++) {
          const m2 = new Float64Array(nh); for (let h = 0; h < nh; h++) m2[h] = mine[h] * sigma[h * na + a];
          cv.push(cfr(n.child[a], p, m2, theirs, weight));
          for (let h = 0; h < nh; h++) v[h] += sigma[h * na + a] * cv[a][h];
        }
        const R = regret[t], S = sum[t];
        for (let h = 0; h < nh; h++) for (let a = 0; a < na; a++) {
          R[h * na + a] += cv[a][h] - v[h];                          // Discounted CFR (see discount)
          S[h * na + a] += weight * weight * mine[h] * sigma[h * na + a];
        }
        return v;
      }
      const v = new Float64Array(hands[p].length);
      for (let a = 0; a < na; a++) {
        const t2 = new Float64Array(nh); for (let h = 0; h < nh; h++) t2[h] = theirs[h] * sigma[h * na + a];
        const cv = cfr(n.child[a], p, mine, t2, weight);
        for (let h = 0; h < v.length; h++) v[h] += cv[h];
      }
      return v;
    }
    let done = 0;
    const index = [new Map(), new Map()];
    hands.forEach((hs, p) => hs.forEach((h, k) => index[p].set(h.r.join(","), k)));
    return {
      hands, tree,
      solve(iterations) {
        for (let it = 0; it < iterations; it++, done++) {
          for (let p = 0; p < 2; p++) cfr(0, p, new Float64Array(hands[p].length).fill(1), new Float64Array(hands[1 - p].length).fill(1), done + 1);
          discount(regret, done + 1);
        }
      },
      get iterations() { return done; },
      // What a lookup needs (plain data: can be sent from a worker)
      exportSolution() {
        return { kind: 7, tree: tree.map(t => ({ actor: t.actor, graphNode: t.graphNode, actions: t.actions, child: t.child })),
          hands: hands.map(hs => hs.map(h => h.r)), sum };
      },
    };
  }
  // Discounted CFR (alpha 1.5, beta 0; Brown & Sandholm 2019): converges about 3x faster than CFR+ here
  function discount(regret, t) {
    const pos = Math.pow(t, 1.5) / (Math.pow(t, 1.5) + 1);
    for (const R of regret) if (R) for (let k = 0; k < R.length; k++) R[k] *= R[k] > 0 ? pos : 0.5;
  }
  const averageOf = (S, k, na) => { let s = 0; const out = []; for (let a = 0; a < na; a++) s += S[k * na + a]; for (let a = 0; a < na; a++) out.push(s > 0 ? S[k * na + a] / s : 1 / na); return out; };
  // A solved subgame (from exportSolution) as a lookup:
  //   seventh street: strategy(pl, path, hidden) with path = the actions so far on seventh street
  //   sixth street:   the same with path = the actions since sixth street started (both streets)
  // hidden = [down, down] (6th) or [down, down, seventh card] (7th). Returns probabilities, or null.
  function solution(sol) {
    const tree = sol.tree;
    const walk = path => {
      let t = 0;
      for (const ch of path) {
        const n = tree[t]; if (!n.actions) return -1;
        const a = n.actions.indexOf(ch); if (a < 0) return -1;
        t = n.child[a];
        if (tree[t].chance) t = tree[t].child[0];
      }
      return t;
    };
    const idx = [new Map(), new Map()], idx6 = [new Map(), new Map()];
    if (sol.kind === 7) sol.hands.forEach((hs, p) => hs.forEach((r, k) => idx[p].set(r.join(","), k)));
    else {
      sol.pairs.forEach((ps, p) => ps.forEach((q, k) => idx6[p].set(q.join(","), k)));
      sol.hands7.forEach((hs, p) => hs.forEach((h, k) => idx[p].set(sol.pairs[p][h[0]].join(",") + "|" + h[1], k)));
    }
    return {
      kind: sol.kind,
      strategy(pl, path, hidden) {
        const t = walk(path); if (t < 0 || tree[t].actor !== pl) return null;
        let k;
        if (sol.kind === 7) k = idx[pl].get([...hidden].sort((a, b) => a - b).join(","));
        else if (tree[t].street === 6) k = idx6[pl].get([Math.min(hidden[0], hidden[1]), Math.max(hidden[0], hidden[1])].join(","));
        else k = idx[pl].get([Math.min(hidden[0], hidden[1]), Math.max(hidden[0], hidden[1])].join(",") + "|" + hidden[2]);
        if (k === undefined) return null;
        return averageOf(sol.sum[t], k, tree[t].actions.length);
      },
    };
  }

  // ---------------------------------------------------------------------------------------------------------
  // Sixth and seventh street solved on the fly (a port of RazzSubgame6.h, checked against it). spot: {ups (after
  // sixth street's card), contribution, first}; L: the blueprint likelihoods of each player's 91 down pairs from
  // 3rd to 5th street. On seventh street a hand is (down pair, seventh card): perfect recall.
  function SixthStreet(later, params, spot, L, minWeight = 1e-9, include = [[], []]) {
    const fall = (n, t) => { if (n < t) return 0; let w = 1; for (let i = 0; i < t; i++) w *= n - i; return w; };
    const n = new Array(13).fill(4);
    for (const u of spot.ups) for (const r of u) n[r]--;
    // multisets of three ranks
    const ms = [], msId = new Map();
    for (let a = 0; a < 13; a++) for (let b = a; b < 13; b++) for (let c = b; c < 13; c++) {
      const cnt = new Array(13).fill(0); cnt[a]++; cnt[b]++; cnt[c]++;
      let ok = true; for (let r = 0; r < 13; r++) ok = ok && cnt[r] <= n[r];
      if (!ok) continue;
      msId.set(a * 169 + b * 13 + c, ms.length); ms.push(cnt);
    }
    const pairs = [[], []], hands7 = [[], []], lows = [[], []];
    for (let p = 0; p < 2; p++) {
      const keep = new Set((include[p] || []).map(r => [Math.min(r[0], r[1]), Math.max(r[0], r[1])].join(",")));
      const list = []; let total = 0;
      for (let a = 0; a < 13; a++) for (let b = a; b < 13; b++) {
        if (n[a] < 1 + (a === b) || n[b] < 1) continue;
        const l = L[p][pairIdx(a, b)];
        const w = l * (a === b ? fall(n[a], 2) : fall(n[a], 1) * fall(n[b], 1));
        if (w <= 0) continue;
        list.push({ a, b, f: l / (a === b ? 2 : 1), w }); total += w;
      }
      for (const q of list) if (q.w >= minWeight * total || keep.has(q.a + "," + q.b)) pairs[p].push(q);
      if (!pairs[p].length) throw new Error("empty range");
      pairs[p].forEach((q, i) => { for (let c = 0; c < 13; c++) {
        if (n[c] - (q.a === c) - (q.b === c) <= 0) continue;
        const r3 = [q.a, q.b, c].sort((x, y) => x - y);
        hands7[p].push({ pair: i, c, m: msId.get(r3[0] * 169 + r3[1] * 13 + r3[2]) });
      } });
      lows[p] = ms.map(cnt => { const rs = []; cnt.forEach((k, r) => { for (let i = 0; i < k; i++) rs.push(r); }); return lowValue([...rs, ...spot.ups[p]]); });
    }
    const M = ms.length, K = new Float64Array(M * M), Ksd = new Float64Array(M * M);
    for (let i = 0; i < M; i++) for (let j = 0; j < M; j++) {
      let w = 1; for (let r = 0; r < 13 && w > 0; r++) { const t = ms[i][r] + ms[j][r]; if (t) w *= fall(n[r], t); }
      K[i * M + j] = w;
      const a = lows[0][i], b = lows[1][j];
      Ksd[i * M + j] = w * (a < b ? 1 : a > b ? -1 : 0);
    }
    const n0 = pairs[0].length, n1 = pairs[1].length, K6 = new Float64Array(n0 * n1);
    let Z = 0;
    for (let i = 0; i < n0; i++) for (let j = 0; j < n1; j++) {
      const t = new Array(13).fill(0); t[pairs[0][i].a]++; t[pairs[0][i].b]++; t[pairs[1][j].a]++; t[pairs[1][j].b]++;
      let w = 1; for (let r = 0; r < 13 && w > 0; r++) if (t[r]) w *= fall(n[r], t[r]);
      K6[i * n1 + j] = w; Z += pairs[0][i].f * pairs[1][j].f * w;
    }
    const unseen = n.reduce((x, y) => x + y, 0), norm = 1 / Z, norm7 = norm / ((unseen - 4) * (unseen - 5));
    const reach = hands7.map(hs => Int32Array.from([...new Set(hs.map(h => h.m))].sort((a, b) => a - b)));
    // the tree: sixth street, chance (the seventh cards), seventh street
    const tree = [];
    const leaf = (street, folder, c0, c1) => { tree.push({ street, actor: -1, folder, c: [c0, c1] }); return tree.length - 1; };
    function build(g, street, c0, c1) {
      const id = tree.length; tree.push(null);
      const nd = later.nodes[g], actor = nd.actor === 0 ? spot.first : 1 - spot.first, child = [];
      for (let a = 0; a < nd.actions.length; a++) {
        const ch = nd.actions[a], c = [c0, c1], top = Math.max(c0, c1);
        if (ch === "f") { child.push(leaf(street, actor, c0, c1)); continue; }
        if (ch === "b" || ch === "r") c[actor] = top + params.big_bet;
        if (ch === "c") c[actor] = top;
        if (nd.next[a] >= 0) child.push(build(nd.next[a], street, c[0], c[1]));
        else if (street === 6) {
          const ch6 = tree.length; tree.push({ street: 6, actor: -1, folder: -1, chance: true, c: [c[0], c[1]], child: [] });
          tree[ch6].child.push(build(0, 7, c[0], c[1]));
          child.push(ch6);
        } else child.push(leaf(7, -1, c[0], c[1]));
      }
      tree[id] = { street, actor, graphNode: g, actions: nd.actions, child, c: [c0, c1], folder: -1 };
      return id;
    }
    build(0, 6, spot.contribution, spot.contribution);
    const nh = (p, street) => street === 6 ? pairs[p].length : hands7[p].length;
    const regret = tree.map(t => t.actor >= 0 ? new Float64Array(nh(t.actor, t.street) * t.actions.length) : null);
    const sum = tree.map(t => t.actor >= 0 ? new Float64Array(nh(t.actor, t.street) * t.actions.length) : null);
    function terminal(t, p, theirs) {
      const nd = tree[t], o = 1 - p;
      if (nd.street === 6) {
        const v = new Float64Array(pairs[p].length);
        for (let i = 0; i < n0; i++) for (let j = 0; j < n1; j++) {
          const w = K6[i * n1 + j]; if (!w) continue;
          if (p === 0) v[i] += w * pairs[1][j].f * theirs[j]; else v[j] += w * pairs[0][i].f * theirs[i];
        }
        const u = (nd.folder === p ? -nd.c[p] : nd.c[o]) * norm;
        for (let i = 0; i < v.length; i++) v[i] *= u * pairs[p][i].f;
        return v;
      }
      const R = new Float64Array(M), w = new Float64Array(M);
      const ho = hands7[o];
      for (let h = 0; h < ho.length; h++) R[ho[h].m] += pairs[o][ho[h].pair].f * theirs[h];
      const Mx = nd.folder >= 0 ? K : Ksd, rows = reach[p], cols = reach[o];
      // only the multisets each player can hold
      const nr = rows.length, nc = cols.length;
      if (p === 0) for (let a = 0; a < nr; a++) { const i = rows[a], off = i * M; let s = 0; for (let b = 0; b < nc; b++) { const j = cols[b]; s += Mx[off + j] * R[j]; } w[i] = s; }
      else for (let b = 0; b < nc; b++) { const i = cols[b], x = R[i]; if (x === 0) continue; const off = i * M; for (let a = 0; a < nr; a++) { const j = rows[a]; w[j] += Mx[off + j] * x; } }
      const u = nd.folder >= 0 ? (nd.folder === p ? -nd.c[p] : nd.c[o]) : (p === 0 ? 1 : -1) * nd.c[0];
      const hp = hands7[p], v = new Float64Array(hp.length);
      for (let h = 0; h < hp.length; h++) v[h] = u * norm7 * pairs[p][hp[h].pair].f * w[hp[h].m];
      return v;
    }
    const expand = (p, r6) => { const hp = hands7[p], r7 = new Float64Array(hp.length); for (let h = 0; h < hp.length; h++) r7[h] = r6[hp[h].pair]; return r7; };
    const collapse = (p, v7) => { const v6 = new Float64Array(pairs[p].length), hp = hands7[p]; for (let h = 0; h < hp.length; h++) v6[hp[h].pair] += v7[h]; return v6; };
    function cfr(t, p, mine, theirs, weight) {
      const nd = tree[t];
      if (nd.chance) return collapse(p, cfr(nd.child[0], p, expand(p, mine), expand(1 - p, theirs), weight));
      if (nd.actor < 0) return terminal(t, p, theirs);
      const na = nd.actions.length, ap = nd.actor, H = nh(ap, nd.street), sigma = new Float64Array(H * na), R = regret[t];
      for (let h = 0; h < H; h++) {
        let s = 0; for (let a = 0; a < na; a++) s += Math.max(0, R[h * na + a]);
        for (let a = 0; a < na; a++) sigma[h * na + a] = s > 0 ? Math.max(0, R[h * na + a]) / s : 1 / na;
      }
      if (ap === p) {
        const cv = [], v = new Float64Array(H);
        for (let a = 0; a < na; a++) {
          const m2 = new Float64Array(H); for (let h = 0; h < H; h++) m2[h] = mine[h] * sigma[h * na + a];
          cv.push(cfr(nd.child[a], p, m2, theirs, weight));
          for (let h = 0; h < H; h++) v[h] += sigma[h * na + a] * cv[a][h];
        }
        const S = sum[t];
        for (let h = 0; h < H; h++) for (let a = 0; a < na; a++) {
          R[h * na + a] += cv[a][h] - v[h];
          S[h * na + a] += weight * weight * mine[h] * sigma[h * na + a];
        }
        return v;
      }
      const v = new Float64Array(nh(p, nd.street));
      for (let a = 0; a < na; a++) {
        const t2 = new Float64Array(H); for (let h = 0; h < H; h++) t2[h] = theirs[h] * sigma[h * na + a];
        const cv = cfr(nd.child[a], p, mine, t2, weight);
        for (let h = 0; h < v.length; h++) v[h] += cv[h];
      }
      return v;
    }
    let done = 0;
    return {
      pairs, hands7, tree,
      solve(iterations) {
        for (let it = 0; it < iterations; it++, done++) {
          for (let p = 0; p < 2; p++) cfr(0, p, new Float64Array(pairs[p].length).fill(1), new Float64Array(pairs[1 - p].length).fill(1), done + 1);
          discount(regret, done + 1);
        }
      },
      get iterations() { return done; },
      exportSolution() {
        return { kind: 6, tree: tree.map(t => ({ street: t.street, actor: t.actor, actions: t.actions, child: t.child, chance: !!t.chance })),
          pairs: pairs.map(ps => ps.map(q => [q.a, q.b])), hands7: hands7.map(hs => hs.map(h => [h.pair, h.c])), sum };
      },
    };
  }
  // Likelihood of each down pair (91) of each player from their actions before street `before` (7: 3rd to 6th)
  // under the blueprint: decisions = [{s: state before the action, pl, ch}]
  function pairLikelihoods(E, decisions, floor = 1e-6, before = 7) {
    const L = [new Array(91).fill(1), new Array(91).fill(1)];
    for (const d of decisions) {
      if (d.s.street >= before) continue;
      const a = E.actions(d.s).indexOf(d.ch);
      for (let x = 0, k = 0; x < 13; x++) for (let y = x; y < 13; y++, k++) L[d.pl][k] *= Math.max(E.strategy(d.s, d.pl, [x, y]).p[a], floor);
    }
    return L;
  }
  // Solves a subgame in a Web Worker (so the page stays responsive): request = {kind: 6 or 7, later, params,
  // spot, L, include, iterations}. Resolves to a lookup (see solution). The worker runs this same engine, whose
  // source is the page's <script id="engine">. Without workers it solves on the page.
  let worker = null, nextId = 1;
  const pending = new Map();
  const solveNow = d => { const sg = (d.kind === 6 ? SixthStreet : SeventhStreet)(d.later, d.params, d.spot, d.L, 1e-9, d.include); sg.solve(d.iterations); return sg.exportSolution(); };
  function solveAsync(request) {
    try {
      if (!worker) {
        const glue = "\nonmessage = e => { try { postMessage({ id: e.data.id, sol: RazzEngine.solveNow(e.data) }); } catch (err) { postMessage({ id: e.data.id, error: String(err) }); } };";
        worker = new Worker(URL.createObjectURL(new Blob([document.getElementById("engine").textContent + glue], { type: "text/javascript" })));
        worker.onmessage = e => { const p = pending.get(e.data.id); pending.delete(e.data.id); if (e.data.error) p.reject(new Error(e.data.error)); else p.resolve(solution(e.data.sol)); };
      }
      const id = nextId++;
      return new Promise((resolve, reject) => { pending.set(id, { resolve, reject }); worker.postMessage({ ...request, id }); });
    } catch (err) {
      return new Promise((resolve, reject) => setTimeout(() => { try { resolve(solution(solveNow(request))); } catch (e) { reject(e); } }, 30));
    }
  }
  return { create, pairIdx, lowValue, lowName, SeventhStreet, SixthStreet, solution, solveNow, solveAsync, pairLikelihoods };
})();
if (typeof module !== 'undefined') module.exports = RazzEngine;
