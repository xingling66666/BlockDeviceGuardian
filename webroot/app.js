"use strict";

const MODDIR = "/data/adb/modules/blockguardian";
const CONTROL = `sh ${MODDIR}/control.sh`;
const $ = id => document.getElementById(id);
const hasBridge = () => typeof window.ksu?.exec === "function";
const noBridge = "未检测到 ksu.exec 接口，请通过管理器打开 WebUI。";
const configFields = ["cfg-protect-all", "cfg-strict-read", "cfg-dry-run", "cfg-mode", "cfg-grace"];
let state = null;
let savedConfig = null;
let selectedMode = "";
let dirty = false;
let busy = false;
let refreshTask = null;
let updatedAt = "";

// A WebView can disallow storage. Only the theme preference needs persistence.
const systemDark = matchMedia("(prefers-color-scheme: dark)");
let theme = "auto";
try {
  const stored = localStorage.getItem("bdg-theme");
  if (["light", "dark"].includes(stored)) theme = stored;
} catch {}
function applyTheme() {
  mdui.setTheme(theme === "auto" ? (systemDark.matches ? "dark" : "light") : theme);
}
mdui.setColorScheme("#315ccf");
applyTheme();
systemDark.addEventListener("change", applyTheme);
$("theme-menu").value = theme;
$("theme-menu").addEventListener("change", () => {
  const menu = $("theme-menu");
  if (!menu.value) { menu.value = theme; return; }
  theme = menu.value;
  applyTheme();
  try { localStorage.setItem("bdg-theme", theme); } catch {}
});

$("nav").addEventListener("change", () => {
  for (const page of document.querySelectorAll(".page")) {
    page.hidden = page.id !== $("nav").value;
  }
  window.scrollTo(0, 0);
});

function notify(message) {
  // Only use fixed UI strings here; mdui.snackbar interprets HTML.
  mdui.snackbar({ message, autoCloseDelay: 2200, placement: "top", closeOnOutsideClick: true });
}

function showInfo(title, message) {
  $("info-dialog").headline = title;
  $("info-body").textContent = message;
  $("info-dialog").open = true;
}
$("dismiss").onclick = () => { $("info-dialog").open = false; };

// KernelSU-compatible hosts may use a callback, Promise, or synchronous string.
function exec(cmd) {
  return new Promise(resolve => {
    if (!hasBridge()) {
      resolve({ errno: -1, stdout: "", stderr: noBridge });
      return;
    }
    const name = `bdg_cb_${Date.now()}_${Math.floor(Math.random() * 1e6)}`;
    const timer = setTimeout(() => finish(124, "", "命令超时"), 30000);
    function finish(errno, stdout, stderr) {
      clearTimeout(timer);
      delete window[name];
      resolve({ errno: Number(errno), stdout: stdout || "", stderr: stderr || "" });
    }
    window[name] = finish;
    try {
      const result = window.ksu.exec(cmd, "{}", name);
      if (typeof result === "string") finish(0, result, "");
      else if (result?.then) {
        result.then(r => typeof r === "string" ? finish(0, r, "") :
          finish(r.errno ?? 0, r.stdout, r.stderr)).catch(e => finish(1, "", String(e)));
      }
    } catch (e) { finish(1, "", String(e)); }
  });
}

function parseKV(text) {
  const values = {};
  for (const [, key, value] of text.matchAll(/([A-Za-z_][A-Za-z0-9_]*)=([^\s]+)/g)) {
    // The live /proc values precede the on-disk settings repeated by control.sh.
    if (!(key in values)) values[key] = value;
  }
  return values;
}

function output(r) {
  return [r.stdout, r.stderr].filter(Boolean).join("\n").trim() || "（无输出）";
}

function parseStatus(r) {
  const loaded = r.stdout.match(/^loaded: (yes|no)\b/m);
  if (r.errno !== 0 || !loaded) return null;
  return {
    ...parseKV(r.stdout),
    loaded: loaded[1] === "yes",
    disabled: /^disabled: yes/m.test(r.stdout),
    key: r.stdout.match(/^keyhash: (set|missing)/m)?.[1],
  };
}

