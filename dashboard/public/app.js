// Dashboard N10 Pet Feeder — MQTT qua WebSocket (thay Firebase) + lịch sử từ backend SQLite.
// Cây topic & payload: docs/mqtt-payload.md
(() => {
  "use strict";

  const CFG = window.FEEDER_CONFIG;
  const BASE = `ce339/${CFG.GROUP}/feeder/${CFG.DEVICE}`;
  const TOPIC = {
    telemetry: `${BASE}/telemetry`, state: `${BASE}/state`, status: `${BASE}/status`,
    event: `${BASE}/event`, ack: `${BASE}/ack`, cmd: `${BASE}/cmd`, config: `${BASE}/config`,
  };
  const ACK_FINAL = ["done", "done_fallback", "error_busy", "error_invalid_grams", "error"];
  const ACK_TIMEOUT_MS = 30000;
  const LIVE_POINTS = 60;

  const $ = (id) => document.getElementById(id);
  const fmt = (v, d = 1) => (v == null || Number.isNaN(Number(v)) ? "--" : Number(v).toFixed(d));
  const hhmm = (h, m) => `${String(h).padStart(2, "0")}:${String(m).padStart(2, "0")}`;
  const clock = (sec) => new Date(sec * 1000).toLocaleTimeString("vi-VN", { hour: "2-digit", minute: "2-digit" });

  // ───────── Trạng thái dashboard ─────────
  let currentRecommended = 0;   // grams_per_meal trên máy
  let gramsLoaded = false;
  let deviceIsFeeding = false;
  let lastDispensed = null;
  let lastConfig = null;        // config retained gần nhất (để gửi lại đủ object)
  let lastState = null;
  let pendingCmd = null;        // { id, grams, sentAt, timer }
  let chartHours = 0;           // 0 = realtime
  let scheduleDirty = false;    // người dùng đang sửa giờ → không ghi đè từ state

  // ───────── Kết nối MQTT ─────────
  const client = mqtt.connect(CFG.BROKER_WS, {
    clientId: `n10-dash-${Math.random().toString(16).slice(2, 10)}`,
    clean: true, reconnectPeriod: 3000, connectTimeout: 10000, keepalive: 30,
  });

  function setConn(text, color) {
    $("conn-status").textContent = text;
    $("conn-status").style.color = color;
  }

  client.on("connect", () => {
    setConn("Đã kết nối broker", "var(--accent)");
    client.subscribe(
      [TOPIC.telemetry, TOPIC.state, TOPIC.status, TOPIC.event, TOPIC.ack, TOPIC.config], { qos: 1 });
  });
  client.on("reconnect", () => setConn("Đang kết nối lại...", "var(--muted)"));
  client.on("offline", () => setConn("Mất kết nối broker", "var(--danger)"));
  client.on("error", (e) => console.error("[MQTT]", e));

  client.on("message", (topic, buf) => {
    const text = buf.toString();
    if (topic === TOPIC.status) return onStatus(text.trim());
    let msg;
    try { msg = text ? JSON.parse(text) : {}; } catch { return console.warn("[MQTT] JSON lỗi", topic, text); }
    switch (topic) {
      case TOPIC.telemetry: return onTelemetry(msg);
      case TOPIC.state: return onState(msg);
      case TOPIC.event: return onEvent(msg);
      case TOPIC.ack: return onAck(msg);
      case TOPIC.config: lastConfig = msg; return;
    }
  });

  function publishJson(topic, obj, opts = { qos: 1 }) {
    if (!client.connected) throw new Error("Chưa kết nối broker");
    client.publish(topic, JSON.stringify(obj), opts);
  }

  // Gửi config retained: luôn gửi đủ object để ESP32 khôi phục sau restart
  function publishConfig(patch) {
    const base = lastConfig || {
      grams_per_meal: currentRecommended || undefined,
      schedule: lastState?.schedule,
    };
    const cfg = { ...base, ...patch };
    Object.keys(cfg).forEach((k) => cfg[k] === undefined && delete cfg[k]);
    publishJson(TOPIC.config, cfg, { qos: 1, retain: true });
    lastConfig = cfg;
  }

  // ───────── status (LWT) ─────────
  function onStatus(s) {
    const el = $("device-status");
    el.textContent = `Thiết bị ${CFG.DEVICE}: ${s === "online" ? "trực tuyến" : s === "offline" ? "ngoại tuyến" : s}`;
    el.style.color = s === "online" ? "var(--accent)" : "var(--danger)";
  }

  // ───────── telemetry ─────────
  function onTelemetry(t) {
    if (t.hopper_g != null) $("weight-val").textContent = fmt(t.hopper_g);
    if (t.tray_g != null) {
      const tray = Number(t.tray_g);
      $("tray-weight-val").textContent = fmt(tray);
      $("tray-state-text").textContent = tray <= 10 ? "Khay trống" : "Còn thức ăn trên khay";
    }
    if (chartHours === 0) pushLivePoint(t);
  }

  // ───────── state (retained) ─────────
  function onState(s) {
    lastState = s;

    // Đang xả
    const was = deviceIsFeeding;
    deviceIsFeeding = !!s.feeding;
    $("feeding-ind").classList.toggle("show", deviceIsFeeding);
    if (deviceIsFeeding && !was) resetConsumedUIForNewMeal();

    // Trạng thái thức ăn + cảnh báo (food_state hoặc low_food có hysteresis)
    const fs = s.food_state;
    if (fs === "PRESENT") {
      $("food-dot").className = "dot";
      $("food-state-text").textContent = s.low_food ? "Sắp hết thức ăn" : "Còn thức ăn";
    } else if (fs === "EMPTY") {
      $("food-dot").className = "dot empty";
      $("food-state-text").textContent = "Hết thức ăn";
    } else {
      $("food-state-text").textContent = "Chưa xác định";
    }
    $("alert-empty").classList.toggle("show", fs === "EMPTY" || !!s.low_food);
    $("alert-empty").textContent = fs === "EMPTY"
      ? "⚠️ Hộp thức ăn đã hết — vui lòng nạp thêm!"
      : "⚠️ Hộp thức ăn sắp hết — nên nạp thêm.";

    // Lịch
    if (Array.isArray(s.schedule) && !scheduleDirty) {
      if (s.schedule[0]) $("time0").value = hhmm(s.schedule[0].h, s.schedule[0].m);
      if (s.schedule[1]) $("time1").value = hhmm(s.schedule[1].h, s.schedule[1].m);
      $("schedule-display").textContent = `${$("time0").value || "--:--"} / ${$("time1").value || "--:--"}`;
    }

    // Khẩu phần
    gramsLoaded = true;
    const g = Number(s.grams_per_meal);
    if (g > 0) {
      currentRecommended = g;
      $("cons-recommended").textContent = g.toFixed(1) + " g";
    } else {
      currentRecommended = 0;
      $("manual-feed-status").textContent = "Máy chưa có khẩu phần";
    }
    updateDispensedTargetPreview();
    updateManualFeedUI();
  }

  // ───────── event ─────────
  function onEvent(e) {
    if (e.type === "feed") showDispensed(e);
    else if (e.type === "meal_consumed") showConsumed(e.consumed_g);
    else if (e.type === "anomaly") {
      const alertEl = $("cons-alert");
      alertEl.className = "consumed-alert show danger";
      alertEl.textContent = `🤖 AI: bỏ ăn bất thường (z = ${fmt(e.z, 2)})`;
    }
    scheduleMealLogRefresh();
  }

  function showDispensed(e) {
    lastDispensed = { target: Number(e.target_g) || 0, actual: Number(e.dispensed_g) };
    updateDispensedTargetPreview();
    $("disp-actual").textContent = fmt(e.dispensed_g) + " g";
    $("disp-time").textContent = e.ts ? clock(e.ts) : new Date().toLocaleTimeString("vi-VN", { hour: "2-digit", minute: "2-digit" });

    const diffEl = $("disp-diff");
    const { target, actual } = lastDispensed;
    if (!target) {
      diffEl.textContent = "Xả bằng nút/hẹn giờ — không có mục tiêu gram";
      diffEl.className = "dispense-diff warn";
      return;
    }
    const diff = actual - target;
    const abs = Math.abs(diff).toFixed(1);
    const pct = (Math.abs(diff) / target * 100).toFixed(0);
    if (Math.abs(diff) <= 2 || Math.abs(diff) / target <= 0.1) {
      diffEl.textContent = `✓ Đạt (lệch ${abs}g, ${pct}%)`;
      diffEl.className = "dispense-diff ok";
    } else {
      diffEl.textContent = `${diff > 0 ? "▲ Xả dư" : "▼ Xả thiếu"} ${abs}g (${pct}%)`;
      diffEl.className = "dispense-diff warn";
    }
  }

  function showConsumed(consumedRaw) {
    const consumed = Number(consumedRaw);
    if (Number.isNaN(consumed)) return;
    $("cons-actual").textContent = consumed.toFixed(1) + " g";
    $("consumed-section").style.display = "block";

    const recommended = currentRecommended || lastDispensed?.actual || consumed;
    if (recommended <= 0) return;
    const pct = consumed / recommended * 100;
    $("cons-bar").style.width = Math.min(pct, 120) + "%";
    $("cons-pct").textContent = pct.toFixed(0) + "%";

    const alertEl = $("cons-alert");
    const levels = [
      [50, "#e74c3c", "danger", `⚠️ Ăn rất ít (${pct.toFixed(0)}%) — kiểm tra sức khỏe thú cưng`],
      [80, "#f39c12", "warn", `💬 Ăn chưa đủ khẩu phần (${pct.toFixed(0)}%)`],
      [110.0001, "#2ecc71", "good", `✅ Ăn bình thường (${pct.toFixed(0)}%)`],
      [Infinity, "#95a5a6", "error", "❓ Tỉ lệ bất thường — có thể cân khay đang lệch"],
    ];
    const [, color, cls, text] = levels.find(([lim]) => pct < lim);
    $("cons-bar").style.background = color;
    alertEl.className = `consumed-alert show ${cls}`;
    alertEl.textContent = text;
  }

  function resetConsumedUIForNewMeal() {
    $("consumed-section").style.display = "block";
    $("cons-actual").textContent = "0.0 g";
    $("cons-bar").style.width = "0%";
    $("cons-bar").style.background = "#95a5a6";
    $("cons-pct").textContent = "0%";
    const alertEl = $("cons-alert");
    alertEl.className = "consumed-alert show warn";
    alertEl.textContent = "⏳ Đang chờ đo lượng ăn sau bữa...";
  }

  function updateDispensedTargetPreview() {
    const t = lastDispensed?.target > 0 ? lastDispensed.target : currentRecommended;
    $("disp-target").textContent = t > 0 ? t.toFixed(1) + " g" : "-- g";
  }

  // ───────── Cho ăn thủ công: cmd → ack ─────────
  function getManualFeedGrams() {
    if (currentRecommended > 0) return currentRecommended;
    if (window.lastPerMeal > 0) return window.lastPerMeal;
    return 0;
  }

  function updateManualFeedUI() {
    const grams = getManualFeedGrams();
    if (!gramsLoaded && !(window.lastPerMeal > 0)) {
      $("manual-gram-preview").textContent = "Đang chờ trạng thái máy...";
      $("btn-feed").disabled = true;
      return;
    }
    $("manual-gram-preview").textContent = grams > 0
      ? `Sẽ xả: ${grams.toFixed(1)} g`
      : "Chưa có khẩu phần — hãy tính hoặc áp dụng khẩu phần trước";
    $("btn-feed").disabled = deviceIsFeeding || grams <= 0 || !!pendingCmd;
  }
  window.updateManualFeedUI = updateManualFeedUI; // analyze() gọi lại

  $("btn-feed").addEventListener("click", () => {
    const grams = Math.round(getManualFeedGrams() * 10) / 10;
    if (!(grams > 0)) return;
    const id = Math.floor(Date.now() / 1000);
    try {
      publishJson(TOPIC.cmd, { id, action: "feed", grams });
    } catch (e) {
      $("manual-feed-status").textContent = e.message;
      return;
    }
    pendingCmd = {
      id, grams, sentAt: performance.now(),
      timer: setTimeout(() => finishCmd("timeout"), ACK_TIMEOUT_MS),
    };
    $("feeding-ind").classList.add("show");
    $("manual-feed-status").textContent = "Đã gửi lệnh, chờ máy phản hồi...";
    $("ack-latency").textContent = "";
    updateManualFeedUI();
  });

  function onAck(a) {
    if (!pendingCmd || a.id !== pendingCmd.id) return;
    const ms = performance.now() - pendingCmd.sentAt;
    if (a.result === "accepted") {
      pendingCmd.ackMs = ms;
      $("manual-feed-status").textContent = "Máy đã nhận lệnh, đang xả...";
      $("ack-latency").textContent = `Độ trễ lệnh → ack: ${ms.toFixed(0)} ms ${ms <= 2000 ? "✓" : "✗ (> 2 s)"}`;
    }
    if (ACK_FINAL.includes(a.result)) finishCmd(a.result, a);
  }

  function finishCmd(result, ack = {}) {
    if (!pendingCmd) return;
    clearTimeout(pendingCmd.timer);
    const { grams } = pendingCmd;
    const messages = {
      done: `✓ Đã cho ăn ${fmt(ack.dispensed_g ?? grams)}g`,
      done_fallback: "✓ Đã cho ăn (chế độ hẹn giờ — cân hộp không sẵn sàng)",
      error_busy: "Máy đang bận, vui lòng thử lại sau",
      error_invalid_grams: "Số gram không hợp lệ (5–300 g)",
      timeout: "Không nhận được phản hồi từ máy",
    };
    $("manual-feed-status").textContent = messages[result] || `Lỗi: ${result}`;
    pendingCmd = null;
    if (!deviceIsFeeding) $("feeding-ind").classList.remove("show");
    updateManualFeedUI();
  }

  // ───────── Lịch cho ăn → config ─────────
  ["time0", "time1"].forEach((id) => $(id).addEventListener("input", () => { scheduleDirty = true; }));

  $("btn-save").addEventListener("click", () => {
    const t0 = $("time0").value, t1 = $("time1").value;
    const status = $("save-status");
    if (!t0 || !t1) { status.textContent = "Vui lòng chọn đủ 2 giờ"; status.style.color = "var(--danger)"; return; }
    if (t0 === t1) { status.textContent = "Hai bữa không nên trùng giờ"; status.style.color = "var(--danger)"; return; }
    const toObj = (t) => { const [h, m] = t.split(":").map(Number); return { h, m }; };
    try {
      publishConfig({ schedule: [toObj(t0), toObj(t1)] });
      scheduleDirty = false;
      status.textContent = "✓ Đã gửi, chờ máy xác nhận";
      status.style.color = "var(--accent)";
      $("schedule-display").textContent = `${t0} / ${t1}`;
    } catch (e) {
      status.textContent = e.message;
      status.style.color = "var(--danger)";
    }
  });

  // ───────── Áp dụng khẩu phần → config ─────────
  $("btn-apply").addEventListener("click", () => {
    const grams = Math.round(window.lastPerMeal * 10) / 10;
    if (!(grams > 0)) return;
    const status = $("apply-status");
    if (grams < 5 || grams > 300) {
      status.textContent = "Khẩu phần phải trong 5–300 g/bữa";
      status.style.color = "var(--danger)";
      return;
    }
    try {
      publishConfig({ grams_per_meal: grams });
      status.textContent = `✓ Đã gửi ${grams.toFixed(1)}g/bữa xuống máy`;
      status.style.color = "var(--accent)";
    } catch (e) {
      status.textContent = e.message;
      status.style.color = "var(--danger)";
    }
  });

  // ───────── Biểu đồ khối lượng ─────────
  const chart = new Chart($("weight-chart"), {
    type: "line",
    data: {
      labels: [],
      datasets: [
        { label: "Hộp chứa (g)", data: [], borderColor: "#38bdf8", yAxisID: "y", pointRadius: 0, tension: 0.2 },
        { label: "Khay (g)", data: [], borderColor: "#6ee7b7", yAxisID: "y1", pointRadius: 0, tension: 0.2 },
      ],
    },
    options: {
      animation: false, maintainAspectRatio: false,
      interaction: { mode: "index", intersect: false },
      plugins: { legend: { labels: { color: "#94a3b8", boxWidth: 12 } } },
      scales: {
        x: { ticks: { color: "#64748b", maxTicksLimit: 6 }, grid: { color: "#2a2d3a" } },
        y: { position: "left", ticks: { color: "#38bdf8" }, grid: { color: "#2a2d3a" } },
        y1: { position: "right", ticks: { color: "#6ee7b7" }, grid: { drawOnChartArea: false } },
      },
    },
  });

  function pushLivePoint(t) {
    const d = chart.data;
    d.labels.push(new Date().toLocaleTimeString("vi-VN"));
    d.datasets[0].data.push(t.hopper_g);
    d.datasets[1].data.push(t.tray_g);
    if (d.labels.length > LIVE_POINTS) { d.labels.shift(); d.datasets.forEach((s) => s.data.shift()); }
    chart.update();
    $("chart-note").textContent = `Realtime — ${d.labels.length} điểm, cập nhật ${d.labels.at(-1)}`;
  }

  async function loadHistoryChart(hours) {
    try {
      const rows = await api(`/api/telemetry?hours=${hours}&device=${CFG.DEVICE}&limit=100000`);
      const step = Math.max(1, Math.ceil(rows.length / 400)); // tối đa ~400 điểm
      const pts = rows.filter((_, i) => i % step === 0);
      const opt = hours > 24
        ? { day: "2-digit", month: "2-digit", hour: "2-digit", minute: "2-digit" }
        : { hour: "2-digit", minute: "2-digit" };
      chart.data.labels = pts.map((r) => new Date(r.ts_recv * 1000).toLocaleString("vi-VN", opt));
      chart.data.datasets[0].data = pts.map((r) => r.hopper_g);
      chart.data.datasets[1].data = pts.map((r) => r.tray_g);
      chart.update();
      $("chart-note").textContent = `${rows.length} bản ghi từ SQLite (${hours} giờ)`;
    } catch (e) {
      $("chart-note").textContent = `Không tải được lịch sử: ${e.message}`;
    }
  }

  $("range-tabs").addEventListener("click", (ev) => {
    const btn = ev.target.closest(".range-btn");
    if (!btn) return;
    document.querySelectorAll(".range-btn").forEach((b) => b.classList.toggle("active", b === btn));
    chartHours = Number(btn.dataset.hours);
    chart.data.labels = [];
    chart.data.datasets.forEach((s) => { s.data = []; });
    chart.update();
    if (chartHours > 0) loadHistoryChart(chartHours);
    else $("chart-note").textContent = "Realtime — đang chờ telemetry...";
  });

  // ───────── Backend: lịch sử bữa ăn + CSV ─────────
  async function api(path) {
    const r = await fetch(CFG.API + path);
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    return r.json();
  }

  async function loadMealLog() {
    try {
      const meals = await api(`/api/meals?hours=168&device=${CFG.DEVICE}&limit=8`);
      const box = $("meal-log-list");
      if (!meals.length) { box.textContent = "Chưa có dữ liệu"; return; }
      box.innerHTML = meals.reverse().map((m) => {
        const target = m.target_g > 0 ? `${fmt(m.target_g)}g` : "Nút/hẹn giờ";
        const when = m.ts_feed ? new Date(m.ts_feed * 1000).toLocaleString("vi-VN",
          { day: "2-digit", month: "2-digit", hour: "2-digit", minute: "2-digit" }) : "--";
        const anomaly = m.anomaly_z != null ? ` <span class="tag-anomaly">⚠ bất thường (z=${fmt(m.anomaly_z, 2)})</span>` : "";
        return `<div class="meal-log-item">
            <div><strong>${when}</strong> — ${m.source || ""} · ${m.status || ""}${anomaly}</div>
            <div>Mục tiêu: ${target} | Xả: ${fmt(m.dispensed_g)}g | Ăn: ${fmt(m.consumed_g)}g</div>
          </div>`;
      }).join("");
      setBackend(true);
    } catch (e) {
      setBackend(false, e.message);
    }
  }

  let mealRefreshTimer = null;
  function scheduleMealLogRefresh() {
    clearTimeout(mealRefreshTimer);
    mealRefreshTimer = setTimeout(loadMealLog, 1000); // đợi backend ghi xong
  }

  function setBackend(ok, err) {
    const el = $("backend-status");
    el.textContent = ok ? `Backend: ${CFG.API} ✓` : `Backend: không kết nối được ${CFG.API} (${err})`;
    el.style.color = ok ? "var(--muted)" : "var(--danger)";
  }

  document.querySelectorAll(".export-link").forEach((a) => {
    a.href = `${CFG.API}/export/${a.dataset.table}.csv?hours=168&device=${CFG.DEVICE}`;
    a.target = "_blank";
  });

  loadMealLog();
  setInterval(loadMealLog, 60000);
  updateManualFeedUI();
})();
