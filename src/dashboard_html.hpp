#pragma once
// The pit-wall page, embedded so the binary is self-contained. Plain HTML, CSS and
// JavaScript with no external requests, so it works offline and on a locked-down network.

namespace f1tel {

inline const char* dashboard_html() {
  return R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Pit wall - f1tel</title>
<style>
:root{
  --paper:#E7EAEE; --panel:#F3F5F7; --ink:#1B2430; --mute:#586373; --rule:#B4BCC6;
  --speed:#1F4FA3; --thr:#2E8B57; --brk:#C23B2E; --rpm:#9A5E08; --best:#7B3FA0; --warn:#B45309;
}
*{box-sizing:border-box}
body{margin:0;background:var(--paper);color:var(--ink);font:14px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
.num{font-variant-numeric:tabular-nums}
header{display:flex;flex-wrap:wrap;align-items:flex-end;gap:12px 44px;padding:16px 20px 12px;border-bottom:2px solid var(--ink);background:var(--panel)}
header .big{font-size:46px;font-weight:700;line-height:1;letter-spacing:-0.02em}
header .label{display:block;color:var(--mute);font-size:12px;margin-bottom:2px}
header .mid{font-size:22px;font-weight:600}
header .status{margin-left:auto;text-align:right;font-size:13px;color:var(--mute)}
header .status b{color:var(--ink)}
main{display:grid;grid-template-columns:minmax(0,1fr) 360px}
.trace-wrap{border-right:1px solid var(--rule);padding:8px 0 0}
#trace{display:block;width:100%;height:540px}
aside section{padding:12px 16px 14px;border-bottom:1px solid var(--rule)}
aside h2,footer h2{margin:0 0 8px;font-size:14px;font-weight:650}
.temps{display:grid;gap:6px}
.temp{display:grid;grid-template-columns:26px 1fr 52px;align-items:center;gap:8px}
.temp .bar{position:relative;height:14px;background:#D9DEE4;border:1px solid var(--rule)}
.temp .fill{position:absolute;left:0;top:0;bottom:0;width:0}
.temp .limit{position:absolute;top:-3px;bottom:-3px;width:2px;background:var(--ink)}
.temp .val{text-align:right}
table{border-collapse:collapse;width:100%}
th,td{padding:3px 6px 3px 0;text-align:right;white-space:nowrap}
th:first-child,td:first-child{text-align:left}
th{font-weight:500;color:var(--mute);border-bottom:1px solid var(--rule)}
td.best{color:var(--best);font-weight:650}
tr.void td{color:var(--mute);font-style:italic}
.trend{margin-top:8px;color:var(--mute)}
.trend b{color:var(--ink)}
footer{display:grid;grid-template-columns:minmax(0,1fr) 360px;border-top:2px solid var(--ink);background:var(--panel)}
footer>div{padding:12px 16px 16px}
footer>div:first-child{border-right:1px solid var(--rule)}
#events{list-style:none;margin:0;padding:0;max-height:210px;overflow:auto}
#events li{display:grid;grid-template-columns:56px 1fr;gap:8px;padding:3px 0;border-bottom:1px solid #D5DAE0}
#events .t{color:var(--mute)}
#events li.timeout .x,#events li.overtemp .x,#events li.stuck .x,#events li.jump .x,#events li.loss .x{color:var(--brk);font-weight:600}
#events li.recovered .x{color:var(--thr)}
#events li.lap .x{color:var(--ink)}
.health{display:grid;grid-template-columns:1fr auto;gap:3px 12px}
.health dt{color:var(--mute)} .health dd{margin:0;text-align:right}
.empty{color:var(--mute)}
@media (max-width:900px){
  main,footer{grid-template-columns:1fr}
  .trace-wrap,footer>div:first-child{border-right:0;border-bottom:1px solid var(--rule)}
  #trace{height:420px}
  header .status{margin-left:0;text-align:left}
}
</style>
</head>
<body>
<header>
  <div><span class="label">Lap</span><span class="big num" id="lapno">-</span></div>
  <div><span class="label">Current lap</span><span class="big num" id="laptime">-</span></div>
  <div><span class="label">Best lap</span><span class="mid num" id="best">-</span></div>
  <div><span class="label">Last lap</span><span class="mid num" id="last">-</span></div>
  <div class="status"><b id="conn">Connecting</b><br><span id="src"></span></div>
</header>
<main>
  <div class="trace-wrap"><canvas id="trace" aria-label="Live telemetry traces: speed, pedals and engine speed"></canvas></div>
  <aside>
    <section>
      <h2>Brake disc temperature (modelled)</h2>
      <div class="temps" id="temps"></div>
    </section>
    <section>
      <h2>Laps</h2>
      <table id="laps"><thead><tr><th>Lap</th><th>Time</th><th>S1</th><th>S2</th><th>S3</th><th>Top</th></tr></thead><tbody></tbody></table>
      <div class="trend" id="trend"></div>
    </section>
  </aside>
</main>
<footer>
  <div><h2>Events</h2><ul id="events"><li class="empty"><span class="t"></span><span class="x">Nothing to report yet.</span></li></ul></div>
  <div><h2>Pipeline health</h2><dl class="health num" id="health"></dl></div>
</footer>
<script>
"use strict";
const WINDOW_MS = 20000;
const $ = id => document.getElementById(id);
const fmtLap = ms => { if (!ms) return "-"; const m = Math.floor(ms / 60000); return m + ":" + ((ms % 60000) / 1000).toFixed(3).padStart(6, "0"); };
const fmtSec = ms => { const s = Math.floor(ms / 1000); return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0"); };
const sec3 = ms => (ms / 1000).toFixed(3);
const us = v => (v === null ? "-" : v < 1000 ? v.toFixed(1) + " \u00B5s" : (v / 1000).toFixed(2) + " ms");

let samples = [];     // [t_ms, speed, throttle, brake, rpm, gear]
let lapMarks = [];    // {t, lap}
let lastLap = null, live = null, dirty = false, hoverX = null;

// ---- DOM panels -------------------------------------------------------------------
function tempColour(t) {
  const stops = [[250, [59, 111, 182]], [600, [208, 138, 30]], [900, [194, 59, 46]]];
  if (t <= stops[0][0]) return "rgb(" + stops[0][1].join(",") + ")";
  for (let i = 1; i < stops.length; i++) {
    if (t <= stops[i][0]) {
      const [t0, c0] = stops[i - 1], [t1, c1] = stops[i], f = (t - t0) / (t1 - t0);
      return "rgb(" + c0.map((v, k) => Math.round(v + (c1[k] - v) * f)).join(",") + ")";
    }
  }
  return "rgb(" + stops[2][1].join(",") + ")";
}
const wheelNames = ["FL", "FR", "RL", "RR"];
$("temps").innerHTML = wheelNames.map((w, i) =>
  '<div class="temp"><span>' + w + '</span><span class="bar"><span class="fill" id="tf' + i + '"></span><span class="limit" style="left:' + (1000 / 1200 * 100) + '%"></span></span><span class="val num" id="tv' + i + '">-</span></div>').join("");

function renderPanels(d) {
  $("lapno").textContent = d.lap.number || "-";
  $("laptime").textContent = fmtLap(d.lap.time_ms);
  $("best").textContent = fmtLap(d.lap.best_ms);
  const done = d.laps.length ? d.laps[d.laps.length - 1] : null;
  $("last").textContent = done ? fmtLap(done.ms) : "-";
  $("src").textContent = d.source;
  $("conn").textContent = d.done ? "Replay finished" : "Live";

  d.car.temps.forEach((t, i) => {
    $("tf" + i).style.width = Math.min(100, t / 1200 * 100) + "%";
    $("tf" + i).style.background = tempColour(t);
    $("tv" + i).textContent = Math.round(t) + " \u00B0C";
  });

  const bestS = d.lap.best_sectors;
  const rows = d.laps.slice().reverse().map(l => {
    const cell = (v, k) => '<td class="num' + (l.valid && v === bestS[k] ? " best" : "") + '">' + (l.valid ? sec3(v) : "-") + "</td>";
    const lapBest = l.valid && l.ms === d.lap.best_ms;
    return '<tr class="' + (l.valid ? "" : "void") + '"><td class="num">' + l.lap + '</td><td class="num' + (lapBest ? " best" : "") + '">' + fmtLap(l.ms) + "</td>" +
      cell(l.s[0], 0) + cell(l.s[1], 1) + cell(l.s[2], 2) + '<td class="num">' + Math.round(l.top) + "</td></tr>";
  });
  document.querySelector("#laps tbody").innerHTML = rows.join("") || '<tr><td colspan="6" class="empty">Waiting for the first completed lap.</td></tr>';
  const tr = d.lap.pace_trend_ms;
  $("trend").innerHTML = tr === null ? "Pace trend needs three timed laps."
    : "Pace trend <b class=\"num\">" + (tr >= 0 ? "+" : "") + tr.toFixed(0) + " ms per lap</b> over the last laps.";

  $("events").innerHTML = d.events.length ? d.events.map(e =>
    '<li class="' + e.type + '"><span class="t num">' + fmtSec(e.t * 1000) + '</span><span class="x"></span></li>').join("")
    : '<li class="empty"><span class="t"></span><span class="x">Nothing to report yet.</span></li>';
  document.querySelectorAll("#events li .x").forEach((el, i) => { if (d.events[i]) el.textContent = d.events[i].text; });

  const h = d.health;
  const kv = [
    ["Frames per second", Math.round(h.fps)],
    ["Source to decoded, p50 / p99", us(h.decode_us[0]) + " / " + us(h.decode_us[1])],
    ["Source to processed, p99.9 / max", us(h.proc_us[2]) + " / " + us(h.proc_us[3])],
    ["Queue peak", h.ring_peak_pct.toFixed(1) + " %"],
    ["Frames lost on the bus", h.lost],
    ["Frames dropped by the queue", h.dropped],
    ["Unknown ids / bad length", h.unknown + " / " + h.bad_dlc],
    ["Consumer wait / replay speed", h.wait + " / " + h.speed + "x"],
  ];
  $("health").innerHTML = kv.map(r => "<dt>" + r[0] + "</dt><dd>" + r[1] + "</dd>").join("");
}

// ---- trace canvas ---------------------------------------------------------------------
const lanes = [
  { name: "Speed km/h", min: 0, max: 360, ticks: [0, 100, 200, 300], frac: 0.46 },
  { name: "Throttle and brake %", min: 0, max: 100, ticks: [0, 50, 100], frac: 0.24 },
  { name: "Engine rpm, gear", min: 4000, max: 13000, ticks: [6000, 9000, 12000], frac: 0.30 },
];

function draw() {
  dirty = false;
  const c = $("trace"), dpr = window.devicePixelRatio || 1;
  const w = c.clientWidth, h = c.clientHeight;
  if (c.width !== Math.round(w * dpr) || c.height !== Math.round(h * dpr)) { c.width = Math.round(w * dpr); c.height = Math.round(h * dpr); }
  const g = c.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  g.font = "12px system-ui, sans-serif";
  if (!samples.length) { g.fillStyle = "#586373"; g.fillText("Waiting for telemetry.", 54, 30); return; }

  const left = 54, right = 12, top = 10, bottom = 22, gap = 10;
  const usable = h - top - bottom - gap * (lanes.length - 1);
  const tEnd = samples[samples.length - 1][0], tStart = tEnd - WINDOW_MS;
  const x = t => left + (t - tStart) / WINDOW_MS * (w - left - right);
  let y0 = top;
  lanes.forEach(l => { l.y0 = y0; l.h = usable * l.frac; y0 += l.h + gap; });
  const yv = (l, v) => l.y0 + l.h - (Math.min(l.max, Math.max(l.min, v)) - l.min) / (l.max - l.min) * l.h;

  // lane frames and grid
  lanes.forEach(l => {
    g.strokeStyle = "#B4BCC6"; g.lineWidth = 1; g.strokeRect(left + 0.5, l.y0 + 0.5, w - left - right, l.h);
    g.fillStyle = "#586373"; g.textAlign = "right"; g.textBaseline = "middle";
    l.ticks.forEach(t => {
      const yy = Math.round(yv(l, t)) + 0.5;
      g.strokeStyle = "rgba(180,188,198,0.55)"; g.beginPath(); g.moveTo(left, yy); g.lineTo(w - right, yy); g.stroke();
      g.fillText(String(t >= 1000 ? (t / 1000) + "k" : t), left - 6, yy);
    });
  });
  // time axis
  g.textAlign = "center"; g.textBaseline = "top"; g.fillStyle = "#586373";
  for (let t = Math.ceil(tStart / 5000) * 5000; t <= tEnd; t += 5000) {
    const xx = Math.round(x(t)) + 0.5;
    g.strokeStyle = "rgba(180,188,198,0.55)"; g.beginPath(); g.moveTo(xx, top); g.lineTo(xx, h - bottom); g.stroke();
    g.fillText(fmtSec(t), xx, h - bottom + 5);
  }
  // lap boundaries
  lapMarks.forEach(m => {
    if (m.t < tStart) return;
    const xx = Math.round(x(m.t)) + 0.5;
    g.strokeStyle = "#1B2430"; g.setLineDash([4, 3]); g.beginPath(); g.moveTo(xx, top); g.lineTo(xx, h - bottom); g.stroke(); g.setLineDash([]);
    g.fillStyle = "#1B2430"; g.textAlign = "left"; g.textBaseline = "top"; g.fillText("Lap " + m.lap, xx + 4, top + 3);
  });

  const visible = samples.filter(s => s[0] >= tStart);
  const stroke = (col, lane, idx) => {
    g.strokeStyle = col; g.lineWidth = 1.5; g.beginPath();
    visible.forEach((s, i) => { const px = x(s[0]), py = yv(lane, s[idx]); if (i) g.lineTo(px, py); else g.moveTo(px, py); });
    g.stroke();
  };
  const area = (col, lane, idx) => {
    if (!visible.length) return;
    g.fillStyle = col; g.beginPath(); g.moveTo(x(visible[0][0]), yv(lane, 0));
    visible.forEach(s => g.lineTo(x(s[0]), yv(lane, s[idx])));
    g.lineTo(x(visible[visible.length - 1][0]), yv(lane, 0)); g.closePath(); g.fill();
  };
  stroke("#1F4FA3", lanes[0], 1);
  area("rgba(46,139,87,0.45)", lanes[1], 2); stroke("#2E8B57", lanes[1], 2);
  area("rgba(194,59,46,0.45)", lanes[1], 3); stroke("#C23B2E", lanes[1], 3);
  stroke("#9A5E08", lanes[2], 4);
  // gear numbers at each change
  g.fillStyle = "#1B2430"; g.textAlign = "left"; g.textBaseline = "top";
  let pg = null;
  visible.forEach(s => { if (s[5] !== pg) { if (pg !== null) g.fillText(String(s[5]), x(s[0]) + 2, lanes[2].y0 + 3); pg = s[5]; } });

  // lane labels
  g.fillStyle = "#586373"; g.textAlign = "left"; g.textBaseline = "bottom";
  lanes.forEach(l => g.fillText(l.name, left + 6, l.y0 + l.h - 4));

  // hover read-out
  if (hoverX !== null && hoverX >= left && hoverX <= w - right) {
    const t = tStart + (hoverX - left) / (w - left - right) * WINDOW_MS;
    let best = visible[0], bd = Infinity;
    visible.forEach(s => { const dd = Math.abs(s[0] - t); if (dd < bd) { bd = dd; best = s; } });
    if (best) {
      const xx = Math.round(x(best[0])) + 0.5;
      g.strokeStyle = "#1B2430"; g.lineWidth = 1; g.beginPath(); g.moveTo(xx, top); g.lineTo(xx, h - bottom); g.stroke();
      const txt = fmtSec(best[0]) + "   " + Math.round(best[1]) + " km/h   throttle " + best[2] + "%   brake " + best[3] + "%   " + Math.round(best[4]) + " rpm   gear " + best[5];
      g.font = "13px system-ui, sans-serif";
      const tw = g.measureText(txt).width + 12;
      const bx = Math.min(w - right - tw, Math.max(left, xx - tw / 2));
      g.fillStyle = "#F3F5F7"; g.fillRect(bx, top + 22, tw, 22); g.strokeStyle = "#1B2430"; g.strokeRect(bx + 0.5, top + 22.5, tw, 22);
      g.fillStyle = "#1B2430"; g.textAlign = "left"; g.textBaseline = "middle"; g.fillText(txt, bx + 6, top + 33);
    }
  }
}
function schedule() { if (!dirty) { dirty = true; requestAnimationFrame(draw); } }
$("trace").addEventListener("mousemove", e => { hoverX = e.clientX - e.target.getBoundingClientRect().left; schedule(); });
$("trace").addEventListener("mouseleave", () => { hoverX = null; schedule(); });
window.addEventListener("resize", schedule);

// ---- data -----------------------------------------------------------------------------
function onSnapshot(d) {
  live = d;
  if (d.samples.length) {
    if (samples.length && d.samples[0][0] < samples[samples.length - 1][0] - 1000) { samples = []; lapMarks = []; lastLap = null; }
    samples.push(...d.samples);
    const cut = samples[samples.length - 1][0] - WINDOW_MS - 2000;
    if (samples[0][0] < cut) { let i = 0; while (i < samples.length && samples[i][0] < cut) i++; samples = samples.slice(i); }
    lapMarks = lapMarks.filter(m => m.t >= cut);
  }
  if (d.lap.number !== lastLap) {
    if (lastLap !== null && samples.length) lapMarks.push({ t: samples[samples.length - 1][0], lap: d.lap.number });
    lastLap = d.lap.number;
  }
  renderPanels(d);
  schedule();
}

const es = new EventSource("/events");
es.onmessage = e => { try { onSnapshot(JSON.parse(e.data)); } catch (err) { console.error("bad snapshot", err); } };
es.onerror = () => { if (!live || !live.done) $("conn").textContent = "Connection lost, retrying"; };
schedule();
</script>
</body>
</html>
)HTML";
}

}  // namespace f1tel