function renderHero() {
  function show(title, subtitle, action, tone = "idle") {
    $("hero").dataset.tone = tone;
    $("hero-title").textContent = title;
    $("hero-sub").textContent = subtitle;
    for (const button of document.querySelectorAll(".hero-actions mdui-button")) {
      button.hidden = button.id !== `btn-${action}`;
    }
  }
  if (!hasBridge()) return show("尚未连接", "请从模块管理器打开 WebUI", "retry");
  if (!state) return show("状态读取失败", "请查看日志中的错误信息", "retry", "caution");
  if (state.disabled && !state.loaded) return show("OTA 模式", "保护已停用，不会自动加载", "help", "caution");
  if (!state.loaded) return show("模块未加载", "将按已保存的配置加载", "load");
  if (state.armed === "0") return show("保护已暂停", "内核模块仍在运行", state.disabled ? "help" : "arm", "caution");
  if (state.armed !== "1" || !["0", "1"].includes(state.dry_run)) {
    return show("状态不完整", "无法确认保护是否生效", "retry", "caution");
  }
  if (Number(state.left) > 0) return show("宽限期内", `还将放行 ${state.left} 秒`, "disarm", "caution");
  if (state.dry_run === "1") return show("观察模式", "仅记录，不实际拦截访问", "disarm", "caution");
  if (state.protect_all === "0" && state.protect === "0") return show("保护清单为空", "没有匹配的块设备", "disarm", "caution");
  show("保护已生效", state.strict_read === "0" ? "正在拦截未授权的写入" : "正在拦截未授权的读写", "disarm", "active");
}

function renderStatus() {
  renderHero();
  $("guide").hidden = hasBridge();
  $("runtime").hidden = !hasBridge();
  $("metrics").hidden = !state?.loaded;
  const s = state || {};
  for (const [id, count] of [["st-denied", s.denied], ["st-would", s.would_deny]]) {
    const value = /^\d+$/.test(count) ? count.replace(/\B(?=(\d{3})+(?!\d))/g, ",") : "—";
    $(id).textContent = value;
    $(id).classList.toggle("long", value.length > 6);
  }
  $("st-scope").textContent = !s.loaded ? "—" : s.protect_all === "1" ? "全部（不含 loop）" :
    s.protect != null ? `清单内 ${s.protect} 个设备` : "—";
  $("st-mode").textContent = s.mode?.split("(")[0] || "—";
  $("st-strict").textContent = s.strict_read === "1" ? "已开启" : s.strict_read === "0" ? "已关闭" : "—";
  $("st-strict").dataset.ok = s.strict_read === "1" ? "true" : "";
  $("st-key").textContent = s.key === "set" ? "已设置" : s.key === "missing" ? "缺失" : "—";
  $("st-key").dataset.ok = s.key === "missing" ? "false" : "";
  $("st-disabled").textContent = !state ? "—" : s.disabled ? "已开启" : "已关闭";
  if ($("log-hint")) {
    $("log-hint").textContent = hasBridge() ? "点击「读取日志」查看最近被拦截的进程" : "连接管理器后可读取内核日志";
  }
  renderTime();
}

function renderTime() {
  const interval = $("auto").checked ? "每 5 秒" : "手动刷新";
  $("refresh-time").textContent = updatedAt ? `${interval} · 更新于 ${updatedAt}` :
    $("auto").checked ? "每 5 秒检查一次" : "已关闭，请手动刷新";
}

function configValues() {
  return {
    protect_all: Number($("cfg-protect-all").checked),
    strict_read: Number($("cfg-strict-read").checked),
    dry_run: Number($("cfg-dry-run").checked),
    mode: $("cfg-mode").value,
    grace: $("cfg-grace").value,
  };
}

function restoreConfig() {
  if (!savedConfig) return;
  $("cfg-protect-all").checked = Boolean(savedConfig.protect_all);
  $("cfg-strict-read").checked = Boolean(savedConfig.strict_read);
  $("cfg-dry-run").checked = Boolean(savedConfig.dry_run);
  selectedMode = savedConfig.mode;
  $("cfg-mode").value = selectedMode;
  $("cfg-grace").value = savedConfig.grace;
  dirty = false;
}

