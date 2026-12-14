const assert = require('assert');
const dash = require('../assets/app.js');

function testLiveAndQueuedFlow() {
  const st = dash.createDashboardState('elevance-bms-sim-2026');
  const livePayload = JSON.stringify({
    dev: 'elevance-bms-4s-01',
    seq: 10,
    ts_ms: 12000,
    uptime_s: 12,
    mode: 'LIVE',
    is_queued: false,
    num_cells: 4,
    cells: [3.76, 3.79, 3.81, 3.77],
    cell_soc: [62, 66, 70, 64],
    weak_idx: 0,
    weak_v: 3.76,
    strong_idx: 2,
    strong_v: 3.81,
    pack_v: 15.13,
    avg_v: 3.782,
    soc: 64.5,
    current_a: 6.0,
    c_rate: 0.6,
    imbalance_mv: 50.0,
    adapt_warn_mv: 55.8,
    adapt_crit_mv: 112.3,
    fsm_state: 0,
    fsm_str: 'NORMAL',
    fault_id: 0,
    fault_str: 'NONE',
    fault_src: 'NONE',
    fault_count: 0,
    risk_score: 10,
    health_pct: 90,
    queue_depth: 0,
    queue_cap: 32
  });

  const res1 = dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/telemetry', livePayload, 100000);
  assert.strictEqual(res1.updated, true);
  assert.strictEqual(st.lastPacketSource, 'LIVE');
  assert.strictEqual(st.history.length, 1);
  assert.strictEqual(st.feed.length, 1);
  assert.strictEqual(st.feed[0].mode, 'LIVE');

  const queuedPayload = JSON.stringify({
    seq: 11,
    ts_ms: 15000,
    mode: 'QUEUED',
    is_queued: true,
    q_age_ms: 9500,
    pack_v: 14.95,
    soc: 61.0,
    imbalance_mv: 118.0,
    adapt_warn_mv: 55.8,
    adapt_crit_mv: 112.3,
    current_a: 12.0,
    risk_score: 48,
    fsm_state: 2,
    fsm_str: 'FAILSAFE',
    fault_str: 'CELL_IMB_CRIT',
    queue_depth: 3
  });

  const res2 = dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/telemetry', queuedPayload, 105000);
  assert.strictEqual(res2.updated, true);
  assert.strictEqual(st.lastPacketSource, 'QUEUED');
  assert.strictEqual(st.feed[0].mode, 'QUEUED');
  assert.strictEqual(st.history.length, 2);
}

function testRetainedHistoryChronologicalMerge() {
  const st = dash.createDashboardState('elevance-bms-sim-2026');
  // Retained /state arrives BEFORE retained /history
  dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/state', JSON.stringify({
    ts_ms: 50000,
    pack_v: 15.05,
    soc: 63.0,
    imbalance_mv: 40.0,
    adapt_warn_mv: 45.0,
    adapt_crit_mv: 95.0,
    current_a: 5.0,
    risk_score: 8,
    fsm_state: 0
  }), 200000);

  assert.strictEqual(st.lastPacketSource, 'RETAINED');
  assert.strictEqual(st.history.length, 1);
  assert.strictEqual(st.feed.length, 1);
  assert.strictEqual(st.feed[0].mode, 'RETAINED');

  dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/history', JSON.stringify({
    points: [
      [30000, 15.10, 64.0, 35.0, 45.0, 95.0, 4.5, 6, 0],
      [10000, 15.20, 66.0, 28.0, 45.0, 95.0, 4.0, 4, 0],
      [50000, 15.05, 63.0, 40.0, 45.0, 95.0, 5.0, 8, 0]
    ]
  }), 200050);

  assert.strictEqual(st.history.length, 3);
  assert.deepStrictEqual(st.history.map((p) => p.ts_ms), [10000, 30000, 50000]);
}

function testFaultDeduplicationAnd16CellScaling() {
  const st = dash.createDashboardState('elevance-bms-sim-2026');
  dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/faults', JSON.stringify({
    items: [
      { seq: 1, ts: 0, prev: 'NORMAL', next: 'NORMAL', fid: 'NONE', src: 'NONE', msg: 'SYSTEM_BOOT_INIT' },
      { seq: 2, ts: 4200, prev: 'NORMAL', next: 'FAILSAFE', fid: 'ADC_FROZEN', src: 'ADC', msg: 'NORMAL->FAILSAFE (Crit)' }
    ]
  }), 300000);
  dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/faults', JSON.stringify({
    items: [
      { seq: 2, ts: 4200, prev: 'NORMAL', next: 'FAILSAFE', fid: 'ADC_FROZEN', src: 'ADC', msg: 'NORMAL->FAILSAFE (Crit)' },
      { seq: 3, ts: 8200, prev: 'FAILSAFE', next: 'DEGRADED', fid: 'ADC_FROZEN', src: 'ADC', msg: 'VERIFY_OK->DEGRADED_HOLD' }
    ]
  }), 301000);

  assert.strictEqual(st.faults.length, 3);
  assert.strictEqual(st.faults[0].seq, 3);
  assert.strictEqual(st.faults[2].seq, 1);

  // Reboot simulation: seq #2 arrives with a new timestamp/fault -> replaces old run cleanly
  dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/faults', JSON.stringify({
    items: [
      { seq: 1, ts: 1200, prev: 'NORMAL', next: 'NORMAL', fid: 'NONE', src: 'NONE', msg: 'SYSTEM_BOOT_INIT' },
      { seq: 2, ts: 3000, prev: 'NORMAL', next: 'DEGRADED', fid: 'COMM_OFFLINE', src: 'COMM', msg: 'NORMAL->DEGRADED (Warn)' }
    ]
  }), 301500);
  assert.strictEqual(st.faults.length, 2);
  assert.strictEqual(st.faults[0].ts, 3000);

  const cells16 = Array.from({ length: 16 }, (_, i) => 3.7 + i * 0.005);
  dash.applyIncomingMessage(st, 'bms/elevance-bms-sim-2026/telemetry', JSON.stringify({
    seq: 99,
    ts_ms: 90000,
    mode: 'LIVE',
    num_cells: 16,
    cells: cells16,
    cell_soc: cells16.map(() => 65),
    pack_v: 59.8,
    imbalance_mv: 75
  }), 302000);
  assert.strictEqual(st.lastSnapshot.num_cells, 16);
  assert.strictEqual(st.lastSnapshot.cells.length, 16);

  assert.strictEqual(dash.riskTier(12).label, 'LOW');
  assert.strictEqual(dash.riskTier(35).label, 'MODERATE');
  assert.strictEqual(dash.riskTier(65).label, 'HIGH');
  assert.strictEqual(dash.riskTier(88).label, 'CRITICAL');
  assert.strictEqual(dash.formatDuration(3661), '01:01:01');
}

testLiveAndQueuedFlow();
testRetainedHistoryChronologicalMerge();
testFaultDeduplicationAnd16CellScaling();
console.log('ALL DASHBOARD UNIT & INTEGRATION TESTS PASSED (3/3 suites)!');

