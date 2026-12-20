// Paginas de compatibilidade: le data/<core>.json e monta resumo, testes e
// tabela filtravel. Sem dependencias.
"use strict";

const STATUS = {
  ok: { label: "Inicia", color: "var(--ok)", hint: "Imagem com movimento e cores ao fim da varredura" },
  frozen: { label: "Tela parada", color: "var(--frozen)", hint: "Imagem igual por 30 s ou mais (pode ser só um menu)" },
  black: { label: "Tela preta", color: "var(--black)", hint: "Uma cor só por 10 s ou mais no fim" },
  jam: { label: "CPU travada", color: "var(--jam)", hint: "A CPU executou uma instrução que trava o 6502" },
  crash: { label: "Falha", color: "var(--crash)", hint: "O emulador encerrou ou estourou o tempo" },
  unsupported: { label: "Placa sem suporte", color: "var(--unsupported)", hint: "Mapper ou placa ainda não emulado" },
  copro: { label: "Chip sem suporte", color: "var(--copro)", hint: "Coprocessador do cartucho ainda não emulado" },
  nofw: { label: "Falta firmware", color: "var(--copro)", hint: "O chip precisa de um firmware que não estava presente" },
};
const ORDER = ["ok", "frozen", "black", "jam", "crash", "unsupported", "copro", "nofw"];
const EMU = { vega: "Vega", atlas: "Atlas", pandora: "Pandora", mesen2: "Mesen2", mesen: "Mesen (libretro)", nestopia: "Nestopia UE",
  fceumm: "FCEUmm", bsnes: "bsnes", snes9x: "Snes9x", "mesen-s": "Mesen-S", ares: "ares" };
const SOURCE = { biblioteca: "Biblioteca", emuelec: "Coleção extra", fds: "Disk System" };

const el = (tag, attrs = {}, ...kids) => {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === "class") e.className = v;
    else if (k === "style") e.style.cssText = v;
    else e.setAttribute(k, v);
  }
  for (const k of kids) e.append(k);
  return e;
};
const pct = (n, t) => (t ? (100 * n / t).toFixed(1).replace(".", ",") + "%" : "0%");
const fmt = (n) => n.toLocaleString("pt-BR");

function statusBar(summary, total) {
  const bar = el("div", { class: "bar", role: "img", "aria-label": "Distribuição por status" });
  const legend = el("div", { class: "legend" });
  for (const s of ORDER) {
    const n = summary[s] || 0;
    if (!n) continue;
    bar.append(el("span", { style: `width:${100 * n / total}%;background:${STATUS[s].color}`, title: `${STATUS[s].label}: ${n}` }));
    legend.append(el("span", {}, el("i", { style: `background:${STATUS[s].color}` }), `${STATUS[s].label} ${fmt(n)}`));
  }
  return [bar, legend];
}

function vsTable(rows) {
  const t = el("table", { class: "vs" });
  for (const [name, value, us] of rows) t.append(el("tr", { class: us ? "us" : "them" }, el("td", {}, name), el("td", { class: "n" }, value)));
  return t;
}