function updateControls() {
  const locked = !state || state.loaded || !savedConfig;
  for (const id of configFields) $(id).disabled = busy || locked;
  $("btn-save").disabled = busy || locked || !dirty;
  $("btn-reset").hidden = $("dirty").hidden = !dirty;
  $("btn-reset").disabled = busy || !savedConfig;
  $("cfg-note").textContent = !state ? "无法读取模块状态，配置暂不可用。" :
    !savedConfig ? "未能读取配置，请刷新重试。" :
    state.loaded ? "模块已加载，配置已锁定。请先用密钥卸载模块再修改。" : "保存后，下次加载模块时生效。";
  for (const id of ["btn-load", "btn-arm", "btn-disarm", "btn-refresh", "btn-retry"]) {
    $(id).disabled = busy || $(id).hidden;
  }
  $("btn-kmi").disabled = busy || !hasBridge();
  $("btn-denials").disabled = !hasBridge() || $("btn-denials").loading;
  $("btn-unload").disabled = busy || !state?.loaded;
  $("btn-ota").disabled = busy || !state || state.disabled;
}

function onEdit() {
  if (!savedConfig) return;
  // mdui-select allows deselecting the current item. MODE must always have a value.
  if (!$("cfg-mode").value) $("cfg-mode").value = selectedMode;
  const next = configValues();
  selectedMode = next.mode;
  dirty = Object.keys(next).some(key => next[key] !== savedConfig[key]);
  updateControls();
}
for (const id of configFields) $(id).addEventListener(id === "cfg-grace" ? "input" : "change", onEdit);
$("btn-reset").onclick = () => { restoreConfig(); updateControls(); };

async function readState() {
  const [status, conf] = await Promise.all([exec(`${CONTROL} status`), exec(`cat ${MODDIR}/config.conf`)]);
  state = parseStatus(status);
  updatedAt = state ? new Date().toTimeString().slice(0, 8) : "";
  $("log").textContent = output(status);
  const c = parseKV(conf.stdout);
  savedConfig = conf.errno || !conf.stdout.trim() ? null : {
    protect_all: Number(c.PROTECT_ALL !== "0"), strict_read: Number(c.STRICT_READ !== "0"),
    dry_run: Number(c.DRY_RUN === "1"), mode: c.MODE === "system" ? "system" : "strict", grace: c.GRACE ?? "0",
  };
  if (!dirty && savedConfig) restoreConfig();
  renderStatus();
  updateControls();
}

function refresh(manual = false) {
  if (busy || $("confirm").open) return;
  if (refreshTask) return refreshTask;
  $("btn-refresh").loading = manual;
  refreshTask = readState().then(() => {
    if (manual) notify(state ? "状态已更新" : "无法连接，请检查管理器");
  }).finally(() => {
    refreshTask = null;
    $("btn-refresh").loading = false;
  });
  return refreshTask;
}

