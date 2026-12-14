/* Enterprise Modular BMS Live Dashboard Controller
 * Connects directly over WSS (CORS-free) to Wokwi ESP32 MQTT stream,
 * merges MQTT retained state/history/faults with browser localStorage so
 * reopening the GitHub Pages site at any later time displays complete context.
 */
(function (root) {
  'use strict';

  const DEFAULT_CHANNEL = 'elevance-bms-sim-2026';
  const DEFAULT_BROKER = 'wss://broker.emqx.io:8084/mqtt';
  const MAX_HISTORY_POINTS = 120;
  const MAX_FEED_ITEMS = 25;
  const LIVE_TIMEOUT_MS = 15000;

  const FSM_NAMES = ['NORMAL', 'DEGRADED', 'FAILSAFE', 'SHUTDOWN'];

  function safeParseJson(str) {
    try {
      return JSON.parse(str);
    } catch (_) {
      return null;
    }
  }

  function formatDuration(sec) {
    const s = Math.max(0, Math.floor(Number(sec) || 0));
    const h = String(Math.floor(s / 3600)).padStart(2, '0');
    const m = String(Math.floor((s % 3600) / 60)).padStart(2, '0');
    const rem = String(s % 60).padStart(2, '0');
    return `${h}:${m}:${rem}`;
  }

  function formatAge(ms) {
    if (!Number.isFinite(ms) || ms < 0) return '--';
    if (ms < 2000) return 'just now';
    const sec = Math.floor(ms / 1000);
    if (sec < 60) return `${sec}s ago`;
    const min = Math.floor(sec / 60);
    if (min < 60) return `${min}m ago`;
    const hrs = Math.floor(min / 60);
    if (hrs < 48) return `${hrs}h ${min % 60}m ago`;
    return `${Math.floor(hrs / 24)}d ago`;
  }

  function fsmBadgeClass(stateName) {
    switch (String(stateName || '').toUpperCase()) {
      case 'DEGRADED': return 'badge-degraded';
      case 'FAILSAFE': return 'badge-failsafe';
      case 'SHUTDOWN': return 'badge-shutdown';
      default: return 'badge-normal';
    }
  }

  function riskTier(score) {
    if (score >= 80) return { label: 'CRITICAL', cls: 'badge-shutdown' };
    if (score >= 55) return { label: 'HIGH', cls: 'badge-failsafe' };
    if (score >= 25) return { label: 'MODERATE', cls: 'badge-degraded' };
    return { label: 'LOW', cls: 'badge-normal' };
  }

  function normalizePoint(p) {
    if (!p) return null;
    return {
      label: p.label || new Date(p.rxTime || Date.now()).toLocaleTimeString(),
      rxTime: p.rxTime || Date.now(),
      ts_ms: Number(p.ts_ms) || 0,
      pack_v: Number(p.pack_v) || 0,
      soc: Number(p.soc) || 0,
      imb_mv: Number(p.imb_mv) || 0,
      warn_mv: Number(p.warn_mv) || 45,
      crit_mv: Number(p.crit_mv) || 95,
      current_a: Number(p.current_a) || 0,
      risk: Number(p.risk) || 0,
      fsm: Number(p.fsm) || 0,
      is_queued: Boolean(p.is_queued)
    };
  }

  function mergeHistoryArrays(existing, compactArrays) {
    if (!Array.isArray(compactArrays)) return existing;
    const seenTs = new Set(existing.map((pt) => pt.ts_ms).filter((t) => t > 0));
    const additions = [];
    for (const row of compactArrays) {
      if (!Array.isArray(row) || row.length < 9) continue;
      const ts_ms = Number(row[0]) || 0;
      if (ts_ms > 0 && seenTs.has(ts_ms)) continue;
      seenTs.add(ts_ms);
      additions.push(normalizePoint({
        label: `${Math.floor(ts_ms / 1000)}s`,
        rxTime: Date.now(),
        ts_ms,
        pack_v: row[1],
        soc: row[2],
        imb_mv: row[3],
        warn_mv: row[4],
        crit_mv: row[5],
        current_a: row[6],
        risk: row[7],
        fsm: row[8],
        is_queued: false
      }));
    }
    additions.sort((a, b) => a.ts_ms - b.ts_ms);
    const merged = additions.concat(existing);
    return merged.slice(-MAX_HISTORY_POINTS);
  }

  function mergeFaultLogs(existing, incoming) {
    if (!Array.isArray(incoming)) return existing;
    const bySeq = new Map(existing.map((item) => [Number(item.seq), item]));
    const rebootDetected = incoming.some((item) => {
      const prev = bySeq.get(Number(item.seq));
      return prev && (Number(prev.ts) !== Number(item.ts) || prev.next !== item.next || prev.fid !== item.fid);
    });

    const base = rebootDetected ? [] : existing;
    const map = new Map();
    for (const item of base) {
      map.set(`${item.seq}_${item.ts}_${item.next}`, item);
    }
    for (const item of incoming) {
      map.set(`${item.seq}_${item.ts}_${item.next}`, item);
    }
    return Array.from(map.values())
      .sort((a, b) => (Number(b.seq) - Number(a.seq)) || (Number(b.ts) - Number(a.ts)))
      .slice(0, 64);
  }

  /* Pure store helper exposed for both browser UI and Node.js automated tests */
  function createDashboardState(channel) {
    return {
      channel: channel || DEFAULT_CHANNEL,
      brokerConnected: false,
      lastSnapshot: null,
      lastPacketRxMs: 0,
      lastPacketSource: 'NONE', // 'LIVE' | 'QUEUED' | 'RETAINED' | 'CACHE'
      history: [],
      faults: [],
      feed: []
    };
  }

  function applyIncomingMessage(state, topic, payloadStr, nowMs) {
    const data = safeParseJson(payloadStr);
    if (!data) return { updated: false };

    const tNow = nowMs || Date.now();

    if (topic.endsWith('/telemetry') || topic.endsWith('/state')) {
      const isRetainedState = topic.endsWith('/state') && state.lastPacketSource !== 'LIVE';
      const isQueued = Boolean(data.is_queued || data.mode === 'QUEUED');

      state.lastSnapshot = data;
      if (topic.endsWith('/telemetry')) {
        state.lastPacketRxMs = tNow;
        state.lastPacketSource = isQueued ? 'QUEUED' : 'LIVE';
      } else if (isRetainedState && !state.lastPacketRxMs) {
        state.lastPacketRxMs = tNow;
        state.lastPacketSource = 'RETAINED';
      }

      const pt = normalizePoint({
        label: new Date(tNow).toLocaleTimeString([], { hour12: false }),
        rxTime: tNow,
        ts_ms: data.ts_ms,
        pack_v: data.pack_v,
        soc: data.soc,
        imb_mv: data.imbalance_mv,
        warn_mv: data.adapt_warn_mv,
        crit_mv: data.adapt_crit_mv,
        current_a: data.current_a,
        risk: data.risk_score,
        fsm: data.fsm_state,
        is_queued: isQueued
      });

      const lastPt = state.history[state.history.length - 1];
      if (!lastPt || lastPt.ts_ms !== pt.ts_ms || Math.abs(lastPt.imb_mv - pt.imb_mv) > 0.1) {
        state.history.push(pt);
        if (state.history.length > MAX_HISTORY_POINTS) {
          state.history.shift();
        }
      }

      if (topic.endsWith('/telemetry') || state.feed.length === 0) {
        const modeTag = topic.endsWith('/state') ? 'RETAINED' : (isQueued ? 'QUEUED' : 'LIVE');
        state.feed.unshift({
          rxTime: tNow,
          seq: data.seq,
          mode: modeTag,
          q_age_ms: data.q_age_ms || 0,
          fsm_str: data.fsm_str || FSM_NAMES[data.fsm_state] || 'NORMAL',
          fault_str: data.fault_str || 'NONE',
          imb_mv: Number(data.imbalance_mv || 0).toFixed(0),
          q_depth: data.queue_depth || 0
        });
        if (state.feed.length > MAX_FEED_ITEMS) {
          state.feed.pop();
        }
      }
      return { updated: true, kind: 'telemetry' };
    }

    if (topic.endsWith('/history') && Array.isArray(data.points)) {
      state.history = mergeHistoryArrays(state.history, data.points);
      return { updated: true, kind: 'history' };
    }

    if (topic.endsWith('/faults') && Array.isArray(data.items)) {
      state.faults = mergeFaultLogs(state.faults, data.items);
      return { updated: true, kind: 'faults' };
    }

    return { updated: false };
  }

  /* Export pure logic for automated unit testing in Node.js */
  if (typeof module !== 'undefined' && module.exports) {
    module.exports = {
      DEFAULT_CHANNEL,
      createDashboardState,
      applyIncomingMessage,
      mergeHistoryArrays,
      mergeFaultLogs,
      riskTier,
      formatDuration
    };
  }

  /* Browser Runtime Initialization */
  if (typeof window === 'undefined' || typeof document === 'undefined') {
    return;
  }

  const els = {
    channelInput: document.getElementById('channelInput'),
    brokerSelect: document.getElementById('brokerSelect'),
    connectBtn: document.getElementById('connectBtn'),
    blynkModalBtn: document.getElementById('blynkModalBtn'),
    closeModalBtn: document.getElementById('closeModalBtn'),
    blynkModal: document.getElementById('blynkModal'),
    clearHistoryBtn: document.getElementById('clearHistoryBtn'),
    exportCsvBtn: document.getElementById('exportCsvBtn'),

    liveBadge: document.getElementById('liveBadge'),
    liveBadgeText: document.getElementById('liveBadgeText'),
    dataAgeChip: document.getElementById('dataAgeChip'),
    dataModeChip: document.getElementById('dataModeChip'),
    cellCountChip: document.getElementById('cellCountChip'),
    lcdEffChip: document.getElementById('lcdEffChip'),

    fsmCard: document.getElementById('fsmCard'),
    fsmBadge: document.getElementById('fsmBadge'),
    fsmStateText: document.getElementById('fsmStateText'),
    faultIdText: document.getElementById('faultIdText'),
    faultSrcText: document.getElementById('faultSrcText'),
    recStageText: document.getElementById('recStageText'),
    relayStateText: document.getElementById('relayStateText'),

    healthPctText: document.getElementById('healthPctText'),
    packVoltText: document.getElementById('packVoltText'),
    packSocText: document.getElementById('packSocText'),
    healthBar: document.getElementById('healthBar'),

    riskScoreText: document.getElementById('riskScoreText'),
    riskTierBadge: document.getElementById('riskTierBadge'),
    riskBar: document.getElementById('riskBar'),

    uptimeText: document.getElementById('uptimeText'),
    faultCountText: document.getElementById('faultCountText'),
    loadCurrentText: document.getElementById('loadCurrentText'),
    noiseCountText: document.getElementById('noiseCountText'),
    loadStepText: document.getElementById('loadStepText'),

    adviceBanner: document.getElementById('adviceBanner'),
    adviceIcon: document.getElementById('adviceIcon'),
    adviceText: document.getElementById('adviceText'),

    weakCellText: document.getElementById('weakCellText'),
    strongCellText: document.getElementById('strongCellText'),
    imbMvText: document.getElementById('imbMvText'),
    imbTrendText: document.getElementById('imbTrendText'),
    adaptWarnText: document.getElementById('adaptWarnText'),
    adaptCritText: document.getElementById('adaptCritText'),
    cRateText: document.getElementById('cRateText'),
    cellGrid: document.getElementById('cellGrid'),

    wifiQualityBadge: document.getElementById('wifiQualityBadge'),
    rssiText: document.getElementById('rssiText'),
    rssiBar: document.getElementById('rssiBar'),
    queueDepthText: document.getElementById('queueDepthText'),
    queueBar: document.getElementById('queueBar'),
    sentTotalText: document.getElementById('sentTotalText'),
    replayedTotalText: document.getElementById('replayedTotalText'),
    droppedTotalText: document.getElementById('droppedTotalText'),
    eventFeed: document.getElementById('eventFeed'),

    ramBytesText: document.getElementById('ramBytesText'),
    topicText: document.getElementById('topicText'),
    faultTableBody: document.getElementById('faultTableBody')
  };

  function getInitialChannel() {
    const params = new URLSearchParams(window.location.search);
    const fromQuery = params.get('ch');
    if (fromQuery && fromQuery.trim()) return fromQuery.trim();
    return localStorage.getItem('bms_active_channel') || DEFAULT_CHANNEL;
  }

  let appState = createDashboardState(getInitialChannel());
  els.channelInput.value = appState.channel;
  els.brokerSelect.value = localStorage.getItem('bms_active_broker') || DEFAULT_BROKER;

  function storageKey(ch) {
    return `bms_dash_cache_${ch}`;
  }

  function loadLocalCache() {
    const raw = localStorage.getItem(storageKey(appState.channel));
    const parsed = raw ? safeParseJson(raw) : null;
    if (!parsed) return;
    appState.lastSnapshot = parsed.lastSnapshot || null;
    appState.lastPacketRxMs = parsed.savedAt || 0;
    appState.lastPacketSource = parsed.lastSnapshot ? 'CACHE' : 'NONE';
    appState.history = Array.isArray(parsed.history) ? parsed.history.slice(-MAX_HISTORY_POINTS) : [];
    appState.faults = Array.isArray(parsed.faults) ? parsed.faults : [];
    appState.feed = Array.isArray(parsed.feed) ? parsed.feed : [];
  }

  function saveLocalCache() {
    try {
      localStorage.setItem(storageKey(appState.channel), JSON.stringify({
        savedAt: appState.lastPacketRxMs || Date.now(),
        lastSnapshot: appState.lastSnapshot,
        history: appState.history,
        faults: appState.faults,
        feed: appState.feed
      }));
    } catch (_) {
      /* Ignore storage quota limits */
    }
  }

  /* Chart.js Initialization */
  const chartBaseOpts = {
    responsive: true,
    maintainAspectRatio: false,
    animation: false,
    plugins: {
      legend: { labels: { color: '#cbd5e1', boxWidth: 11, font: { size: 11 } } }
    },
    scales: {
      x: { ticks: { color: '#64748b', maxTicksLimit: 6, font: { size: 10 } }, grid: { color: 'rgba(148,163,184,0.08)' } },
      y: { ticks: { color: '#94a3b8', font: { size: 10 } }, grid: { color: 'rgba(148,163,184,0.08)' } }
    }
  };

  const imbChart = new Chart(document.getElementById('imbalanceChart'), {
    type: 'line',
    data: {
      labels: [],
      datasets: [
        { label: 'Imbalance (mV)', data: [], borderColor: '#38bdf8', backgroundColor: 'rgba(56,189,248,0.12)', fill: true, tension: 0.25, pointRadius: 2 },
        { label: 'Adaptive Warn', data: [], borderColor: '#f59e0b', borderDash: [5, 4], pointRadius: 0, tension: 0.15 },
        { label: 'Adaptive Crit', data: [], borderColor: '#ef4444', borderDash: [3, 3], pointRadius: 0, tension: 0.15 }
      ]
    },
    options: chartBaseOpts
  });

  const socChart = new Chart(document.getElementById('socCurrentChart'), {
    type: 'line',
    data: {
      labels: [],
      datasets: [
        { label: 'Pack SoC (%)', data: [], borderColor: '#10b981', tension: 0.25, pointRadius: 2, yAxisID: 'y' },
        { label: 'Load Current (A)', data: [], borderColor: '#a78bfa', tension: 0.25, pointRadius: 2, yAxisID: 'y1' }
      ]
    },
    options: {
      ...chartBaseOpts,
      scales: {
        x: chartBaseOpts.scales.x,
        y: { ...chartBaseOpts.scales.y, min: 0, max: 105 },
        y1: { position: 'right', min: 0, max: 45, ticks: { color: '#a78bfa', font: { size: 10 } }, grid: { drawOnChartArea: false } }
      }
    }
  });

  const riskChart = new Chart(document.getElementById('riskVoltChart'), {
    type: 'line',
    data: {
      labels: [],
      datasets: [
        { label: 'Composite Risk (0-100)', data: [], borderColor: '#f97316', backgroundColor: 'rgba(249,115,22,0.12)', fill: true, tension: 0.25, pointRadius: 2, yAxisID: 'y' },
        { label: 'Pack Voltage (V)', data: [], borderColor: '#22d3ee', tension: 0.25, pointRadius: 2, yAxisID: 'y1' }
      ]
    },
    options: {
      ...chartBaseOpts,
      scales: {
        x: chartBaseOpts.scales.x,
        y: { ...chartBaseOpts.scales.y, min: 0, max: 100 },
        y1: { position: 'right', ticks: { color: '#22d3ee', font: { size: 10 } }, grid: { drawOnChartArea: false } }
      }
    }
  });

  function renderConnectionStrip() {
    const ageMs = appState.lastPacketRxMs ? (Date.now() - appState.lastPacketRxMs) : Infinity;
    const isFreshLive = (appState.lastPacketSource === 'LIVE' || appState.lastPacketSource === 'QUEUED') && ageMs <= LIVE_TIMEOUT_MS;

    els.liveBadge.className = 'status-pill';
    if (!appState.brokerConnected) {
      els.liveBadge.classList.add('offline');
      els.liveBadgeText.textContent = 'BROKER RECONNECTING...';
    } else if (isFreshLive && appState.lastPacketSource === 'QUEUED') {
      els.liveBadge.classList.add('queued');
      els.liveBadgeText.textContent = 'QUEUED REPLAY — DRAINING OFFLINE BUFFER';
    } else if (isFreshLive) {
      els.liveBadge.classList.add('live');
      els.liveBadgeText.textContent = 'LIVE — WOKWI ESP32 STREAMING';
    } else if (appState.lastSnapshot) {
      els.liveBadge.classList.add('retained');
      els.liveBadgeText.textContent = 'RETAINED / LAST KNOWN (WAITING FOR WOKWI)';
    } else {
      els.liveBadge.classList.add('retained');
      els.liveBadgeText.textContent = 'CONNECTED — WAITING FOR WOKWI DATA';
    }

    els.dataAgeChip.textContent = `Last Update: ${appState.lastPacketRxMs ? formatAge(ageMs) : '--'}`;
    els.dataModeChip.textContent = `Stream Mode: ${appState.lastPacketSource}`;
    els.topicText.textContent = `bms/${appState.channel}/telemetry`;
  }

  function renderDashboard() {
    renderConnectionStrip();

    const s = appState.lastSnapshot;
    if (s) {
      const fsmStr = String(s.fsm_str || FSM_NAMES[s.fsm_state] || 'NORMAL').toUpperCase();
      const badgeCls = fsmBadgeClass(fsmStr);

      els.fsmCard.className = `card exec-state state-${fsmStr.toLowerCase()}`;
      els.fsmBadge.className = `badge ${badgeCls}`;
      els.fsmBadge.textContent = fsmStr;
      els.fsmStateText.textContent = fsmStr;
      els.faultIdText.textContent = s.fault_str || 'NONE';
      els.faultSrcText.textContent = s.fault_src || 'NONE';
      els.recStageText.textContent = s.rec_stage || 'IDLE';
      els.relayStateText.textContent = `${s.relay_str || '--'} (FB ${s.relay_cmd === s.relay_fb ? 'MATCH' : 'MISMATCH'})`;

      const health = Number(s.health_pct ?? 100);
      els.healthPctText.textContent = `${health}%`;
      els.packVoltText.textContent = `${Number(s.pack_v || 0).toFixed(2)} V`;
      els.packSocText.textContent = `${Number(s.soc || 0).toFixed(1)}%`;
      els.healthBar.style.width = `${Math.max(0, Math.min(100, health))}%`;

      const risk = Number(s.risk_score || 0);
      const tier = riskTier(risk);
      els.riskScoreText.textContent = String(risk);
      els.riskTierBadge.className = `badge ${tier.cls}`;
      els.riskTierBadge.textContent = tier.label;
      els.riskBar.style.width = `${Math.max(0, Math.min(100, risk))}%`;

      els.uptimeText.textContent = formatDuration(s.uptime_s);
      els.faultCountText.textContent = String(s.fault_count || 0);
      els.loadCurrentText.textContent = `${Number(s.current_a || 0).toFixed(1)} A`;
      els.noiseCountText.textContent = String(s.noise_spikes || 0);
      els.loadStepText.textContent = String(s.load_steps || 0);

      els.adviceText.textContent = s.advice || 'No recommendation available.';
      els.adviceBanner.className = 'advice-banner';
      if (fsmStr === 'FAILSAFE' || fsmStr === 'SHUTDOWN') {
        els.adviceBanner.classList.add('sev-crit');
        els.adviceIcon.textContent = '!';
      } else if (fsmStr === 'DEGRADED') {
        els.adviceBanner.classList.add('sev-warn');
        els.adviceIcon.textContent = '!';
      } else {
        els.adviceIcon.textContent = 'i';
      }

      const numCells = Number(s.num_cells || (Array.isArray(s.cells) ? s.cells.length : 4));
      els.cellCountChip.textContent = `Architecture: ${numCells}S`;
      els.lcdEffChip.textContent = `LCD I2C Savings: ${s.lcd_save_pct ?? '--'}%`;
      els.ramBytesText.textContent = s.ram_bms_bytes ? `${s.ram_bms_bytes} B` : '-- B';

      els.weakCellText.textContent = `C${Number(s.weak_idx || 0) + 1} (${Number(s.weak_v || 0).toFixed(3)}V)`;
      els.strongCellText.textContent = `C${Number(s.strong_idx || 0) + 1} (${Number(s.strong_v || 0).toFixed(3)}V)`;
      els.imbMvText.textContent = `${Number(s.imbalance_mv || 0).toFixed(1)} mV`;
      els.imbTrendText.textContent = `${s.trend || 'STABLE'} (${Number(s.slope_mv_s || 0).toFixed(2)} mV/s)`;
      els.adaptWarnText.textContent = `${Number(s.adapt_warn_mv || 0).toFixed(1)} mV`;
      els.adaptCritText.textContent = `${Number(s.adapt_crit_mv || 0).toFixed(1)} mV`;
      els.cRateText.textContent = `${Number(s.c_rate || 0).toFixed(2)} C`;

      /* Render dynamic cell tiles (4..16 cells) */
      if (Array.isArray(s.cells)) {
        const avgV = Number(s.avg_v || 0);
        els.cellGrid.innerHTML = s.cells.map((v, idx) => {
          const val = Number(v);
          const soc = Array.isArray(s.cell_soc) ? Number(s.cell_soc[idx] || 0) : 0;
          const devMv = (val - avgV) * 1000;
          const isWeak = idx === Number(s.weak_idx);
          const isStrong = idx === Number(s.strong_idx);
          const isFault = val < 2.80 || val > 4.25 || val < 2.15 || val > 4.45;
          const cls = ['cell-tile', isWeak ? 'is-weak' : '', isStrong ? 'is-strong' : '', isFault ? 'is-fault' : ''].join(' ');
          const tag = isWeak ? '<span class="cell-tag tag-weak">WEAK</span>' :
                      (isStrong ? '<span class="cell-tag tag-strong">STRONG</span>' : '');
          return `
            <div class="${cls}">
              <div class="cell-head"><span>Cell ${idx + 1}</span>${tag}</div>
              <div class="cell-volt">${val.toFixed(3)}V</div>
              <div class="cell-meta">
                <span>SoC ${soc.toFixed(0)}%</span>
                <span>${devMv >= 0 ? '+' : ''}${devMv.toFixed(0)}mV</span>
              </div>
              <div class="progress-track"><div class="progress-fill green" style="width:${Math.max(0, Math.min(100, soc))}%"></div></div>
            </div>
          `;
        }).join('');
      }

      /* Wi-Fi & Queue Metrics */
      const rssi = Number(s.rssi ?? -120);
      const qQual = s.wifi_quality || 'OFFLINE';
      els.wifiQualityBadge.className = `badge ${s.wifi_ok ? 'badge-normal' : 'badge-failsafe'}`;
      els.wifiQualityBadge.textContent = qQual;
      els.rssiText.textContent = s.wifi_ok ? `${rssi} dBm` : 'OFFLINE (-120 dBm)';
      const rssiPct = s.wifi_ok ? Math.max(5, Math.min(100, ((rssi + 100) * 100) / 70)) : 0;
      els.rssiBar.style.width = `${rssiPct}%`;

      const qDepth = Number(s.queue_depth || 0);
      const qCap = Number(s.queue_cap || 32);
      els.queueDepthText.textContent = `${qDepth} / ${qCap}`;
      els.queueBar.style.width = `${Math.min(100, (qDepth * 100) / qCap)}%`;
      els.sentTotalText.textContent = String(s.sent_total || 0);
      els.replayedTotalText.textContent = String(s.replayed_total || 0);
      els.droppedTotalText.textContent = String(s.dropped_total || 0);
    }

    /* Update Stream Feed */
    if (appState.feed.length > 0) {
      els.eventFeed.innerHTML = appState.feed.map((ev) => {
        const badgeCls = ev.mode === 'QUEUED' ? 'badge-queued' :
                         (ev.mode === 'RETAINED' ? 'badge-retained' : 'badge-live');
        return `
        <div class="feed-item">
          <div>
            <span class="badge ${badgeCls}">${ev.mode}</span>
            <strong class="mono">#${ev.seq}</strong> ${ev.fsm_str} (${ev.fault_str})
          </div>
          <div class="mono" style="color:var(--muted);">dV:${ev.imb_mv}mV Q:${ev.q_depth}</div>
        </div>
      `;
      }).join('');
    } else {
      els.eventFeed.innerHTML = '<div class="feed-empty">No events received yet. Start Wokwi simulation or wait for retained snapshot.</div>';
    }

    /* Update Charts */
    const labels = appState.history.map((p) => p.label);
    imbChart.data.labels = labels;
    imbChart.data.datasets[0].data = appState.history.map((p) => p.imb_mv);
    imbChart.data.datasets[1].data = appState.history.map((p) => p.warn_mv);
    imbChart.data.datasets[2].data = appState.history.map((p) => p.crit_mv);
    imbChart.update('none');

    socChart.data.labels = labels;
    socChart.data.datasets[0].data = appState.history.map((p) => p.soc);
    socChart.data.datasets[1].data = appState.history.map((p) => p.current_a);
    socChart.update('none');

    riskChart.data.labels = labels;
    riskChart.data.datasets[0].data = appState.history.map((p) => p.risk);
    riskChart.data.datasets[1].data = appState.history.map((p) => p.pack_v);
    riskChart.update('none');

    /* Update Audit Log Table */
    if (appState.faults.length > 0) {
      els.faultTableBody.innerHTML = appState.faults.map((f) => `
        <tr>
          <td class="mono">#${f.seq}</td>
          <td class="mono">${(Number(f.ts) / 1000).toFixed(1)}s</td>
          <td><span class="badge ${fsmBadgeClass(f.prev)}">${f.prev}</span></td>
          <td><span class="badge ${fsmBadgeClass(f.next)}">${f.next}</span></td>
          <td class="mono">${f.fid}</td>
          <td><strong>${f.src}</strong></td>
          <td>${f.msg || ''}</td>
        </tr>
      `).join('');
    } else {
      els.faultTableBody.innerHTML = '<tr><td colspan="7" class="empty-row">Waiting for state transition log...</td></tr>';
    }
  }

  let mqttClient = null;

  function connectMqtt() {
    const channel = (els.channelInput.value || DEFAULT_CHANNEL).trim();
    const broker = els.brokerSelect.value || DEFAULT_BROKER;

    if (channel !== appState.channel) {
      appState = createDashboardState(channel);
      loadLocalCache();
    }
    localStorage.setItem('bms_active_channel', channel);
    localStorage.setItem('bms_active_broker', broker);

    if (mqttClient) {
      try { mqttClient.end(true); } catch (_) {}
    }

    appState.brokerConnected = false;
    renderDashboard();

    const clientId = `bms_web_${Math.random().toString(16).slice(2, 10)}`;
    mqttClient = window.mqtt.connect(broker, {
      clientId,
      clean: true,
      reconnectPeriod: 3500,
      connectTimeout: 8000
    });

    mqttClient.on('connect', () => {
      appState.brokerConnected = true;
      const base = `bms/${appState.channel}`;
      mqttClient.subscribe([
        `${base}/telemetry`,
        `${base}/state`,
        `${base}/history`,
        `${base}/faults`,
        `${base}/status`
      ]);
      renderConnectionStrip();
    });

    mqttClient.on('reconnect', () => {
      appState.brokerConnected = false;
      renderConnectionStrip();
    });

    mqttClient.on('close', () => {
      appState.brokerConnected = false;
      renderConnectionStrip();
    });

    mqttClient.on('message', (topic, message) => {
      const res = applyIncomingMessage(appState, topic, message.toString(), Date.now());
      if (res.updated) {
        saveLocalCache();
        renderDashboard();
      }
    });
  }

  /* UI Event Bindings */
  els.connectBtn.addEventListener('click', connectMqtt);

  els.blynkModalBtn.addEventListener('click', () => els.blynkModal.classList.remove('hidden'));
  els.closeModalBtn.addEventListener('click', () => els.blynkModal.classList.add('hidden'));
  els.blynkModal.addEventListener('click', (e) => {
    if (e.target === els.blynkModal) els.blynkModal.classList.add('hidden');
  });

  els.clearHistoryBtn.addEventListener('click', () => {
    localStorage.removeItem(storageKey(appState.channel));
    appState.history = [];
    appState.faults = [];
    appState.feed = [];
    renderDashboard();
  });

  els.exportCsvBtn.addEventListener('click', () => {
    const header = 'seq,device_ts_ms,prev_state,new_state,fault_id,isolated_source,detail\n';
    const rows = appState.faults.map((f) =>
      `${f.seq},${f.ts},${f.prev},${f.next},${f.fid},${f.src},"${String(f.msg || '').replace(/"/g, '""')}"`
    ).join('\n');
    const blob = new Blob([header + rows], { type: 'text/csv;charset=utf-8;' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `bms-fault-audit-${appState.channel}.csv`;
    a.click();
    URL.revokeObjectURL(url);
  });

  document.querySelectorAll('[data-cmd]').forEach((btn) => {
    btn.addEventListener('click', () => {
      if (!mqttClient || !appState.brokerConnected) return;
      const payload = btn.getAttribute('data-cmd');
      mqttClient.publish(`bms/${appState.channel}/cmd`, payload);
    });
  });

  /* Refresh connection age indicator every second */
  setInterval(renderConnectionStrip, 1000);

  loadLocalCache();
  renderDashboard();
  connectMqtt();
})(typeof globalThis !== 'undefined' ? globalThis : window);
