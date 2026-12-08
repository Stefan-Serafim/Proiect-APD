// data/www/client.js
const STORAGE_KEY = "apd_offline_chat_history_v1";
export const MAX_PAYLOAD_BYTES = 220;

const encoder = new TextEncoder();
const EPOCH_MS_MIN = 1_000_000_000_000;

export function messageTime(message) {
  const wall = message.browserTimestamp ?? message.timestamp;
  const uptime = message.timestamp_ms ?? message.timestamp;
  return {
    wall: Number.isFinite(wall) && wall >= EPOCH_MS_MIN && wall <= 8.64e15 ? wall : null,
    uptime: Number.isFinite(uptime) && uptime >= 0 && uptime < EPOCH_MS_MIN ? uptime : null,
  };
}

function isFinal(status) {
  return status === "delivered" || status === "failed";
}

export class ChatClient {
  constructor(ui, options = {}) {
    this.ui = ui;
    const host = window.location.host || "192.168.4.1";
    const secure = window.location.protocol === "https:";
    this.wsUrl = options.wsUrl || `${secure ? "wss" : "ws"}://${host}/ws`;
    this.apiBaseUrl = options.apiBaseUrl || `${secure ? "https" : "http"}://${host}`;
    this.useMock = options.useMock ?? false;
    this.enableRestFallback = options.enableRestFallback ?? false;
    this.maxPayloadBytes = MAX_PAYLOAD_BYTES;

    this.ws = null;
    this.reconnectTimer = null;
    this.reconnectAttempt = 0;
    this.peerOnline = false;
    this.peerName = "";
    this.wsConnected = false;
    this.messages = this.mergeMessages(this.loadHistory());
    this.historyRevision = 0;
    this.listeners = new Set();
  }

  getByteLength(text = "") {
    return encoder.encode(String(text)).length;
  }

  getConnectionSummary() {
    return {
      mode: this.useMock ? "mock" : "websocket",
      wsUrl: this.wsUrl,
      enableRestFallback: this.enableRestFallback,
      wsConnected: this.wsConnected,
      peerOnline: this.peerOnline,
      reconnectAttempt: this.reconnectAttempt,
      messageCount: this.messages.length,
      maxPayloadBytes: this.maxPayloadBytes,
    };
  }

  getUiConnectionState() {
    return {
      wsConnected: this.wsConnected,
      peerOnline: this.peerOnline,
      peerName: this.peerName,
      mode: this.useMock ? "mock" : "websocket",
    };
  }

  onEvent(cb) {
    this.listeners.add(cb);
    return () => this.listeners.delete(cb);
  }

  emit(event) {
    this.listeners.forEach((cb) => cb(event));
  }

  mergeMessages(list) {
    const byId = new Map();
    const outgoingIds = new Map();
    for (const item of list) {
      if (!item || !item.id) continue;
      const outgoing = item.is_outgoing === true || item.sender === "self";
      const existingId = outgoing && item.msg_id != null ? outgoingIds.get(item.msg_id) : null;
      const id = existingId ?? item.id;
      const prev = byId.get(id);
      if (outgoing && item.msg_id != null) outgoingIds.set(item.msg_id, id);
      const wall = (prev && messageTime(prev).wall) ?? messageTime(item).wall;
      if (prev && isFinal(prev.status) && !isFinal(item.status)) {
        byId.set(id, { ...item, ...prev, id, browserTimestamp: wall });
      } else {
        byId.set(id, { ...prev, ...item, id, browserTimestamp: wall });
      }
    }
    return Array.from(byId.values());
  }

  loadHistory() {
    try {
      const raw = localStorage.getItem(STORAGE_KEY);
      const parsed = raw ? JSON.parse(raw) : [];
      return Array.isArray(parsed) ? parsed : [];
    } catch {
      return [];
    }
  }

  saveHistory() {
    try {
      const history = this.messages.map(({ localId, ...message }) => message);
      localStorage.setItem(STORAGE_KEY, JSON.stringify(history));
    } catch (err) {
      console.warn("Eroare la salvarea istoricului în localStorage:", err);
    }
  }

  init() {
    this.ui?.renderMessages?.(this.messages);
    this.ui?.setConnectionState?.(this.getUiConnectionState());

    if (this.useMock) {
      this.startMockMode();
    } else {
      this.connectWebSocket();
      if (this.enableRestFallback) {
        this.fetchHistoryRest();
      }
    }
  }

