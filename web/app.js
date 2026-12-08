import {LayoutView, readRectangles} from "./gds.js";

const $ = id => document.getElementById(id);
const methods = {cluster: "聚类", random: "均匀随机", quadratic: "二次解析"};
const number = new Intl.NumberFormat("zh-CN", {maximumFractionDigits: 2});
const layout = new LayoutView($("layout"), $("layers"));
const steps = [...$("stages").children];
const tabs = [...document.querySelectorAll("button[data-view]")];
const links = [...document.querySelectorAll("a[data-file]")];
let result = null, view = "gds", gdsPromise, shownJob = null;
let selection = 0, render = 0, submitting = false;

const artifact = (caseName, run, type) =>
  `/api/runs/${encodeURIComponent(caseName)}/${encodeURIComponent(run)}/${type}`;
const duration = seconds => Number.isFinite(seconds) ? `${number.format(seconds)} 秒` : "—";

async function request(url, options) {
  const response = await fetch(url, options);
  const data = await response.json();
  if (!response.ok) throw new Error(data.error || `请求失败（${response.status}）`);
  return data;
}

function empty(message) {
  $("placeholder").hidden = false;
  $("placeholder").querySelector("p").textContent = message;
  $("layout").hidden = $("bitmap").hidden = $("gds-tools").hidden = true;
}

async function displayView() {
  const revision = ++render;
  tabs.forEach(tab => tab.setAttribute("aria-pressed", String(tab.dataset.view === view)));
  if (!result) return empty("选择历史结果，或开始一次布局");
  const path = type => artifact(result.case, result.run, type);
  empty("正在加载布局…");
  if (view !== "gds") {
    const image = $("bitmap");
    image.alt = view === "before" ? "合法化前固定对象重叠视图" : "合法化后的布局图";
    image.onload = () => {
      if (render !== revision) return;
      $("placeholder").hidden = true;
      image.hidden = false;
    };
    image.onerror = () => {
      if (render === revision) empty("布局图加载失败。");
    };
    image.src = path(view);
    return;
  }
  try {
    gdsPromise ??= fetch(path("gds")).then(response => {
      if (!response.ok) throw new Error("无法读取 GDS 文件。");
      return response.arrayBuffer();
    }).then(readRectangles);
    const data = await gdsPromise;
    if (render !== revision) return;
    $("placeholder").hidden = true;
    $("layout").hidden = $("gds-tools").hidden = false;
    layout.setData(data);
  } catch (error) {
    if (render === revision) {
      gdsPromise = null;
      empty(error.message);
    }
  }
}

async function showResult(caseName, run, elapsed) {
  const revision = ++selection;
  const report = await request(artifact(caseName, run, "report"));
  if (selection !== revision) return;
  result = {case: caseName, run};
  gdsPromise = null;
  $("result-label").textContent = `${caseName} · ${run} · ${methods[report.initial_method] || "布局结果"}`;
  $("hpwl").textContent = Number.isFinite(report.hpwl) ? number.format(report.hpwl) : "—";
  $("iterations").textContent = report.global_iterations ?? "—";
  $("elapsed").textContent = duration(elapsed);
  $("elapsed").title = Number.isFinite(elapsed) ? "从启动构建到导出结束的实际时间" : "历史结果未记录完整流程用时";
  $("legal").textContent = report.legalize?.after_legal ? "通过" : "未通过";
  links.forEach(link => { link.href = artifact(caseName, run, link.dataset.file) + (link.hasAttribute("download") ? "?download" : ""); });
  $("downloads").hidden = false;
  await displayView();
}

async function history(preferred) {
  const runs = await request("/api/runs");
  const select = $("history");
  select.replaceChildren(new Option(runs.length ? "查看历史结果" : "暂无历史结果", ""));
  runs.forEach(item => {
    const label = `${item.case} · ${item.run} · ${methods[item.method] || "布局结果"}`;
    select.add(new Option(label, JSON.stringify([item.case, item.run])));
  });
  if (preferred) select.value = JSON.stringify(preferred);
  return runs;
}

function progress(job) {
  const state = job?.state;
  $("start").disabled = state === "running";
  $("start").textContent = state === "running" ? "布局进行中…" : "开始布局流程";
  $("clock").textContent = job ? duration(job.elapsed) : "—";
  steps.forEach((step, index) => {
    step.className = state === "done" || (job && index < job.stage) ? "done"
      : job && index === job.stage ? (state === "failed" ? "failed" : "current") : "";
    if (step.className === "current") step.setAttribute("aria-current", "step");
    else step.removeAttribute("aria-current");
  });
  $("detail").textContent = state === "failed" ? job.error : state === "done" ? "布局流程完成"
    : job?.detail || "";
  const errorLink = $("error-log");
  errorLink.hidden = !(state === "failed" && job.run && job.error_log);
  if (!errorLink.hidden) errorLink.href = artifact(job.case, job.run, job.error_log);
}

async function poll() {
  try {
    const job = await request("/api/job");
    if (submitting) return;
    progress(job);
    if (job?.state === "done" && shownJob !== job.started_at) {
      await history([job.case, job.run]);
      await showResult(job.case, job.run, job.elapsed);
      shownJob = job.started_at;
    }
  } catch (error) {
    $("feedback").textContent = error.message;
  } finally {
    setTimeout(poll, 750);
  }
}

$("launch").addEventListener("submit", async event => {
  event.preventDefault();
  $("feedback").textContent = "";
  $("start").disabled = true;
  submitting = true;
  try {
    const job = await request("/api/job", {
      method: "POST", headers: {"Content-Type": "application/json"},
      body: JSON.stringify({case: $("case").value.trim(), method: $("method").value}),
    });
    progress(job);
  } catch (error) {
    $("feedback").textContent = error.message;
    $("start").disabled = false;
  } finally {
    submitting = false;
  }
});
$("history").addEventListener("change", async event => {
  if (!event.target.value) return;
  try {
    const [caseName, run] = JSON.parse(event.target.value);
    const job = await request("/api/job");
    await showResult(caseName, run, job?.case === caseName && job.run === run ? job.elapsed : undefined);
  } catch (error) { $("feedback").textContent = error.message; }
});
tabs.forEach(tab => tab.addEventListener("click", () => {
  view = tab.dataset.view;
  displayView();
}));
$("fit").addEventListener("click", () => layout.fit());

try {
  const cases = await request("/api/cases");
  cases.forEach(name => $("cases").append(new Option(name)));
  $("case").value = cases.includes("adaptec1") ? "adaptec1" : cases[0] || "";
  const runs = await history();
  if (runs.length) {
    const {case: caseName, run} = runs[0];
    $("history").value = JSON.stringify([caseName, run]);
    await showResult(caseName, run);
  }
} catch (error) { $("feedback").textContent = error.message; }
poll();
