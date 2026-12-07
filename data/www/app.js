// data/www/app.js
import { ChatClient } from "./client.js";
import { DiagnosticsRunner } from "./diagnostics.js";

const ui = window.ChatUI;
if (ui) {
  const localKeyByClientId = new Map();
  let pendingLocalKey = null;
  let burstTotal = 20;

  const uiAdapter = {
    renderMessages(list) {
      if (!Array.isArray(list)) return;
      for (const msg of list) {
        uiAdapter.upsertMessage(msg);
      }
    },
    upsertMessage(msg) {
      if (!msg || !msg.id) return;
      const localId = localKeyByClientId.get(msg.id) ?? pendingLocalKey;
      if (localId && !localKeyByClientId.has(msg.id)) {
        localKeyByClientId.set(msg.id, localId);
      }
      const payload = {
        id: msg.id,
        text: msg.text,
        outgoing: msg.is_outgoing === true || msg.outgoing === true || msg.sender === "self",
        status: msg.status,
        timestamp: msg.timestamp_ms ?? msg.timestamp,
      };
      if (localId) {
        payload.localId = localId;
      }
      ui.addMessage(payload);
    },
    setConnectionState({ wsConnected, peerOnline, peerName }) {
      ui.setPeerStatus(Boolean(wsConnected && peerOnline), wsConnected ? (peerName || "") : "");
    },
    renderDiagnostics(summary) {
      if (!summary) return;
      ui.setDiagnostics({
        running: summary.running,
        completed: summary.sent,
        total: burstTotal,
        avg_rtt_ms: summary.avgRttMs,
        min_rtt_ms: summary.minRttMs,
        max_rtt_ms: summary.maxRttMs,
        loss_pct: summary.packetLossPct,
        lost: summary.failed,
      });
    },
  };

  const client = new ChatClient(uiAdapter, {
    useMock: false,
    enableRestFallback: true,
    maxPayloadBytes: ui.maxMessageBytes,
  });

  const diagnostics = new DiagnosticsRunner(client, uiAdapter);

  client.onEvent((ev) => {
    if (ev.type === "node_info") {
      const ip = ev.ip || window.location.hostname || "";
      ui.setNodeName(`${ev.name} (id ${ev.id}) · ${ip}`);
      document.title = `${ev.name} (${ip}) — ESP32 Messenger`;
    }
  });

  ui.onSendMessage = (text, meta) => {
    pendingLocalKey = meta?.id ?? null;
    try {
      const res = client.sendMessage(text);
      if (res?.id && pendingLocalKey) {
        localKeyByClientId.set(res.id, pendingLocalKey);
      }
      return {
        ok: Boolean(res?.ok),
        msg_id: res?.id,
        error: res?.error,
      };
    } finally {
      pendingLocalKey = null;
    }
  };

  ui.onDiagnosticsAction = (action) => {
    if (action === "export") {
      diagnostics.exportCsv();
      return;
    }
    if (action !== "burst" || diagnostics.running) return;
    const statusEl = document.getElementById("diagnostic-message");
    if (statusEl) {
      statusEl.textContent = "Rulez testul burst...";
    }
    diagnostics.runBurst({ count: burstTotal }).then((summary) => {
      if (statusEl) {
        statusEl.textContent = `Finalizat: ${summary.delivered}/${summary.sent} livrate, RTT mediu ${summary.avgRttMs} ms.`;
      }
    });
  };

  client.init();
}
