"use strict";

// Linux desktop rows from bench/charts/results.csv. Times are in milliseconds.
const tiers = [
  { pops: 1_024, compute: 0.0235, ui: 0.0587, full: 0.0531, cpu: 0.0273 },
  { pops: 50_000, compute: 0.0323, ui: 0.0619, full: 0.1252, cpu: 0.2349 },
  { pops: 1_000_000, compute: 0.1566, ui: 0.1807, full: 1.3328, cpu: 3.1407 },
  { pops: 6_000_000, compute: 1.0919, ui: 1.2228, full: 7.9502, cpu: 18.2302 },
  { pops: 10_000_000, compute: 1.8529, ui: 2.0445, full: 12.3573, cpu: 31.1733 },
  { pops: 50_000_000, compute: 9.5645, ui: 9.953, full: 64.8769, cpu: 152.831 },
  { pops: 100_000_000, compute: 19.0308, ui: 19.4413, full: 129.438, cpu: 308.875 },
];

const modes = {
  compute: {
    key: "compute",
    title: "GPU compute time",
    detail: "GPU rules only",
    note: "GPU rules only.\nCPU bar shows the full tick.",
  },
  ui: {
    key: "ui",
    title: "Full tick time",
    detail: "GPU with UI readback",
    note: "Reads map and UI data.\nPop data stays on the GPU.",
  },
  pops: {
    key: "full",
    title: "Full tick time",
    detail: "GPU with full readback",
    note: "Reads all pops to the CPU.\nIncludes map and UI data.",
  },
};

const controls = document.querySelector("#benchmark-controls");
const slider = document.querySelector("#world-size");
const population = document.querySelector("#world-pops");
const title = document.querySelector("#benchmark-metric");
const detail = document.querySelector("#gpu-detail");
const note = document.querySelector("#benchmark-mode-note");
const summary = document.querySelector("#benchmark-summary");
const chart = controls.closest(".benchmark-chart");
const axis = chart.querySelectorAll(".benchmark-axis span");
const gpuRow = chart.querySelector(".benchmark-row.gpu");
const cpuRow = chart.querySelector(".benchmark-row.cpu");
const english = new Intl.NumberFormat("en", { maximumFractionDigits: 4 });
const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");
const changingLabels = [
  population, title, detail, note, ...axis,
  gpuRow.querySelector("strong"), cpuRow.querySelector("strong"),
];

function formatTime(value) {
  return `${value.toFixed(value < 1 ? 3 : 2)} ms`;
}

function updateBar(row, value, maximum) {
  row.querySelector("strong").textContent = formatTime(value);
  row.querySelector(".bar-track span").style.width = `${value / maximum * 100}%`;
}

function renderBenchmark() {
  const tier = tiers[slider.valueAsNumber];
  const mode = modes[controls.elements.readback.value];
  const gpu = tier[mode.key];

  const worldLabel = `${english.format(tier.pops)} pops`;
  population.value = worldLabel;
  slider.setAttribute("aria-valuetext", worldLabel);
  title.textContent = mode.title;
  detail.textContent = mode.detail;
  note.textContent = mode.note;

  const quarter = Math.max(gpu, tier.cpu) / 4;
  const magnitude = 10 ** Math.floor(Math.log10(quarter));
  const step = [1, 2, 2.5, 5, 10].find(candidate => candidate * magnitude >= quarter) * magnitude;
  const maximum = step * 4;
  axis.forEach((tick, index) => {
    tick.textContent = english.format(step * index) + (index === axis.length - 1 ? " ms" : "");
  });
  updateBar(gpuRow, gpu, maximum);
  updateBar(cpuRow, tier.cpu, maximum);

  summary.textContent = `${worldLabel}. RTX 4070 Ti ${formatTime(gpu)}. Ryzen 7 7800X3D ${formatTime(tier.cpu)}.`;
}

function transitionBenchmark() {
  const previousText = changingLabels.map(label => label.textContent);
  renderBenchmark();
  if (reducedMotion.matches) return;

  changingLabels.forEach((label, index) => {
    if (label.textContent === previousText[index]) return;
    label.getAnimations().forEach(animation => animation.cancel());
    label.animate([{ opacity: 0.68 }, { opacity: 1 }], { duration: 200, easing: "ease-out" });
  });
}

slider.addEventListener("input", transitionBenchmark);
controls.querySelector(".readback").addEventListener("change", transitionBenchmark);
renderBenchmark();
controls.hidden = false;
