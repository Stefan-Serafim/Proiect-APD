// data/www/diagnostics.js
import { downloadCsv, makeCsv } from "./csv.js";

const STORAGE_KEY = "apd_last_diagnostics_v1";

export class DiagnosticsRunner {
  constructor(client, ui) {
    this.client = client;
    this.ui = ui;
    try {
      const saved = JSON.parse(localStorage.getItem(STORAGE_KEY) || "[]");
      this.records = Array.isArray(saved) ? saved : [];
    } catch {
      this.records = [];
    }
    this.running = false;
    this.abortRequested = false;
    this.lastScenario = this.records.at(-1)?.scenario ?? "default";
  }

  saveResults() {
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(this.records));
    } catch {
      // The current results remain exportable if browser storage is unavailable.
    }
  }

  stop() {
    if (this.running) {
      this.abortRequested = true;
    }
  }

  reset() {
    if (this.running) return;
    this.records = [];
    this.saveResults();
    this.ui?.renderDiagnostics?.(this.getSummary(), this.records);
  }

  async runBurst({
    count = 20,
    intervalMs = 120,
    timeoutMs = 2500,
    scenario = "default",
    append = false,
  } = {}) {
    if (this.running) return this.getSummary();
    this.running = true;
    this.abortRequested = false;
    try {
      this.lastScenario = String(scenario || "default").trim() || "default";

      if (!append) {
        this.records = [];
        this.saveResults();
      }

      const startSeq = this.records.length;
      this.ui?.renderDiagnostics?.(this.getSummary(), this.records);

      for (let i = 1; i <= count; i++) {
        if (this.abortRequested) break;

        const seq = startSeq + i;
        const probeText = `[DIAG #${seq} (${this.lastScenario})]`;
        const res = this.client.sendMessage(probeText);

        if (!res.ok) {
          this.records.push({
            seq,
            scenario: this.lastScenario,
            id: "",
            status: "failed",
            retries: 0,
            rttMs: null,
            rssi: null,
            error: res.error || "Send failed",
            timestamp: new Date().toISOString(),
          });
        } else {
          const outcome = await this.waitForAck(res.id, timeoutMs);
          const delivered = outcome?.status === "delivered";

          this.records.push({
            seq,
            scenario: this.lastScenario,
            id: res.id,
            status: delivered ? "delivered" : "failed",
            retries: outcome?.extra?.retries ?? 0,
            rttMs: delivered && Number.isFinite(outcome?.extra?.rttMs) ? outcome.extra.rttMs : null,
            rssi: outcome?.extra?.rssi ?? (this.client.useMock ? -58 : null),
            error: delivered ? "" : (outcome?.extra?.error || "Timeout / No ACK"),
            timestamp: new Date().toISOString(),
          });
        }

        this.saveResults();
        this.ui?.renderDiagnostics?.(this.getSummary(), this.records);

        if (i < count && intervalMs > 0 && !this.abortRequested) {
          await new Promise((r) => setTimeout(r, intervalMs));
        }
      }
    } finally {
      this.running = false;
      this.abortRequested = false;
      this.ui?.renderDiagnostics?.(this.getSummary(), this.records);
    }
    return this.getSummary();
  }

  waitForAck(msgId, timeoutMs) {
    return new Promise((resolve) => {
      const timer = setTimeout(() => {
        unsub();
        resolve({ id: msgId, status: "failed", extra: {} });
      }, timeoutMs);

      const unsub = this.client.onEvent((ev) => {
        if (ev.type === "ack" && ev.id === msgId &&
            (ev.status === "delivered" || ev.status === "failed")) {
          clearTimeout(timer);
          unsub();
          resolve(ev);
        }
      });
    });
  }

  percentile(sortedValues, p) {
    if (!sortedValues.length) return 0;
    const idx = Math.ceil((p / 100) * sortedValues.length) - 1;
    return Number(sortedValues[Math.max(0, Math.min(sortedValues.length - 1, idx))].toFixed(2));
  }

  getSummary() {
    const sent = this.records.length;
    const deliveredRows = this.records.filter((r) => r.status === "delivered");
    const delivered = deliveredRows.length;
    const firstTryDelivered = deliveredRows.filter((r) => (r.retries ?? 0) === 0).length;
    const retriedCount = this.records.filter((r) => (r.retries ?? 0) > 0).length;
    const failed = sent - delivered;
    const sendErrors = this.records.filter((r) => r.status === "failed" && r.error && r.error !== "Timeout / No ACK").length;
    const sentToNode = sent - sendErrors;
    const packetLossPct = sentToNode > 0 ? Number((((failed - sendErrors) / sentToNode) * 100).toFixed(2)) : null;

    const rtts = deliveredRows.map((r) => r.rttMs).filter(Number.isFinite).sort((a, b) => a - b);
    const minRttMs = rtts.length > 0 ? Number(rtts[0].toFixed(2)) : 0;
    const maxRttMs = rtts.length > 0 ? Number(rtts[rtts.length - 1].toFixed(2)) : 0;
    const avgRttMs =
      rtts.length > 0
        ? Number((rtts.reduce((acc, v) => acc + v, 0) / rtts.length).toFixed(2))
        : 0;
    const medianRttMs = this.percentile(rtts, 50);
    const p95RttMs = this.percentile(rtts, 95);

    const stdDevRttMs =
      rtts.length > 1
        ? Number(
            Math.sqrt(
              rtts.reduce((acc, v) => acc + Math.pow(v - avgRttMs, 2), 0) / rtts.length
            ).toFixed(2)
          )
        : 0;

    const rssiValues = this.records
      .map((r) => r.rssi)
      .filter((v) => typeof v === "number" && !Number.isNaN(v));
    const avgRssi =
      rssiValues.length > 0
        ? Number((rssiValues.reduce((acc, v) => acc + v, 0) / rssiValues.length).toFixed(2))
        : null;

    return {
      scenario: this.lastScenario,
      running: this.running,
      sent,
      delivered,
      firstTryDelivered,
      retriedCount,
      failed,
      sendErrors,
      rttCount: rtts.length,
      packetLossPct,
      minRttMs,
      maxRttMs,
      avgRttMs,
      stdDevRttMs,
      medianRttMs,
      p95RttMs,
      avgRssi,
    };
  }

  resultsCsv() {
    if (this.records.length === 0) return "";

    const headers = [
      "seq",
      "scenario",
      "id",
      "status",
      "retries",
      "rtt_ms",
      "rssi",
      "error",
      "timestamp",
    ];
    return makeCsv(headers, this.records.map((r) => [
          r.seq,
          r.scenario ?? this.lastScenario,
          r.id,
          r.status,
          r.retries ?? 0,
          r.rttMs ?? "",
          r.rssi ?? "",
          r.error ?? "",
          r.timestamp,
    ]));
  }

  exportSummaryCsv(filename = "apd_diag_summary.csv") {
    const s = this.getSummary();
    const headers = [
      "scenario",
      "sent",
      "delivered",
      "first_try_delivered",
      "retried",
      "failed",
      "packet_loss_pct",
      "min_rtt_ms",
      "max_rtt_ms",
      "avg_rtt_ms",
      "stddev_rtt_ms",
      "median_rtt_ms",
      "p95_rtt_ms",
      "avg_rssi",
    ];
    const row = [
      s.scenario,
      s.sent,
      s.delivered,
      s.firstTryDelivered,
      s.retriedCount,
      s.failed,
      s.packetLossPct,
      s.minRttMs,
      s.maxRttMs,
      s.avgRttMs,
      s.stdDevRttMs,
      s.medianRttMs,
      s.p95RttMs,
      s.avgRssi ?? "",
    ];

    downloadCsv(makeCsv(headers, [row]), filename);
  }
}
