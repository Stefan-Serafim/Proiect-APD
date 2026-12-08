// data/www/app.js
import { ChatClient, messageTime } from "./client.js";
import { downloadCsv, makeCsv } from "./csv.js";
import { DiagnosticsRunner } from "./diagnostics.js";

const ui = window.ChatUI;
if (ui) {
  const burstTotal = 20;
  const statusEl = document.getElementById("diagnostic-message");

  function toUiMessage(msg) {
    return {
      id: msg.id,
      localId: msg.localId,
      text: msg.text,
      outgoing: msg.is_outgoing === true || msg.outgoing === true || msg.sender === "self",
      status: msg.status,
      timestamp: messageTime(msg).wall,
    };
  }

  function exportRows(csv, filename) {
    if (!csv) {
      statusEl.textContent = "Nu există date de exportat.";
      document.getElementById("csv-preview-text").value = "";
      document.getElementById("csv-preview").hidden = true;
      return;
    }
    document.getElementById("csv-preview-text").value = csv;
    document.getElementById("csv-preview").hidden = false;
    statusEl.textContent = "CSV pregătit. Dacă descărcarea nu reușește, poți copia conținutul de mai jos.";
    downloadCsv(csv, filename);
  }

  const uiAdapter = {
    renderMessages(list) {
      if (!Array.isArray(list)) return;
      ui.renderMessages(list.filter((msg) => msg?.id).map(toUiMessage));
    },
    upsertMessage(msg) {
      if (!msg || !msg.id) return;
      ui.upsertMessage(toUiMessage(msg));
    },
    setConnectionState(state) {
      ui.setConnectionState(state);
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
        lost: summary.failed - summary.sendErrors,
        sendErrors: summary.sendErrors,
        rttCount: summary.rttCount,
      });
    },
  };

  const client = new ChatClient(uiAdapter, {
    useMock: false,
    enableRestFallback: true,
    maxPayloadBytes: ui.maxMessageBytes,
  });

  const diagnostics = new DiagnosticsRunner(client, uiAdapter);
  uiAdapter.renderDiagnostics(diagnostics.getSummary());

  client.onEvent((ev) => {
    if (ev.type === "node_info") {
      const ip = ev.ip || window.location.hostname || "";
      ui.setNodeName(`${ev.name} (id ${ev.id}) · ${ip}`);
      document.title = `${ev.name} (${ip}) — ESP32 Messenger`;
    }
  });

  ui.onSendMessage = (text, meta) => {
    const res = client.sendMessage(text, { localId: meta?.id });
    return { ok: res.ok, msg_id: res.id, error: res.error };
  };

  ui.onDiagnosticsAction = (action) => {
    if (action === "export") {
      exportRows(diagnostics.resultsCsv(), "apd_diag_results.csv");
      return;
    }
    if (action === "export_conversation") {
      const rows = client.messages.map((msg) => {
        const { wall, uptime } = messageTime(msg);
        const outgoing = toUiMessage(msg).outgoing;
        return [
          wall == null ? "" : new Date(wall).toISOString(),
          uptime,
          outgoing ? "trimis" : "primit",
          msg.sender_name || msg.sender,
          msg.text,
          msg.status,
          msg.msg_id ?? msg.id,
        ];
      });
      const csv = rows.length > 0
        ? makeCsv(["ora_browser_utc", "timp_placa_ms", "directie", "expeditor", "mesaj", "stare", "id"], rows)
        : "";
      exportRows(csv, "apd_conversatie.csv");
      return;
    }
    if (action !== "burst" || diagnostics.running) return;
    statusEl.textContent = "Rulez testul burst...";
    return diagnostics.runBurst({ count: burstTotal }).then((summary) => {
      const rtt = summary.rttCount ? ` · RTT mediu ${summary.avgRttMs} ms` : "";
      const rejected = summary.sendErrors ? ` · ${summary.sendErrors} respinse la trimitere` : "";
      statusEl.textContent = `Finalizat: ${summary.delivered}/${summary.sent} livrate${rtt}${rejected}.`;
    });
  };

  client.init();
}
