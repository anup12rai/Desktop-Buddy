"use strict";
const $ = (s) => document.querySelector(s);
let pollTimer = null;
let lastChat = "";

async function api(path, opts = {}) {
  const res = await fetch(path, { credentials: "same-origin", headers: { "Content-Type": "application/json" }, ...opts });
  const data = await res.json().catch(() => ({}));
  if (res.status === 401 && path !== "/api/login") { showLogin(); throw new Error("Signed out"); }
  if (!res.ok) {
    let d = data.detail;
    if (Array.isArray(d)) d = d.map((x) => x.msg).join("; ");
    throw new Error(d || `Request failed (${res.status})`);
  }
  return data;
}

function setMsg(el, text, kind) { el.textContent = text; el.className = "msg " + (kind || ""); }

function showLogin() {
  clearInterval(pollTimer);
  $("#app").classList.add("hidden");
  $("#login").classList.remove("hidden");
  $("#adminPw").focus();
}
function showApp() {
  $("#login").classList.add("hidden");
  $("#app").classList.remove("hidden");
  refresh();
  clearInterval(pollTimer);
  pollTimer = setInterval(refresh, 3000);
}

/* ---------- status ---------- */
function setNode(id, cls, val, sub) {
  const n = $(id);
  n.className = "node " + cls;
  n.querySelector(".val").textContent = val;
  n.querySelector(".sub").textContent = sub || "";
}
const KEY_TEXT = {
  ok: ["ok", "Connected"], invalid: ["bad", "Key rejected"], limit: ["warn", "Limit reached"],
  network: ["warn", "API unreachable"], none: ["bad", "Not set"], unknown: ["idle", "Checking…"],
};

function render(s) {
  const online = s.online;
  setNode("#n-device", online ? "ok" : "bad", online ? "Online" : "Offline",
    s.seen_ago === null ? "Never connected" : `seen ${s.seen_ago}s ago${s.fw ? " · fw " + s.fw : ""}`);

  if (!online) setNode("#n-wifi", "idle", "Unknown", "");
  else if (s.wifi.connected) setNode("#n-wifi", "ok", s.wifi.ssid || "Connected", `${s.wifi.ip} · ${s.wifi.rssi} dBm`);
  else setNode("#n-wifi", "bad", "Disconnected", "Reconnecting automatically");

  if (!online) setNode("#n-key", "idle", "Unknown", "");
  else {
    const [cls, txt] = KEY_TEXT[s.api_key.status] || KEY_TEXT.unknown;
    setNode("#n-key", cls, txt, s.api_key.hint ? "key ending …" + s.api_key.hint : "");
  }

  if (s.chatbot_running) setNode("#n-bot", "ok", "Running", "Wi-Fi and key verified");
  else setNode("#n-bot", online ? "warn" : "idle", "Stopped", "Starts when Wi-Fi and key are verified");

  const err = $("#deviceError");
  err.textContent = online && s.device_error ? "Device: " + s.device_error : "";
  err.classList.toggle("hidden", !(online && s.device_error));

  const u = s.update;
  const map = { none: ["idle", "No updates"], pending: ["warn", "Pending"], applied: ["ok", "Applied"],
                warning: ["warn", "Applied with a warning"], failed: ["bad", "Failed"] };
  const [cls, label] = map[u.state] || map.none;
  const line = $("#updateLine");
  line.className = "update " + cls;
  line.querySelector(".pill").textContent = label;
  line.querySelector(".text").textContent = u.message;
}

async function refresh() {
  try { render(await api("/api/status")); } catch (e) { /* login screen handles 401 */ }
  try { renderChat(await api("/api/chat")); } catch (e) { /* ignore */ }
}

/* ---------- credentials form ---------- */
$("#cfgForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  const msg = $("#cfgMsg"), btn = $("#saveBtn");
  const body = {};
  const ssid = $("#ssid").value, pw = $("#password").value, key = $("#apikey").value.trim();
  if (ssid) body.ssid = ssid;
  if (pw) body.password = pw; else if ($("#open").checked) body.password = "";
  if (key) body.api_key = key;
  if (!Object.keys(body).length) { setMsg(msg, "Enter at least one value to update.", "err"); return; }
  btn.disabled = true;
  try {
    await api("/api/config", { method: "PUT", body: JSON.stringify(body) });
    $("#password").value = ""; $("#apikey").value = ""; $("#open").checked = false;
    setMsg(msg, "Sent. Watch the status above for the result.", "good");
    refresh();
  } catch (err) { setMsg(msg, err.message, "err"); }
  btn.disabled = false;
});

/* ---------- chat ---------- */
function renderChat(list) {
  const sig = JSON.stringify(list);
  if (sig === lastChat) return;
  lastChat = sig;
  const log = $("#chatLog");
  const stick = log.scrollHeight - log.scrollTop - log.clientHeight < 40;
  log.replaceChildren();
  const add = (cls, text) => { const d = document.createElement("div"); d.className = "bubble " + cls; d.textContent = text; log.appendChild(d); };
  for (const m of list) {
    add("me", m.text);
    if (m.status === "done") add("bot", m.reply);
    else if (m.status === "error") add("err", m.error || "Something went wrong.");
    else add("wait", "Waiting for the device…");
  }
  if (stick) log.scrollTop = log.scrollHeight;
}

$("#chatForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  const input = $("#chatText"), text = input.value.trim();
  if (!text) return;
  $("#sendBtn").disabled = true;
  try {
    await api("/api/chat", { method: "POST", body: JSON.stringify({ text }) });
    input.value = ""; setMsg($("#chatMsg"), "");
    renderChat(await api("/api/chat"));
  } catch (err) { setMsg($("#chatMsg"), err.message, "err"); }
  $("#sendBtn").disabled = false;
  input.focus();
});

/* ---------- login / logout ---------- */
$("#loginForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  try {
    await api("/api/login", { method: "POST", body: JSON.stringify({ password: $("#adminPw").value }) });
    $("#adminPw").value = ""; setMsg($("#loginMsg"), ""); showApp();
  } catch (err) { setMsg($("#loginMsg"), err.message, "err"); }
});
$("#logout").addEventListener("click", async () => { await api("/api/logout", { method: "POST" }).catch(() => {}); showLogin(); });

(async () => { try { await api("/api/status"); showApp(); } catch (e) { showLogin(); } })();