function renderSummary(d, root) {
  const total = d.games.length;
  const ok = d.summary.ok || 0;
  const card = el("div", { class: "card" },
    el("h3", {}, "Jogos que iniciam"),
    el("div", { class: "big" }, pct(ok, total)),
    el("div", { class: "sub" }, `${fmt(ok)} de ${fmt(total)} arquivos testados`));
  card.append(...statusBar(d.summary, total));
  const cards = el("div", { class: "cards" }, card);

  const t = d.tests || {};
  const ranked = (by, total, ours) => vsTable(Object.entries(by)
    .sort((a, b) => b[1] - a[1] || (a[0] === ours ? -1 : b[0] === ours ? 1 : 0))
    .map(([k, v]) => [EMU[k] || k, `${v} / ${total}`, k === ours]));
  if (t.accuracycoin) {
    const a = t.accuracycoin;
    cards.append(el("div", { class: "card" }, el("h3", {}, "AccuracyCoin"),
      el("div", { class: "sub" }, `${a.total} testes de precisão do NES que rodam sem desligar o console`),
      ranked(a.by, a.total, "vega")));
  }
  if (t.nes_suite) {
    const s = t.nes_suite;
    const body = s.by ? ranked(s.by, s.total, "vega")
      : vsTable([["Vega", `${s.ours} / ${s.total}`, true], ["Mesen2", `${s.mesen} / ${s.total}`, false]]);
    cards.append(el("div", { class: "card" }, el("h3", {}, "ROMs de teste do NES"),
      el("div", { class: "sub" }, `${s.total} testes com resultado automático (protocolo blargg), quantos cada emulador passa`), body));
  }
  if (t.snes_suite) {
    const s = t.snes_suite;
    const card = el("div", { class: "card" }, el("h3", {}, "ROMs de teste do SNES"));
    if (s.by) {
      card.append(el("div", { class: "sub" }, `${s.total} testes: tela final igual à do Mesen2 (mesmo desenho; diferenças só de paleta não contam)`), ranked(s.by, s.total, "atlas"));
    } else {
      card.append(el("div", { class: "big" }, `${s.same} / ${s.total}`),
        el("div", { class: "sub" }, "telas idênticas, pixel a pixel, às do Mesen2 (referência)"));
    }
    cards.append(card);
  }
  if (t.n64_captures) {
    const s = t.n64_captures;
    const card = el("div", { class: "card" }, el("h3", {}, "Testes de hardware do N64"));
    if (s.by) {
      card.append(el("div", { class: "sub" }, `${fmt(s.total)} ROMs de teste do PeterLemon: framebuffer igual à captura de um console de verdade, pixel a pixel ou com diferenças mínimas de cor ou posição (até 12 níveis por canal, a até 3 pixels)`),
        vsTable(Object.entries(s.by).sort((a, b) => (b[1][0] + b[1][1]) - (a[1][0] + a[1][1]))
          .map(([k, [same, near]]) => [EMU[k] || k, `${fmt(same + near)} / ${fmt(s.total)} (${fmt(same)} idênticas)`, k === "pandora"])));
    } else {
      card.append(el("div", { class: "big" }, `${fmt(s.same + s.near)} / ${fmt(s.total)}`),
        el("div", { class: "sub" }, `telas iguais à captura do console nas ROMs de teste do PeterLemon: ${fmt(s.same)} idênticas pixel a pixel e ${fmt(s.near)} com diferenças mínimas de cor ou posição (até 12 níveis por canal, a até 3 pixels)`));
    }
    cards.append(card);
  }
  if (t.n64_systemtest) {
    const s = t.n64_systemtest;
    const card = el("div", { class: "card" }, el("h3", {}, "n64-systemtest"));
    if (s.by) {
      card.append(el("div", { class: "sub" }, `${fmt(s.total)} verificações de CPU, FPU, TLB, cache, RSP, RDP e periféricos, quantas cada emulador passa`), ranked(s.by, s.total, "pandora"));
    } else {
      card.append(el("div", { class: "big" }, pct(s.passed, s.total)),
        el("div", { class: "sub" }, `${fmt(s.passed)} de ${fmt(s.total)} verificações de CPU, FPU, TLB, RSP, RDP e periféricos passam`));
    }
    cards.append(card);
  }
  root.append(cards);
}