  setMode({ useMock, wsUrl, apiBaseUrl, enableRestFallback } = {}) {
    if (typeof wsUrl === "string" && wsUrl.trim()) {
      this.wsUrl = wsUrl.trim();
    }
    if (typeof apiBaseUrl === "string" && apiBaseUrl.trim()) {
      this.apiBaseUrl = apiBaseUrl.trim().replace(/\/+$/, "");
    }
    if (typeof useMock === "boolean") {
      this.useMock = useMock;
    }
    if (typeof enableRestFallback === "boolean") {
      this.enableRestFallback = enableRestFallback;
    }

    if (this.reconnectTimer) {
      clearTimeout(this.reconnectTimer);
      this.reconnectTimer = null;
    }

    if (this.ws) {
      this.ws.onclose = null;
      this.ws.close();
      this.ws = null;
    }

    this.reconnectAttempt = 0;
    this.init();
  }

  startMockMode() {
    this.wsConnected = true;
    this.peerOnline = true;
    this.ui?.setConnectionState?.(this.getUiConnectionState());
    this.emit({ type: "ready", mode: "mock" });
  }

  async fetchHistoryRest() {
    const revision = this.historyRevision;
    try {
      const res = await fetch(`${this.apiBaseUrl}/api/history`);
      if (!res.ok) return;
      const data = await res.json();
      if (revision === this.historyRevision && Array.isArray(data?.messages)) {
        this.handleIncomingServerMessage({ type: "history", messages: data.messages });
      }
    } catch {
      // Ignorăm când endpoint-ul REST nu este încă disponibil
    }
  }

  connectWebSocket() {
    if (
      this.ws &&
      (this.ws.readyState === WebSocket.OPEN || this.ws.readyState === WebSocket.CONNECTING)
    ) {
      return;
    }

    try {
      this.ws = new WebSocket(this.wsUrl);
    } catch {
      this.scheduleReconnect();
      return;
    }

    this.ws.onopen = () => {
      this.reconnectAttempt = 0;
      this.wsConnected = true;
      this.ui?.setConnectionState?.(this.getUiConnectionState());
      this.ws.send(JSON.stringify({ type: "sync_request" }));
      this.emit({ type: "ws_open" });
    };

    this.ws.onmessage = (event) => {
      try {
        const data = JSON.parse(event.data);
        this.handleIncomingServerMessage(data);
      } catch (err) {
        console.warn("Cadru JSON invalid primit de la server:", err);
      }
    };

    this.ws.onclose = () => {
      this.wsConnected = false;
      this.ui?.setConnectionState?.(this.getUiConnectionState());
      this.emit({ type: "ws_close" });
      this.scheduleReconnect();
    };

    this.ws.onerror = () => {
      this.ws?.close();
    };
  }

