function csvCell(value) {
  let text = String(value ?? "");
  // Spreadsheet programs can interpret message text as formulas.
  if (typeof value === "string" && /^(?:[\s\uFEFF]*[=+@-]|[\t\r\n])/.test(text)) {
    text = "'" + text;
  }
  return '"' + text.replaceAll('"', '""') + '"';
}

export function makeCsv(headers, rows) {
  return [headers.join(","), ...rows.map((row) => row.map(csvCell).join(","))].join("\r\n") + "\r\n";
}

export function downloadCsv(csv, filename) {
  const blob = new Blob(["\uFEFF", csv], { type: "text/csv;charset=utf-8" });
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = filename;
  document.body.appendChild(link);
  try {
    link.click();
  } finally {
    link.remove();
    // The browser can resolve the object URL asynchronously after the click.
    setTimeout(() => URL.revokeObjectURL(url), 60_000);
  }
}