// Serialize mutations with pending reads so a late refresh cannot undo their UI state.
async function run(button, label, args, key = "") {
  await refreshTask;
  if (busy || button.disabled || button.hidden) return;
  busy = true;
  button.loading = true;
  updateControls();
  try {
    if (key) args += " '" + key.replace(/'/g, "'\\''") + "'";
    const r = await exec(`${CONTROL} ${args}`);
    if (r.errno === 0 && button === $("btn-save")) dirty = false;
    await readState();
    // String-only bridges don't report exit codes. Verify the actual pause state.
    const ok = r.errno === 0 && (button !== $("btn-disarm") || (state?.loaded && state.armed === "0"));
    // Don't display bridge errors that may include the command (and therefore the key).
    const message = key ? (ok ? `${label}成功` : `${label}失败，请检查密钥或模块状态。`) : output(r);
    $("result").hidden = false;
    $("result-title").textContent = label;
    $("output").textContent = `${message}\n[exit ${r.errno}]`;
    if (!ok || button === $("btn-kmi")) showInfo(ok ? label : `${label}失败`, message);
    else notify(`${label}成功`);
  } finally {
    button.loading = false;
    busy = false;
    updateControls();
  }
}

$("btn-refresh").onclick = $("btn-retry").onclick = () => refresh(true);
$("auto").addEventListener("change", () => { renderTime(); if ($("auto").checked) refresh(); });
$("btn-help").onclick = () => showInfo("恢复自动加载", "请在 root 管理器中重新启用 BlockDeviceGuardian，然后重启设备。开机完成后会自动加载并启用保护。");
$("btn-load").onclick = () => {
  if (dirty) {
    $("nav").value = "settings";
    notify("请先保存或撤销配置修改");
    return;
  }
  run($("btn-load"), "加载模块", "load");
};
$("btn-arm").onclick = () => run($("btn-arm"), "恢复保护", "arm");
$("btn-kmi").onclick = () => run($("btn-kmi"), "检测 KMI", "detect-kmi");
$("btn-save").onclick = () => {
  const c = configValues();
  if (!["strict", "system"].includes(c.mode)) { notify("请选择运行模式"); return; }
  if (!/^\d+$/.test(c.grace) || Number(c.grace) > 3600) {
    notify("宽限期须为 0 至 3600 的整数");
    $("cfg-grace").focus();
    return;
  }
  run($("btn-save"), "保存配置", `set protect_all=${c.protect_all} strict_read=${c.strict_read} dry_run=${c.dry_run} mode=${c.mode} grace=${Number(c.grace)}`);
};

function confirmAction(action, label, warning) {
  const dialog = $("confirm");
  const key = $("key");
  dialog.headline = `${label}？`;
  $("warning").textContent = warning;
  key.value = "";
  $("proceed").textContent = label;
  $("proceed").disabled = true;
  $("proceed").onclick = () => {
    const value = key.value.trim();
    if (!dialog.open || !value) return;
    key.value = "";
    dialog.open = false;
    run($(`btn-${action}`), label, action, value);
  };
  dialog.open = true;
}
$("key").addEventListener("input", () => { $("proceed").disabled = !$("key").value.trim(); });
$("cancel").onclick = () => { $("confirm").open = false; };
$("confirm").addEventListener("close", () => { $("key").value = ""; });
$("btn-disarm").onclick = () => confirmAction("disarm", "暂停保护", "暂停后不再拦截块设备访问。模块仍会驻留，可随时恢复保护。");
$("btn-unload").onclick = () => confirmAction("unload", "卸载模块", "卸载后块设备保护会立即停止。再次加载或重启后可恢复保护。");
$("btn-ota").onclick = () => confirmAction("ota", "进入 OTA 模式", "将卸载模块并禁用自动加载。重启不会恢复保护，请在升级后从管理器手动启用。");

function renderEmpty(message) {
  const box = $("denials");
  box.className = "empty";
  box.textContent = message;
  $("samples").hidden = true;
}

async function loadDenials() {
  const button = $("btn-denials");
  if (button.disabled || button.loading) return;
  button.disabled = button.loading = true;
  renderEmpty("正在读取内核日志…");
  const filter = "grep -E 'BlockDeviceGuardian.*(denied|would deny) block open' | tail -n 200";
  const r = await exec(`out=$(dmesg 2>/dev/null | ${filter}); ` +
    `if [ -z "$out" ]; then out=$(logcat -d -b kernel 2>/dev/null | ${filter}); fi; printf '%s' "$out"`);
  button.loading = false;
  button.disabled = !hasBridge();
  if (r.errno !== 0) return renderEmpty(`读取失败：${output(r)}`);
  const lines = r.stdout.split("\n").map(line => line.trim()).filter(Boolean);
  if (!lines.length) return renderEmpty("未读到拦截记录，日志可能已被清除。");
  const counts = new Map();
  for (const line of lines) {
    const name = line.match(/comm=(.+)$/)?.[1] || "（未知）";
    counts.set(name, (counts.get(name) || 0) + 1);
  }
  const box = $("denials");
  box.className = "";
  box.textContent = `共 ${lines.length} 条记录 · ${counts.size} 个进程`;
  for (const [name, count] of [...counts].sort((a, b) => b[1] - a[1])) {
    const row = document.createElement("div");
    row.className = "denial";
    const comm = document.createElement("span");
    comm.textContent = name;
    const number = document.createElement("span");
    number.textContent = `${count} 次`;
    const bar = document.createElement("mdui-linear-progress");
    bar.value = count / lines.length;
    bar.setAttribute("aria-hidden", "true");
    row.append(comm, number, bar);
    box.append(row);
  }
  $("samples").hidden = false;
  $("samples").querySelector("pre").textContent = lines.slice(-20).reverse().join("\n");
}
$("btn-denials").onclick = loadDenials;

function autoRefresh() {
  if (!document.hidden && $("auto").checked) refresh();
}
refresh();
setInterval(autoRefresh, 5000);
document.addEventListener("visibilitychange", autoRefresh);