  scheduleReconnect() {
    if (this.useMock || this.reconnectTimer) return;
    const delayMs = Math.min(1000 * Math.pow(2, this.reconnectAttempt), 5000);
    this.reconnectAttempt += 1;
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = null;
      this.connectWebSocket();
    }, delayMs);
  }

  handleIncomingServerMessage(data) {
    if (!data || !data.type) return;

    if (data.type === "status" && !data.id) {
      if (data.peer) {
        this.peerOnline = Boolean(data.peer.online);
        this.peerName = data.peer.name || "";
        this.ui?.setConnectionState?.(this.getUiConnectionState());
      }
      if (data.node_name) {
        this.emit({
          type: "node_info",
          id: data.node_id,
          name: data.node_name,
          ip: data.ap_ip,
        });
      }
      return;
    }

    if (data.type === "history" && Array.isArray(data.messages)) {
      const pendingIds = new Set(this.messages.filter((m) => !isFinal(m.status)).map((m) => m.id));
      this.messages = this.mergeMessages([...this.messages, ...data.messages]);
      this.saveHistory();
      this.ui?.renderMessages?.(this.messages);
      for (const msg of this.messages) {
        if (pendingIds.has(msg.id) && isFinal(msg.status)) {
          this.emit({ type: "ack", id: msg.id, status: msg.status, extra: {
            retries: msg.retries, rttMs: msg.rtt_ms ?? msg.rttMs, rssi: msg.rssi,
          } });
        }
      }
      return;
    }

    if (data.type === "history_cleared") {
      this.clearHistory();
      return;
    }

    if (data.type === "send_ack" && data.id && data.ok) {
      this.updateMessageStatus(data.id, "queued", { msg_id: data.msg_id });
      return;
    }

    if (data.type === "status" && data.id) {
      const extra = { ...data.extra, msg_id: data.msg_id };
      if (data.status === "failed" && data.msg_id == null) extra.error = "Nodul a respins trimiterea";
      this.updateMessageStatus(data.id, data.status, extra);
      if (isFinal(data.status)) this.emit({ type: "ack", id: data.id, status: data.status, extra });
      return;
    }

    if (data.type === "chat" && data.id && typeof data.text === "string") {
      if (this.messages.some((m) => m.id === data.id)) return;
      const msg = {
        ...data,
        sender: data.sender || "peer",
        browserTimestamp: Date.now(),
        status: "received",
      };
      this.messages = this.mergeMessages([...this.messages, msg]);
      this.saveHistory();
      this.ui?.upsertMessage?.(msg);
      this.emit({ type: "chat_received", message: msg });
      return;
    }

    if (data.type === "peer_status") {
      this.peerOnline = Boolean(data.online);
      this.peerName = data.name || "";
      this.ui?.setConnectionState?.(this.getUiConnectionState());
    }
  }

  updateMessageStatus(id, status, extra = {}) {
    const target = this.messages.find((m) => m.id === id);
    if (!target) return;
    if (isFinal(status) || !isFinal(target.status)) target.status = status;
    if (extra.msg_id !== undefined) target.msg_id = extra.msg_id;
    if (extra.retries !== undefined) target.retries = extra.retries;
    if (extra.rttMs !== undefined) target.rttMs = extra.rttMs;
    if (extra.rssi !== undefined) target.rssi = extra.rssi;
    this.saveHistory();
    this.ui?.upsertMessage?.(target);
  }

  validateText(text) {
    const trimmed = String(text ?? "").trim();
    if (!trimmed) return { ok: false, error: "Mesajul este gol." };
    const byteLength = this.getByteLength(trimmed);
    if (byteLength > this.maxPayloadBytes) {
      return {
        ok: false,
        error: `Mesajul are ${byteLength} octeți UTF-8 (limita este ${this.maxPayloadBytes} octeți).`,
      };
    }
    return { ok: true, text: trimmed, byteLength };
  }

  sendMessage(rawText, { localId } = {}) {
    const check = this.validateText(rawText);
    if (!check.ok) {
      return { ok: false, error: check.error };
    }

    const id = `msg_${Date.now()}_${Math.random().toString(36).slice(2, 7)}`;
    const msg = {
      id,
      text: check.text,
      sender: "self",
      timestamp: Date.now(),
      status: "sending",
      retries: 0,
      byteLength: check.byteLength,
      ...(localId != null ? { localId: String(localId) } : {}),
    };

    this.messages = this.mergeMessages([...this.messages, msg]);
    this.saveHistory();
    this.ui?.upsertMessage?.(msg);

    if (this.useMock) {
      const start = performance.now();
      setTimeout(() => {
        const rttMs = Math.round(performance.now() - start);
        const delivered = this.peerOnline && Math.random() > 0.08;
        const retries = delivered ? 0 : 1;
        const rssi = delivered ? Math.round(-52 - Math.random() * 14) : null;
        this.updateMessageStatus(id, delivered ? "delivered" : "failed", { rttMs, rssi, retries });
        this.emit({
          type: "ack",
          id,
          status: delivered ? "delivered" : "failed",
          extra: { rttMs, rssi, retries },
        });
      }, 25 + Math.random() * 35);
      return { ok: true, id, byteLength: check.byteLength };
    }

    if (this.ws && this.ws.readyState === WebSocket.OPEN) {
      try {
        this.ws.send(
          JSON.stringify({ type: "send", id, text: check.text, timestamp: msg.timestamp })
        );
        return { ok: true, id, msg_id: id, byteLength: check.byteLength };
      } catch (error) {
        this.updateMessageStatus(id, "failed");
        return { ok: false, error: error.message || "Trimiterea prin WebSocket a eșuat." };
      }
    }

    if (this.enableRestFallback) {
      fetch(`${this.apiBaseUrl}/api/send`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ id, text: check.text, timestamp: msg.timestamp }),
      })
        .then((res) => (res.ok ? res.json() : Promise.reject(new Error(`HTTP ${res.status}`))))
        .then((data) => {
          if (!data?.ok) throw new Error("Mesajul nu a fost acceptat.");
          this.updateMessageStatus(id, "queued", { msg_id: data.msg_id });
          return this.pollDeliveryStatus(id);
        })
        .catch(() => {
          this.updateMessageStatus(id, "failed");
          this.emit({ type: "ack", id, status: "failed", extra: { error: "Trimiterea HTTP a eșuat" } });
        });
      return { ok: true, id, byteLength: check.byteLength };
    }

    this.updateMessageStatus(id, "failed");
    return { ok: false, error: "Conexiunea WebSocket către nodul local nu este activă." };
  }

  async pollDeliveryStatus(id) {
    for (let attempt = 0; attempt < 8; attempt++) {
      await new Promise((resolve) => setTimeout(resolve, 300));
      const message = this.messages.find((m) => m.id === id);
      if (!message || isFinal(message.status)) return;
      await this.fetchHistoryRest();
    }
  }

  clearHistory() {
    this.historyRevision++;
    this.messages = [];
    this.saveHistory();
    this.ui?.renderMessages?.(this.messages);
  }
}
