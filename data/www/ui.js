(function () {
  "use strict";

  var MAX_BYTES = 220;
  var encoder = new TextEncoder();
  var messageList = document.getElementById("message-list");
  var emptyState = document.getElementById("empty-state");
  var input = document.getElementById("message-input");
  var form = document.getElementById("message-form");
  var sendButton = document.getElementById("send-button");
  var byteCount = document.getElementById("byte-count");
  var diagnosticPanel = document.getElementById("diagnostic-panel");
  var diagnosticDialog = diagnosticPanel.querySelector(".dialog");
  var previousFocus = null;
  var serial = 0;
  var messages = Object.create(null);
  var serverIds = Object.create(null);

  function getBytes(text) {
    return encoder.encode(text).length;
  }

  function updateComposer() {
    var bytes = getBytes(input.value);
    var valid = input.value.trim().length > 0 && bytes <= MAX_BYTES;
    byteCount.textContent = bytes + " / " + MAX_BYTES + " octeți";
    byteCount.classList.toggle("over-limit", bytes > MAX_BYTES);
    input.setAttribute("aria-invalid", bytes > MAX_BYTES ? "true" : "false");
    sendButton.disabled = !valid;
    return { bytes: bytes, valid: valid };
  }

  function updateEmptyState() {
    emptyState.hidden = messageList.children.length > 0;
  }

  function formatTime(value) {
    var date = value instanceof Date ? value : null;
    if (!date && typeof value === "number" && value > 1000000000000) {
      date = new Date(value);
    } else if (!date && typeof value === "string" && value) {
      var parsed = new Date(value);
      if (!isNaN(parsed.getTime())) date = parsed;
    }
    if (!date) date = new Date();
    return date.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
  }

  function normalizeStatus(status) {
    var value = String(status || "sending").toLowerCase();
    if (value === "queued" || value === "pending" || value === "sending") return "sending";
    if (value === "delivered" || value === "acked" || value === "sent" || value === "received") return "delivered";
    if (value === "failed" || value === "error") return "failed";
    return "sending";
  }

  function renderStatus(message) {
    if (!message.outgoing) return;
    var status = message.node.querySelector(".delivery-status");
    var values = {
      sending: { text: "◷", label: "Se trimite" },
      delivered: { text: "✓✓", label: "Livrat" },
      failed: { text: "!", label: "Eșuat" }
    };
    var value = values[message.status];
    status.textContent = value.text;
    status.setAttribute("aria-label", value.label);
    status.title = value.label;
    status.className = "delivery-status " + message.status;
  }

  function addMessage(data) {
    if (typeof data === "string") data = { text: data, outgoing: false };
    if (!data || typeof data !== "object") return null;

    var text = data.text == null ? "" : String(data.text);
    var outgoing = data.outgoing === true || data.is_outgoing === true;
    var serverId = data.msg_id != null ? String(data.msg_id) : (data.id != null ? String(data.id) : "");
    var key = data.localId != null ? String(data.localId) : (serverId || "local-" + (++serial));
    var message = messages[key];
    if (message) {
      message.text = text;
      message.status = normalizeStatus(data.status || message.status);
      message.textNode.textContent = text;
      renderStatus(message);
      return key;
    }

    var item = document.createElement("li");
    item.className = "message " + (outgoing ? "outgoing" : "incoming");
    var bubble = document.createElement("div");
    bubble.className = "bubble";
    var textNode = document.createElement("p");
    textNode.className = "message-text";
    textNode.textContent = text;
    var meta = document.createElement("div");
    meta.className = "message-meta";
    var time = document.createElement("time");
    time.className = "timestamp";
    time.textContent = formatTime(data.timestamp_ms != null ? Number(data.timestamp_ms) : data.timestamp);
    meta.appendChild(time);

    message = {
      key: key,
      serverId: serverId,
      text: text,
      outgoing: outgoing,
      status: outgoing ? normalizeStatus(data.status) : "",
      node: item,
      textNode: textNode
    };
    if (outgoing) {
      var statusNode = document.createElement("span");
      statusNode.className = "delivery-status";
      statusNode.setAttribute("aria-live", "polite");
      meta.appendChild(statusNode);
    }
    bubble.appendChild(textNode);
    bubble.appendChild(meta);
    item.appendChild(bubble);
    messageList.appendChild(item);
    messages[key] = message;
    if (serverId) serverIds[serverId] = key;
    renderStatus(message);
    updateEmptyState();
    messageList.scrollTop = messageList.scrollHeight;
    return key;
  }

  function resolveMessage(id) {
    var key = String(id);
    return messages[key] || (serverIds[key] ? messages[serverIds[key]] : null);
  }

  function updateMessageStatus(id, status) {
    var message = resolveMessage(id);
    if (!message || !message.outgoing) return false;
    message.status = normalizeStatus(status);
    renderStatus(message);
    return true;
  }

  function setPeerStatus(status, name) {
    var online = typeof status === "object" && status !== null
      ? status.online === true
      : (status === true || String(status).toLowerCase() === "online");
    var peerName = typeof status === "object" && status !== null ? status.name : name;
    var label = document.getElementById("peer-status");
    var indicator = document.getElementById("peer-indicator");
    indicator.classList.toggle("online", online);
    label.textContent = online ? "Peer online" : "Peer offline";
    if (peerName) label.textContent += " · " + String(peerName);
  }

  function setNodeName(name) {
    document.getElementById("node-name").textContent = String(name || "Nod local");
  }

  function setDiagnostics(data) {
    if (!data || typeof data !== "object") return;
    if (data.running !== undefined || data.total !== undefined) {
      var done = Number(data.completed) || 0;
      var total = Number(data.total) || 0;
      document.getElementById("burst-result").textContent = data.running
        ? "Test în curs: " + done + " / " + total
        : (total ? "Finalizat: " + done + " / " + total : "Pregătit pentru 100 de pachete");
    }
    if (data.avg_rtt_ms !== undefined) {
      document.getElementById("rtt-value").textContent = data.avg_rtt_ms + " ms";
      document.getElementById("rtt-range").textContent =
        "Min " + (data.min_rtt_ms == null ? "—" : data.min_rtt_ms) +
        " · Max " + (data.max_rtt_ms == null ? "—" : data.max_rtt_ms);
    }
    if (data.loss_pct !== undefined || data.lost !== undefined) {
      document.getElementById("loss-value").textContent =
        data.loss_pct == null ? "—" : Number(data.loss_pct).toFixed(1) + "%";
      document.getElementById("loss-detail").textContent =
        (Number(data.lost) || 0) + " pierdute · " + (Number(data.completed) || 0) + " finalizate";
    }
  }

  function sendMessage(text) {
    var key = addMessage({ text: text, outgoing: true, status: "sending" });
    var handler = api.onSendMessage;
    if (typeof handler !== "function") {
      window.setTimeout(function () { updateMessageStatus(key, "delivered"); }, 450);
      return key;
    }

    try {
      var result = handler(text, { id: key });
      if (result && typeof result.then === "function") {
        result.then(function (response) {
          if (response && response.ok === false) {
            updateMessageStatus(key, "failed");
            return;
          }
          if (response && response.msg_id != null) {
            var message = messages[key];
            message.serverId = String(response.msg_id);
            serverIds[message.serverId] = key;
          }
        }).catch(function (error) {
          updateMessageStatus(key, "failed");
          console.error("Trimiterea mesajului a eșuat:", error);
        });
      } else if (result === false || (result && result.ok === false)) {
        updateMessageStatus(key, "failed");
      } else if (result && result.msg_id != null) {
        messages[key].serverId = String(result.msg_id);
        serverIds[messages[key].serverId] = key;
      }
    } catch (error) {
      updateMessageStatus(key, "failed");
      console.error("Trimiterea mesajului a eșuat:", error);
    }
    return key;
  }

  function resizeInput() {
    input.style.height = "auto";
    input.style.height = Math.min(input.scrollHeight, 120) + "px";
  }

  input.addEventListener("input", function () {
    updateComposer();
    resizeInput();
  });
  input.addEventListener("keydown", function (event) {
    if (event.key === "Enter" && !event.shiftKey && !event.isComposing) {
      event.preventDefault();
      form.requestSubmit();
    }
  });
  form.addEventListener("submit", function (event) {
    event.preventDefault();
    var result = updateComposer();
    if (!result.valid) return;
    sendMessage(input.value);
    input.value = "";
    input.style.height = "auto";
    updateComposer();
  });

  function closeDiagnostics() {
    diagnosticPanel.hidden = true;
    document.body.classList.remove("modal-open");
    if (previousFocus) previousFocus.focus();
  }
  document.getElementById("diagnostics-open").addEventListener("click", function () {
    previousFocus = document.activeElement;
    diagnosticPanel.hidden = false;
    document.body.classList.add("modal-open");
    document.getElementById("diagnostic-mode").textContent = api.mockMode ? "Mod mock local" : "Client conectat";
    diagnosticDialog.focus();
  });
  document.getElementById("burst-test").addEventListener("click", function () {
    var status = document.getElementById("diagnostic-message");
    if (typeof api.onDiagnosticsAction !== "function") {
      status.textContent = "Modulul de diagnostic nu este conectat încă.";
      return;
    }
    try {
      api.onDiagnosticsAction("burst");
    } catch (error) {
      status.textContent = "Testul nu a putut fi pornit.";
      console.error("Pornirea testului de diagnostic a eșuat:", error);
    }
  });
  diagnosticPanel.addEventListener("click", function (event) {
    if (event.target.hasAttribute("data-diagnostics-close")) closeDiagnostics();
  });
  document.addEventListener("keydown", function (event) {
    if (event.key === "Escape" && !diagnosticPanel.hidden) closeDiagnostics();
  });

  var api = {
    addMessage: addMessage,
    updateMessageStatus: updateMessageStatus,
    setPeerStatus: setPeerStatus,
    setNodeName: setNodeName,
    setDiagnostics: setDiagnostics,
    getMessageBytes: getBytes,
    maxMessageBytes: MAX_BYTES,
    onSendMessage: null,
    onDiagnosticsAction: null
  };
  Object.defineProperty(api, "mockMode", {
    enumerable: true,
    get: function () { return typeof api.onSendMessage !== "function"; }
  });
  window.ChatUI = api;
  updateComposer();
})();