function renderTable(d, root) {
  const hasChip = d.games.some((g) => g.c);
  const sources = Object.keys(d.sources || {});
  const q = el("input", { type: "search", placeholder: "Buscar jogo", "aria-label": "Buscar jogo" });
  const fs = el("select", { "aria-label": "Status" }, el("option", { value: "" }, "Todos os status"));
  for (const s of ORDER) if (d.summary[s]) fs.append(el("option", { value: s }, `${STATUS[s].label} (${fmt(d.summary[s])})`));
  const fo = el("select", { "aria-label": "Origem" }, el("option", { value: "" }, "Todas as origens"));
  for (const s of sources) fo.append(el("option", { value: s }, `${SOURCE[s] || s} (${fmt(d.sources[s])})`));
  const regions = [...new Set(d.games.map((g) => g.r).filter(Boolean))].sort();
  const fr = el("select", { "aria-label": "Região" }, el("option", { value: "" }, "Todas as regiões"));
  for (const r of regions) fr.append(el("option", { value: r }, r));
  const filters = el("div", { class: "filters" }, q, fs, fo, fr);
  let fc = null;
  if (hasChip) {
    fc = el("select", { "aria-label": "Chip" }, el("option", { value: "" }, "Todos os chips"), el("option", { value: "-" }, "Sem chip"));
    for (const c of [...new Set(d.games.map((g) => g.c).filter(Boolean))].sort()) fc.append(el("option", { value: c }, c));
    filters.append(fc);
  }
  const count = el("div", { class: "count", "aria-live": "polite" });
  const cols = [["n", "Jogo"], ["s", "Status"], ["r", "Região"]];
  if (hasChip) cols.push(["c", "Chip"]);
  if (sources.length > 1) cols.push(["o", "Origem"]);
  const head = el("tr");
  const tbody = el("tbody");
  let sortKey = "n", sortDir = 1;
  for (const [k, label] of cols) {
    const th = el("th", { scope: "col", tabindex: "0" }, label);
    const go = () => { sortDir = sortKey === k ? -sortDir : 1; sortKey = k; draw(); };
    th.addEventListener("click", go);
    th.addEventListener("keydown", (e) => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); go(); } });
    th.dataset.k = k;
    head.append(th);
  }
  const table = el("table", { class: "games" }, el("thead", {}, head), tbody);
  root.append(filters, count, el("div", { class: "table-wrap" }, table));

  const rank = (g, k) => (k === "s" ? ORDER.indexOf(g.s) : (g[k] || "￿").toLowerCase());
  function draw() {
    const text = q.value.trim().toLowerCase();
    let rows = d.games.filter((g) =>
      (!text || g.n.toLowerCase().includes(text)) && (!fs.value || g.s === fs.value) &&
      (!fo.value || g.o === fo.value) && (!fr.value || g.r === fr.value) &&
      (!fc || !fc.value || (fc.value === "-" ? !g.c : g.c === fc.value)));
    rows.sort((a, b) => {
      const x = rank(a, sortKey), y = rank(b, sortKey);
      return (x < y ? -1 : x > y ? 1 : a.n.localeCompare(b.n)) * sortDir;
    });
    for (const th of head.children) th.setAttribute("aria-sort", th.dataset.k === sortKey ? (sortDir > 0 ? "ascending" : "descending") : "none");
    count.textContent = `${fmt(rows.length)} de ${fmt(d.games.length)} jogos`;
    const frag = document.createDocumentFragment();
    for (const g of rows) {
      const st = STATUS[g.s] || STATUS.crash;
      const tr = el("tr", {}, el("td", { class: "name" }, g.n),
        el("td", { title: st.hint }, el("span", { class: "pill" }, el("i", { style: `background:${st.color}` }), st.label)),
        el("td", {}, g.r || ""));
      if (hasChip) tr.append(el("td", {}, g.c || ""));
      if (sources.length > 1) tr.append(el("td", { class: "muted" }, SOURCE[g.o] || g.o));
      frag.append(tr);
    }
    tbody.replaceChildren(frag);
  }
  for (const c of [q, fs, fo, fr, fc]) if (c) c.addEventListener("input", draw);
  draw();
}

async function main() {
  const root = document.getElementById("app");
  const core = root.dataset.core;
  try {
    const d = await (await fetch(`data/${core}.json`)).json();
    const stamp = document.getElementById("stamp");
    if (stamp) stamp.textContent = `Varredura de ${d.date.split("-").reverse().join("/")}` + (d.commit ? `, commit ${d.commit}` : "");
    renderSummary(d, root);
    root.append(el("h2", {}, "Jogos"));
    renderTable(d, root);
  } catch (e) {
    root.textContent = "Não foi possível carregar os dados de compatibilidade.";
  }
}
main();
