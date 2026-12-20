/* SPDX-License-Identifier: Apache-2.0 */
"use strict";

async function apiGet(url) {
  const res = await fetch(url);
  const data = await res.json();
  if (!res.ok || data.error) {
    throw new Error(data.error || `HTTP ${res.status}`);
  }
  return data;
}

async function apiPost(url, body) {
  const res = await fetch(url, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body || {}),
  });
  const data = await res.json();
  if (!res.ok || data.error) {
    throw new Error(data.error || `HTTP ${res.status}`);
  }
  return data;
}

function escapeHtml(str) {
  return String(str).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");
}

function getEditorGutterInfo() {
  const bpLines = new Set();
  const bps = (currentDebugState && currentDebugState.breakpoints) || [];
  for (let i = 0; i < bps.length; i++) {
    const bp = bps[i];
    if (!bp.enabled || !bp.location || !currentFile) continue;
    const prefix = currentFile + ":";
    if (bp.location.startsWith(prefix)) {
      const ln = Number(bp.location.slice(prefix.length));
      if (Number.isFinite(ln) && ln > 0) bpLines.add(ln);
    }
  }
  let pcLine = null;
  const topFrame = currentDebugState && currentDebugState.call_stack && currentDebugState.call_stack[0];
  if (topFrame && topFrame.file === currentFile && Number(topFrame.line) > 0) {
    pcLine = Number(topFrame.line);
  }
  return { bpLines, pcLine };
}

function highlightCode(text, lang, focusLine) {
  const rawLines = String(text).split("\n");
  const out = new Array(rawLines.length);
  const { bpLines, pcLine } = getEditorGutterInfo();
  const kwRe = lang === "tlaplus"
    ? /\b(MODULE|EXTENDS|CONSTANTS|VARIABLES|INVARIANT|PROPERTY|THEOREM|IF|THEN|ELSE|UNCHANGED|LET|IN)\b/g
    : /\b(uint8_t|uint16_t|uint32_t|uint64_t|int32_t|int64_t|size_t|bool|void|static|inline|const|typedef|struct|enum|return|if|else|for|while|true|false)\b/g;
  const kwCls = lang === "tlaplus" ? "tok-tla" : "tok-kw";
  let inAcsl = false;

  for (let i = 0; i < rawLines.length; i++) {
    const lineNo = i + 1;
    const raw = rawLines[i];
    let rendered = "";
    if (lang !== "tlaplus") {
      if (inAcsl) {
        const endIdx = raw.indexOf("*/");
        if (endIdx >= 0) {
          rendered = `<span class="tok-acsl">${escapeHtml(raw.slice(0, endIdx + 2))}</span>` +
            escapeHtml(raw.slice(endIdx + 2)).replace(kwRe, `<span class="${kwCls}">$1</span>`);
          inAcsl = false;
        } else {
          rendered = `<span class="tok-acsl">${escapeHtml(raw)}</span>`;
        }
      } else {
        const openIdx = raw.indexOf("/*@");
        if (openIdx >= 0) {
          const endIdx = raw.indexOf("*/", openIdx + 3);
          if (endIdx >= 0) {
            rendered = escapeHtml(raw.slice(0, openIdx)).replace(kwRe, `<span class="${kwCls}">$1</span>`) +
              `<span class="tok-acsl">${escapeHtml(raw.slice(openIdx, endIdx + 2))}</span>` +
              escapeHtml(raw.slice(endIdx + 2)).replace(kwRe, `<span class="${kwCls}">$1</span>`);
          } else {
            rendered = escapeHtml(raw.slice(0, openIdx)).replace(kwRe, `<span class="${kwCls}">$1</span>`) +
              `<span class="tok-acsl">${escapeHtml(raw.slice(openIdx))}</span>`;
            inAcsl = true;
          }
        } else {
          rendered = escapeHtml(raw).replace(/(\/\/@[^\n]*)/g, '<span class="tok-acsl">$1</span>');
          if (!raw.includes("//@")) {
            rendered = rendered.replace(kwRe, `<span class="${kwCls}">$1</span>`);
          }
        }
      }
    } else {
      rendered = escapeHtml(raw).replace(kwRe, `<span class="${kwCls}">$1</span>`);
    }

    const lineCls = ["code-line"];
    if (focusLine === lineNo) lineCls.push("line-focus");
    if (pcLine === lineNo) lineCls.push("line-pc");
    const lnCls = bpLines.has(lineNo) ? "ln-num ln-bp" : "ln-num";
    out[i] = `<span class="${lineCls.join(" ")}" data-line="${lineNo}"><span class="${lnCls}" title="Click to toggle breakpoint at L${lineNo}">${lineNo}</span>${rendered}</span>`;
  }
  return out.join("");
}

function refreshEditorGutter() {
  const container = document.getElementById("code-container");
  if (!currentFile || container.classList.contains("editing")) return;
  const focusEl = document.querySelector("#code-highlight .code-line.line-focus");
  const focusLine = focusEl ? Number(focusEl.dataset.line) : null;
  document.getElementById("code-highlight").innerHTML = highlightCode(currentContent, currentLang, focusLine);
}

let projectFiles = [];
let currentFile = "";
let currentContent = "";
let savedContent = "";
let currentLang = "text";
let currentAcrnModel = null;
let acItems = [];
let acIndex = 0;
let acPrefixLen = 0;

let currentDebugState = null;
let prevRegisters = {};
let diffRegisters = {};
let dbgSourceCache = {};
let activeDbgSubtab = "threads";
let activeEdSubtab = "diags";
let dbgEventSource = null;
let pendingSseState = null;
let sseRafScheduled = false;

let palKind = "all";
let palItems = [];
let palIdx = 0;
let symSearchTimer = null;
let palSearchTimer = null;

function switchTab(tabId) {
  document.querySelectorAll(".tab").forEach((b) => {
    b.classList.toggle("active", b.dataset.tab === tabId);
  });
  document.querySelectorAll(".tab-pane").forEach((p) => {
    p.classList.toggle("active", p.id === "tab-" + tabId);
  });
  if (tabId === "debug") {
    if (!currentDebugState) {
      refreshDebugState();
    }
    ensureDebugSse();
  }
}

document.querySelectorAll(".tab").forEach((btn) => {
  btn.addEventListener("click", () => switchTab(btn.dataset.tab));
});

function switchEditorSubtab(subId) {
  activeEdSubtab = subId;
  document.querySelectorAll("[data-edtab]").forEach((b) => b.classList.toggle("active", b.dataset.edtab === subId));
  document.querySelectorAll(".ed-subpane").forEach((p) => p.classList.toggle("active", p.id === "ed-pane-" + subId));
}

document.querySelectorAll("[data-edtab]").forEach((btn) => {
  btn.addEventListener("click", () => {
    switchEditorSubtab(btn.dataset.edtab);
    if (btn.dataset.edtab === "structs") runSymbolBrowser();
  });
});

function switchDebugSubtab(subId) {
  activeDbgSubtab = subId;
  document.querySelectorAll("[data-dbgtab]").forEach((b) => b.classList.toggle("active", b.dataset.dbgtab === subId));
  document.querySelectorAll(".dbg-subpane").forEach((p) => p.classList.toggle("active", p.id === "dbg-pane-" + subId));
  if (currentDebugState) {
    renderDebugActiveSubpane(currentDebugState);
  }
}

document.querySelectorAll("[data-dbgtab]").forEach((btn) => {
  btn.addEventListener("click", () => switchDebugSubtab(btn.dataset.dbgtab));
});

function setDirty(dirty) {
  document.getElementById("editor-dirty").style.display = dirty ? "inline-block" : "none";
}

function getCursorLineCol() {
  const ed = document.getElementById("code-editor");
  const pos = ed.selectionStart || 0;
  const before = (ed.value || "").slice(0, pos);
  const lines = before.split("\n");
  return { line: lines.length, col: lines[lines.length - 1].length + 1, pos };
}

function updateCursorLabel() {
  const { line, col } = getCursorLineCol();
  document.getElementById("editor-cursor").textContent = `Ln ${line}, Col ${col}`;
}

async function loadProject() {
  const proj = await apiGet("/api/project");
  projectFiles = proj.files || [];
  const lspPill = document.getElementById("pill-clangd");
  lspPill.textContent = proj.clangd_available ? "LSP: clangd active" : "LSP: C11/ACSL/TLA+ fallback";
  const bPill = document.getElementById("pill-boundary");
  bPill.textContent = proj.license_boundary.boundary_clean
    ? `Boundary: OK (${proj.license_boundary.public_file_count} Apache-2.0 / ${proj.license_boundary.certification_file_count} cert)`
    : "Boundary: VIOLATION";

  const listEl = document.getElementById("file-list");
  const filterEl = document.getElementById("file-filter");

  function renderFiles() {
    const q = filterEl.value.trim().toLowerCase();
    const frag = document.createDocumentFragment();
    const filtered = projectFiles.filter((f) => !q || f.path.toLowerCase().includes(q));
    for (let i = 0; i < filtered.length; i++) {
      const f = filtered[i];
      const div = document.createElement("div");
      div.className = "file-item";
      div.dataset.openFile = f.path;
      div.innerHTML = `<span>${escapeHtml(f.path)}</span><span class="tag ${f.scope === "public" ? "pub" : "cert"}">${f.license}</span>`;
      frag.appendChild(div);
    }
    listEl.innerHTML = "";
    listEl.appendChild(frag);
  }

  listEl.addEventListener("click", (e) => {
    const row = e.target.closest("[data-open-file]");
    if (row) openFile(row.dataset.openFile);
  });

  filterEl.addEventListener("input", renderFiles);
  renderFiles();
  if (projectFiles.length > 0) {
    openFile("kernel/tsp_sched.c");
  }
}

async function openFile(relPath, focusLine = null) {
  const data = await apiGet("/api/file?path=" + encodeURIComponent(relPath));
  currentFile = data.path;
  currentContent = data.content || "";
  savedContent = currentContent;
  currentLang = data.analysis.language || "text";
  setDirty(false);
  hideAutocomplete();
  document.getElementById("editor-hover-box").style.display = "none";
  document.getElementById("editor-title").textContent = currentFile;
  document.getElementById("editor-lang").textContent = `${data.analysis.language} (${data.analysis.lsp_provider})`;
  document.getElementById("code-editor").value = currentContent;
  document.getElementById("code-container").classList.remove("editing");
  document.getElementById("btn-toggle-edit").textContent = "Edit Source";
  document.getElementById("code-highlight").innerHTML = highlightCode(currentContent, currentLang, focusLine);
  renderAnalysis(data.analysis);
  if (focusLine) {
    const lineEl = document.querySelector(`#code-highlight .code-line[data-line="${focusLine}"]`);
    if (lineEl) lineEl.scrollIntoView({ block: "center" });
    const ed = document.getElementById("code-editor");
    const lines = currentContent.split("\n");
    let offset = 0;
    for (let i = 0; i < Math.min(focusLine - 1, lines.length); i++) {
      offset += lines[i].length + 1;
    }
    ed.selectionStart = ed.selectionEnd = offset;
    updateCursorLabel();
  }
}

function renderAnalysis(a) {
  const symEl = document.getElementById("symbol-list");
  symEl.innerHTML =
    `<div class="diag-item">Traceability: ${(a.traceability_ids || []).join(", ") || "none"}</div>` +
    (a.symbols || []).map((s) => `<div class="diag-item" data-file="${escapeHtml(currentFile)}" data-line="${s.line}">fn ${escapeHtml(s.name)} (L${s.line})</div>`).join("");

  const diagEl = document.getElementById("editor-diags");
  if (!a.diagnostics || a.diagnostics.length === 0) {
    diagEl.innerHTML = '<div class="diag-item">0 diagnostics (C11 freestanding / ACSL / TLA+ clean)</div>';
  } else {
    diagEl.innerHTML = a.diagnostics
      .map((d) => `<div class="diag-item ${d.severity === "error" ? "diag-err" : "diag-warn"}" data-file="${escapeHtml(d.file || currentFile)}" data-line="${d.line || 1}">[${escapeHtml(d.source)}] L${d.line}: ${escapeHtml(d.message)}</div>`)
      .join("");
  }
}

function hideAutocomplete() {
  acItems = [];
  document.getElementById("autocomplete-popup").style.display = "none";
}

function renderAutocomplete() {
  const pop = document.getElementById("autocomplete-popup");
  if (!acItems.length) {
    pop.style.display = "none";
    return;
  }
  pop.innerHTML = acItems
    .slice(0, 20)
    .map(
      (it, idx) =>
        `<div class="ac-item ${idx === acIndex ? "active" : ""}" data-ac-idx="${idx}">` +
        `<span><span class="tag">${escapeHtml(it.kind)}</span> <span class="ac-label">${escapeHtml(it.label)}</span></span>` +
        `<span class="ac-detail">${escapeHtml(it.detail || "")}</span></div>`
    )
    .join("");
  pop.style.display = "block";
}

function applyAutocomplete(idx) {
  const item = acItems[idx];
  if (!item) return;
  const ed = document.getElementById("code-editor");
  const pos = ed.selectionStart || 0;
  const start = Math.max(0, pos - acPrefixLen);
  const ins = item.insertText || item.label;
  ed.value = ed.value.slice(0, start) + ins + ed.value.slice(pos);
  const newPos = start + ins.length;
  ed.selectionStart = ed.selectionEnd = newPos;
  currentContent = ed.value;
  setDirty(currentContent !== savedContent);
  hideAutocomplete();
  ed.focus();
}

async function triggerAutocomplete() {
  if (!currentFile) return;
  const container = document.getElementById("code-container");
  if (!container.classList.contains("editing")) {
    container.classList.add("editing");
    document.getElementById("btn-toggle-edit").textContent = "View Highlighted";
  }
  const { line, col } = getCursorLineCol();
  const res = await apiPost("/api/lsp/complete", { path: currentFile, content: currentContent, line, col });
  acItems = res.items || [];
  acIndex = 0;
  acPrefixLen = (res.prefix || "").length;
  renderAutocomplete();
}

async function triggerHover() {
  if (!currentFile) return;
  const { line, col } = getCursorLineCol();
  const res = await apiPost("/api/lsp/hover", { path: currentFile, content: currentContent, line, col });
  const box = document.getElementById("editor-hover-box");
  if (!res.found) {
    box.style.display = "block";
    box.textContent = `Hover (${res.provider}): no symbol at Ln ${line}, Col ${col}`;
    return;
  }
  box.style.display = "block";
  box.innerHTML =
    `<strong>[${escapeHtml(res.kind || "Symbol")}] ${escapeHtml(res.symbol)}</strong>: ` +
    `<code>${escapeHtml(res.detail || "")}</code> ` +
    (res.documentation ? `— ${escapeHtml(res.documentation)}` : "");
}

async function triggerGotoDef() {
  if (!currentFile) return;
  const { line, col } = getCursorLineCol();
  const res = await apiPost("/api/lsp/definition", { path: currentFile, content: currentContent, line, col });
  const box = document.getElementById("editor-hover-box");
  if (res.found && res.target_file) {
    await openFile(res.target_file, res.target_line || 1);
    box.style.display = "block";
    box.textContent = `Jumped to ${res.symbol} -> ${res.target_file}:${res.target_line} (${res.provider})`;
  } else {
    box.style.display = "block";
    box.textContent = `Definition not found for '${res.symbol || ""}'`;
  }
}

async function triggerFindImpl(symbolOverride = null) {
  if (!currentFile && !symbolOverride) return;
  const { line, col } = getCursorLineCol();
  const res = await apiPost("/api/lsp/implementation", {
    path: currentFile,
    content: currentContent,
    line,
    col,
    symbol: symbolOverride,
  });
  switchEditorSubtab("xrefs");
  const sum = document.getElementById("editor-xref-summary");
  const list = document.getElementById("editor-xrefs");
  if (!res.found) {
    sum.className = "status-banner mb-sm status-err";
    sum.textContent = `No implementation found for '${res.symbol || ""}'`;
    list.innerHTML = "";
    return;
  }
  sum.className = "status-banner mb-sm status-ok";
  sum.textContent = `[${res.kind}] ${res.symbol} -> ${res.target_file}:${res.target_line} (${res.implementations.length} impl, ${res.declarations.length} decl)`;
  const rows = [];
  (res.implementations || []).forEach((im) => {
    rows.push(`<div class="diag-item" data-file="${escapeHtml(im.file)}" data-line="${im.line}"><span class="tag pub">IMPL</span> ${escapeHtml(im.file)}:${im.line} — <code>${escapeHtml(im.signature || res.symbol)}</code></div>`);
  });
  (res.declarations || []).forEach((dc) => {
    rows.push(`<div class="diag-item" data-file="${escapeHtml(dc.file)}" data-line="${dc.line}"><span class="tag">DECL</span> ${escapeHtml(dc.file)}:${dc.line} — <code>${escapeHtml(dc.signature || res.symbol)}</code></div>`);
  });
  if (res.struct_info && (res.struct_info.fields || []).length) {
    rows.push(
      `<div class="diag-item"><span class="tag boost">FIELDS</span> ` +
        res.struct_info.fields.map((f) => `<code>${escapeHtml(f.type)} ${escapeHtml(f.name)}</code>`).join(" · ") +
        `</div>`
    );
  }
  list.innerHTML = rows.join("");
  if (res.target_file) {
    await openFile(res.target_file, res.target_line || 1);
  }
}

async function triggerFindRefs(symbolOverride = null) {
  if (!currentFile && !symbolOverride) return;
  const { line, col } = getCursorLineCol();
  const res = await apiPost("/api/lsp/references", {
    path: currentFile,
    content: currentContent,
    line,
    col,
    symbol: symbolOverride,
  });
  switchEditorSubtab("xrefs");
  const sum = document.getElementById("editor-xref-summary");
  const list = document.getElementById("editor-xrefs");
  if (!res.found) {
    sum.className = "status-banner mb-sm status-err";
    sum.textContent = `0 references found for '${res.symbol || ""}'`;
    list.innerHTML = "";
    return;
  }
  sum.className = "status-banner mb-sm status-ok";
  sum.textContent = `${res.total_count} references found for '${res.symbol}' across JANA workspace`;
  list.innerHTML = (res.references || [])
    .map((r) => {
      const cls = r.role === "implementation" ? "pub" : r.role === "struct_def" ? "boost" : "";
      return `<div class="diag-item" data-file="${escapeHtml(r.file)}" data-line="${r.line}">` +
        `<span class="tag ${cls}">${escapeHtml(r.role.toUpperCase())}</span> ` +
        `${escapeHtml(r.file)}:${r.line} — <code>${escapeHtml(r.snippet)}</code></div>`;
    })
    .join("");
}

async function runSymbolBrowser() {
  const q = document.getElementById("sym-search-input").value.trim();
  const kind = document.getElementById("sym-kind-sel").value || "all";
  const res = await apiGet(`/api/lsp/symbols?q=${encodeURIComponent(q)}&kind=${encodeURIComponent(kind)}&limit=100`);
  const box = document.getElementById("sym-search-results");
  box.innerHTML = (res.items || [])
    .map((it) => {
      const fieldsHtml = (it.fields || []).length
        ? `<div style="color:#94a3b8;margin-top:2px">fields: ${it.fields.slice(0, 6).map((f) => escapeHtml(`${f.type} ${f.name}`)).join(", ")}${it.fields.length > 6 ? " ..." : ""}</div>`
        : "";
      return `<div class="diag-item" data-file="${escapeHtml(it.file)}" data-line="${it.line}">` +
        `<div><span class="tag">${escapeHtml(it.kind)}</span> <strong>${escapeHtml(it.name)}</strong> ` +
        `<span style="color:#94a3b8">@ ${escapeHtml(it.file)}:${it.line}</span></div>` +
        `<div style="color:#bae6fd">${escapeHtml(it.detail || "")}</div>${fieldsHtml}</div>`;
    })
    .join("") || '<div class="diag-item">No matching symbols.</div>';
}

document.getElementById("sym-search-input").addEventListener("input", () => {
  clearTimeout(symSearchTimer);
  symSearchTimer = setTimeout(() => runSymbolBrowser().catch(() => {}), 140);
});
document.getElementById("sym-kind-sel").addEventListener("change", () => runSymbolBrowser().catch(() => {}));
document.getElementById("sym-search-results").addEventListener("click", (e) => {
  const row = e.target.closest("[data-file]");
  if (row && row.dataset.file) openFile(row.dataset.file, Number(row.dataset.line || 1));
});
document.getElementById("editor-xrefs").addEventListener("click", (e) => {
  const row = e.target.closest("[data-file]");
  if (row && row.dataset.file) openFile(row.dataset.file, Number(row.dataset.line || 1));
});

/* ---------- Command Palette (Ctrl+K) ---------- */
function openPalette() {
  document.getElementById("cmd-palette-modal").style.display = "flex";
  const inp = document.getElementById("palette-input");
  inp.focus();
  inp.select();
  updatePaletteResults().catch(() => {});
}
function closePalette() {
  document.getElementById("cmd-palette-modal").style.display = "none";
}

async function updatePaletteResults() {
  const q = document.getElementById("palette-input").value.trim();
  const ql = q.toLowerCase();
  if (palKind === "file") {
    palItems = projectFiles
      .filter((f) => !ql || f.path.toLowerCase().includes(ql))
      .slice(0, 60)
      .map((f) => ({ name: f.path, kind: "File", file: f.path, line: 1, detail: `${f.license} (${f.size} B)` }));
  } else {
    const res = await apiGet(`/api/lsp/symbols?q=${encodeURIComponent(q)}&kind=${encodeURIComponent(palKind)}&limit=60`);
    palItems = res.items || [];
    if (palKind === "all" && q) {
      const fileHits = projectFiles
        .filter((f) => f.path.toLowerCase().includes(ql))
        .slice(0, 12)
        .map((f) => ({ name: f.path, kind: "File", file: f.path, line: 1, detail: f.license }));
      palItems = fileHits.concat(palItems).slice(0, 60);
    }
  }
  palIdx = 0;
  renderPaletteList();
}

function renderPaletteList() {
  const box = document.getElementById("palette-results");
  if (!palItems.length) {
    box.innerHTML = '<div class="pal-item">No matches found.</div>';
    return;
  }
  box.innerHTML = palItems
    .map((it, idx) => {
      const extra = (it.fields || []).length
        ? `<div style="color:#94a3b8;font-size:10px">${it.fields.slice(0, 5).map((f) => escapeHtml(`${f.type} ${f.name}`)).join(" · ")}</div>`
        : "";
      return `<div class="pal-item ${idx === palIdx ? "active" : ""}" data-pal-idx="${idx}">` +
        `<div style="min-width:0"><span class="tag">${escapeHtml(it.kind)}</span> <strong>${escapeHtml(it.name)}</strong>` +
        `<div style="color:#bae6fd;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${escapeHtml(it.detail || "")}</div>${extra}</div>` +
        `<span style="color:#94a3b8;white-space:nowrap">${escapeHtml(it.file)}:${it.line}</span></div>`;
    })
    .join("");
}

function activatePaletteItem(idx) {
  const it = palItems[idx];
  if (!it || !it.file) return;
  closePalette();
  switchTab("sdd");
  openFile(it.file, Number(it.line || 1));
}

document.getElementById("btn-open-palette").onclick = openPalette;
document.getElementById("palette-close").onclick = closePalette;
document.getElementById("cmd-palette-modal").addEventListener("click", (e) => {
  if (e.target.id === "cmd-palette-modal") closePalette();
});
document.querySelectorAll("[data-pal-kind]").forEach((btn) => {
  btn.addEventListener("click", () => {
    palKind = btn.dataset.palKind;
    document.querySelectorAll("[data-pal-kind]").forEach((b) => b.classList.toggle("active", b.dataset.palKind === palKind));
    updatePaletteResults().catch(() => {});
  });
});
document.getElementById("palette-input").addEventListener("input", () => {
  clearTimeout(palSearchTimer);
  palSearchTimer = setTimeout(() => updatePaletteResults().catch(() => {}), 90);
});
document.getElementById("palette-input").addEventListener("keydown", (e) => {
  if (e.key === "ArrowDown") {
    e.preventDefault();
    palIdx = Math.min(palItems.length - 1, palIdx + 1);
    renderPaletteList();
  } else if (e.key === "ArrowUp") {
    e.preventDefault();
    palIdx = Math.max(0, palIdx - 1);
    renderPaletteList();
  } else if (e.key === "Enter") {
    e.preventDefault();
    activatePaletteItem(palIdx);
  } else if (e.key === "Escape") {
    closePalette();
  }
});
document.getElementById("palette-results").addEventListener("click", (e) => {
  const row = e.target.closest("[data-pal-idx]");
  if (row) activatePaletteItem(Number(row.dataset.palIdx));
});

/* ---------- Editor Save & Keyboard Shortcuts ---------- */
async function saveCurrentFile() {
  if (!currentFile) return;
  const diagEl = document.getElementById("editor-diags");
  try {
    const res = await apiPost("/api/file/save", { path: currentFile, content: currentContent, run_compiler: false });
    savedContent = currentContent;
    setDirty(false);
    renderAnalysis(res.analysis);
    const note = res.tcb_warning ? ` | WARNING: ${res.tcb_warning}` : "";
    diagEl.insertAdjacentHTML("afterbegin", `<div class="diag-item" style="color:#86efac">Saved ${escapeHtml(res.path)} (${res.bytes} B)${escapeHtml(note)}</div>`);
  } catch (err) {
    diagEl.insertAdjacentHTML("afterbegin", `<div class="diag-item diag-err">Save error: ${escapeHtml(err.message)}</div>`);
  }
}

const codeEditor = document.getElementById("code-editor");
codeEditor.addEventListener("input", (e) => {
  currentContent = e.target.value;
  setDirty(currentContent !== savedContent);
  updateCursorLabel();
  const { pos } = getCursorLineCol();
  const tail = currentContent.slice(Math.max(0, pos - 24), pos);
  if (/(?:[A-Za-z_\\][A-Za-z0-9_]{1,}|(?:->|\.)[A-Za-z0-9_]*)$/.test(tail)) {
    triggerAutocomplete().catch(() => {});
  } else {
    hideAutocomplete();
  }
});
codeEditor.addEventListener("click", updateCursorLabel);
codeEditor.addEventListener("keyup", updateCursorLabel);
codeEditor.addEventListener("keydown", (e) => {
  const popOpen = document.getElementById("autocomplete-popup").style.display === "block";
  if (e.ctrlKey && e.code === "Space") {
    e.preventDefault();
    triggerAutocomplete().catch(() => {});
    return;
  }
  if (e.ctrlKey && e.key.toLowerCase() === "s") {
    e.preventDefault();
    saveCurrentFile();
    return;
  }
  if (e.key === "F12" && e.ctrlKey) {
    e.preventDefault();
    triggerFindImpl().catch(() => {});
    return;
  }
  if (e.key === "F12" && e.shiftKey) {
    e.preventDefault();
    triggerFindRefs().catch(() => {});
    return;
  }
  if (e.key === "F12") {
    e.preventDefault();
    triggerGotoDef().catch(() => {});
    return;
  }
  if (popOpen) {
    if (e.key === "ArrowDown") {
      e.preventDefault();
      acIndex = Math.min(Math.min(acItems.length, 20) - 1, acIndex + 1);
      renderAutocomplete();
    } else if (e.key === "ArrowUp") {
      e.preventDefault();
      acIndex = Math.max(0, acIndex - 1);
      renderAutocomplete();
    } else if (e.key === "Enter" || e.key === "Tab") {
      e.preventDefault();
      applyAutocomplete(acIndex);
    } else if (e.key === "Escape") {
      hideAutocomplete();
    }
  }
});

document.addEventListener("keydown", (e) => {
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "k") {
    e.preventDefault();
    openPalette();
    return;
  }
  if (e.key === "Escape" && document.getElementById("cmd-palette-modal").style.display === "flex") {
    closePalette();
    return;
  }
  const dbgActive = document.getElementById("tab-debug").classList.contains("active");
  if (!dbgActive) return;
  if (e.key === "F5") {
    e.preventDefault();
    sendDebugControl("run");
  } else if (e.key === "F6") {
    e.preventDefault();
    sendDebugControl("pause");
  } else if (e.key === "F10") {
    e.preventDefault();
    sendDebugControl("step_over");
  } else if (e.key === "F11" && e.shiftKey) {
    e.preventDefault();
    sendDebugControl("step_out");
  } else if (e.key === "F11") {
    e.preventDefault();
    sendDebugControl("step_into");
  }
});

document.getElementById("autocomplete-popup").addEventListener("click", (e) => {
  const row = e.target.closest("[data-ac-idx]");
  if (row) applyAutocomplete(Number(row.dataset.acIdx));
});

function syncHighlightClickCursor(e) {
  const lineEl = e.target.closest(".code-line");
  if (!lineEl) return null;
  const lineNo = Number(lineEl.dataset.line || 1);
  let colNo = 1;
  try {
    let range = null;
    if (document.caretRangeFromPoint) {
      range = document.caretRangeFromPoint(e.clientX, e.clientY);
    } else if (document.caretPositionFromPoint) {
      const posObj = document.caretPositionFromPoint(e.clientX, e.clientY);
      if (posObj) {
        range = document.createRange();
        range.setStart(posObj.offsetNode, posObj.offset);
      }
    }
    if (range && lineEl.contains(range.startContainer)) {
      const r2 = document.createRange();
      r2.setStart(lineEl, 0);
      r2.setEnd(range.startContainer, range.startOffset);
      const lnTxt = String(lineNo);
      const prefixText = r2.toString();
      const afterLn = prefixText.startsWith(lnTxt) ? prefixText.slice(lnTxt.length) : prefixText;
      colNo = Math.max(1, afterLn.length + 1);
    }
  } catch (_) {}

  const lines = currentContent.split("\n");
  let offset = 0;
  for (let i = 0; i < Math.min(lineNo - 1, lines.length); i++) {
    offset += lines[i].length + 1;
  }
  const lineLen = (lines[lineNo - 1] || "").length;
  offset += Math.min(colNo - 1, lineLen);
  const ed = document.getElementById("code-editor");
  ed.selectionStart = ed.selectionEnd = offset;
  updateCursorLabel();
  return { line: lineNo, col: colNo };
}

document.getElementById("code-highlight").addEventListener("click", async (e) => {
  const lnEl = e.target.closest(".ln-num");
  if (lnEl && currentFile) {
    const line = Number(lnEl.parentElement.dataset.line || 1);
    const loc = `${currentFile}:${line}`;
    const existing = ((currentDebugState && currentDebugState.breakpoints) || []).find((b) => b.location === loc);
    const hoverBox = document.getElementById("editor-hover-box");
    hoverBox.style.display = "block";
    try {
      if (existing) {
        await apiPost("/api/debug/breakpoint", { action: "remove", id: existing.id, backend: "native-rtos" });
        hoverBox.textContent = `Breakpoint #${existing.id} removed at ${loc}`;
      } else {
        await apiPost("/api/debug/breakpoint", { action: "add", location: loc, backend: "native-rtos" });
        hoverBox.textContent = `Breakpoint added at ${loc}`;
      }
      await refreshDebugState();
      refreshEditorGutter();
    } catch (err) {
      hoverBox.textContent = `Breakpoint error: ${err.message}`;
    }
    return;
  }

  const pos = syncHighlightClickCursor(e);
  if (pos && (e.ctrlKey || e.metaKey)) {
    triggerFindImpl().catch(() => {});
  }
});

document.getElementById("btn-toggle-edit").onclick = () => {
  const container = document.getElementById("code-container");
  const isEditing = container.classList.toggle("editing");
  document.getElementById("btn-toggle-edit").textContent = isEditing ? "View Highlighted" : "Edit Source";
  if (!isEditing) {
    hideAutocomplete();
    requestAnimationFrame(() => {
      document.getElementById("code-highlight").innerHTML = highlightCode(currentContent, currentLang, null);
    });
  } else {
    codeEditor.focus();
  }
};
document.getElementById("btn-complete").onclick = () => triggerAutocomplete().catch(() => {});
document.getElementById("btn-hover").onclick = () => triggerHover().catch(() => {});
document.getElementById("btn-goto-def").onclick = () => triggerGotoDef().catch(() => {});
document.getElementById("btn-find-impl").onclick = () => triggerFindImpl().catch(() => {});
document.getElementById("btn-find-refs").onclick = () => triggerFindRefs().catch(() => {});
document.getElementById("btn-save-file").onclick = () => saveCurrentFile();

document.getElementById("editor-diags").addEventListener("click", (e) => {
  const item = e.target.closest("[data-line]");
  if (item && item.dataset.file) openFile(item.dataset.file, Number(item.dataset.line));
});

document.getElementById("symbol-list").addEventListener("click", (e) => {
  const item = e.target.closest("[data-line]");
  if (item && item.dataset.file) openFile(item.dataset.file, Number(item.dataset.line));
});

document.getElementById("btn-analyze-file").onclick = async () => {
  if (!currentFile) return;
  try {
    const res = await apiPost("/api/analyze", { path: currentFile, content: currentContent, run_compiler: true });
    renderAnalysis(res);
  } catch (err) {
    document.getElementById("editor-diags").innerHTML = `<div class="diag-item diag-err">${escapeHtml(err.message)}</div>`;
  }
};

document.getElementById("btn-gen-cc").onclick = async () => {
  const res = await apiPost("/api/compile-commands", {});
  document.getElementById("editor-diags").innerHTML =
    `<div class="diag-item">Generated ${res.compile_commands_path} (${res.entry_count} entries)</div>`;
};

document.getElementById("btn-gen-part").onclick = async () => {
  const res = await apiPost("/api/codegen/partition", {
    name: document.getElementById("gen-part-name").value,
    slot_id: Number(document.getElementById("gen-part-slot").value),
    stack_bytes: Number(document.getElementById("gen-part-stack").value),
    use_posix: document.getElementById("gen-part-posix").checked,
    compile_check: true,
  });
  document.getElementById("gen-part-out").textContent = JSON.stringify(
    {
      partition_name: res.partition_name,
      slot_phys_base: res.slot_phys_base,
      compile_check: res.compile_check,
      files: Object.keys(res.files || {}),
    },
    null,
    2
  );
};

document.getElementById("btn-gen-ch").onclick = async () => {
  const res = await apiPost("/api/codegen/channel", {
    channel_name: document.getElementById("gen-ch-name").value,
    posix_mode: document.getElementById("gen-ch-mode").value,
  });
  document.getElementById("gen-ch-out").textContent = JSON.stringify(
    { channel_name: res.channel_name, payload_bytes: res.payload_bytes, files: Object.keys(res.files || {}) },
    null,
    2
  );
};

/* ---------- TAB 2: ACRN ---------- */
async function loadAcrnProfiles(idx) {
  const data = await apiGet("/api/acrn");
  const p = data.profiles[idx] || data.profiles[0];
  if (!p) return;
  currentAcrnModel = p;
  document.getElementById("acrn-rt-pcpus").value = p.rt_vm.pcpus.map((x) => x.pcpu_id).join(",");
  document.getElementById("acrn-svc-pcpus").value = p.service_vm.pcpus.map((x) => x.pcpu_id).join(",");
  if (p.hv.clos_masks.length >= 2) {
    document.getElementById("acrn-svc-clos").value = p.hv.clos_masks[0];
    document.getElementById("acrn-rt-clos").value = p.hv.clos_masks[1];
  }
  document.getElementById("acrn-max-cstate").value = p.hv.power_management.rtvm_max_cstate || "C1E";
  document.getElementById("acrn-iv-size").value = p.hv.ivshmem.size_mb || 2;
  document.getElementById("acrn-visual").innerHTML = `
    <div class="acrn-card">
      <strong>PRE_LAUNCHED_VM (${escapeHtml(p.rt_vm.name)})</strong><br/>
      pCPUs: ${p.rt_vm.pcpus.map((x) => x.pcpu_id).join(", ")} | LAPIC PT: ${p.rt_vm.lapic_passthrough}<br/>
      RAM HPA: ${escapeHtml(p.rt_vm.start_hpa)} (${p.rt_vm.size_hpa_mb} MB)<br/>
      VT-d PCI: ${p.rt_vm.pci_devs.length} devs
    </div>
    <div class="acrn-card">
      <strong>SERVICE_VM (${escapeHtml(p.service_vm.name)})</strong><br/>
      pCPUs: ${p.service_vm.pcpus.map((x) => x.pcpu_id).join(", ")}<br/>
      Storage: ${escapeHtml(data.default_storage_policy)}<br/>
      IVSHMEM: ${escapeHtml(p.hv.ivshmem.name)} (${p.hv.ivshmem.size_mb} MB)
    </div>`;
  const st = document.getElementById("acrn-status");
  st.className = "status-banner " + (p.valid ? "status-ok" : "status-err");
  st.textContent = p.valid ? `Profile ${p.profile_name} VALID` : `Errors: ${p.errors.join("; ")}`;
}

document.getElementById("btn-acrn-ref").onclick = () => loadAcrnProfiles(0);
document.getElementById("btn-acrn-vtd").onclick = () => loadAcrnProfiles(1);
document.getElementById("btn-acrn-build").onclick = async () => {
  try {
    const parseIds = (raw) => raw.split(",").map((s) => s.trim()).filter((s) => s !== "").map((s) => {
      const n = Number(s);
      if (!Number.isInteger(n) || n < 0) throw new Error(`Invalid pCPU id: ${s}`);
      return n;
    });
    const rtIds = parseIds(document.getElementById("acrn-rt-pcpus").value).map((id) => ({ pcpu_id: id, real_time_vcpu: true, clos: 1 }));
    const svcIds = parseIds(document.getElementById("acrn-svc-pcpus").value).map((id) => ({ pcpu_id: id, clos: 0 }));
    const baseRt = (currentAcrnModel && currentAcrnModel.rt_vm) || {};
    const baseSvc = (currentAcrnModel && currentAcrnModel.service_vm) || {};
    const res = await apiPost("/api/acrn/validate", {
      model: {
        require_vtd_pci: Boolean(currentAcrnModel && currentAcrnModel.require_vtd_pci),
        hv: {
          rdt_enabled: true,
          clos_masks: [document.getElementById("acrn-svc-clos").value, document.getElementById("acrn-rt-clos").value],
          power_management: {
            hwp_enabled: false,
            turbo_enabled: false,
            rtvm_fixed_pstate_locked: true,
            rtvm_max_cstate: document.getElementById("acrn-max-cstate").value,
            package_cstate_limit: "C0",
          },
          ivshmem: { enabled: true, name: "hv:/jana_ipc_shm", size_mb: Number(document.getElementById("acrn-iv-size").value) },
        },
        rt_vm: {
          name: baseRt.name || "JANA_RTOS",
          start_hpa: baseRt.start_hpa || "0x100000000",
          size_hpa_mb: baseRt.size_hpa_mb || 256,
          pcpus: rtIds,
          pci_devs: baseRt.pci_devs || [],
        },
        service_vm: {
          name: baseSvc.name || "ACRN_Service_VM",
          pcpus: svcIds,
          pci_devs: baseSvc.pci_devs || [],
        },
      },
    });
    const st = document.getElementById("acrn-status");
    st.className = "status-banner " + (res.valid ? "status-ok" : "status-err");
    st.textContent = res.valid ? "Generated ACRN XML VALID (validate_acrn_xml.py PASS)" : res.errors.join("; ");
    document.getElementById("acrn-xml-out").textContent = res.xml || "";
  } catch (err) {
    const st = document.getElementById("acrn-status");
    st.className = "status-banner status-err";
    st.textContent = err.message;
  }
};

/* ---------- TAB 3: Verification ---------- */
document.querySelectorAll("[data-verify]").forEach((btn) => {
  btn.addEventListener("click", async () => {
    const tool = btn.dataset.verify;
    const file = document.getElementById("wp-file-filter").value.trim() || null;
    const sum = document.getElementById("verify-summary");
    sum.className = "status-banner mt";
    sum.textContent = `Running ${tool}...`;
    try {
      const res = await apiPost("/api/verify/run", { tool, file });
      const ok = res.status === "PASS" || res.boundary_clean === true;
      sum.className = "status-banner mt " + (ok ? "status-ok" : "status-err");
      sum.textContent = `[${tool}] status=${res.status || (res.boundary_clean ? "CLEAN" : "VIOLATION")}`;
      const diags = res.diagnostics || [];
      document.getElementById("verify-diags").innerHTML = diags.length
        ? diags.map((d) => `<div class="diag-item diag-warn" data-file="${escapeHtml(d.file || "")}" data-line="${d.line || 1}">${escapeHtml(d.file || "")}:${d.line || 1} [${escapeHtml(d.source || tool)}] ${escapeHtml(d.message)}</div>`).join("")
        : '<div class="diag-item">0 diagnostics reported</div>';
      document.getElementById("verify-raw").textContent = JSON.stringify(res, null, 2);
    } catch (err) {
      sum.className = "status-banner mt status-err";
      sum.textContent = `[${tool}] ERROR: ${err.message}`;
    }
  });
});

document.getElementById("verify-diags").addEventListener("click", (e) => {
  const item = e.target.closest("[data-file]");
  if (item && item.dataset.file) {
    switchTab("sdd");
    openFile(item.dataset.file, Number(item.dataset.line || 1));
  }
});

document.getElementById("btn-export-public").onclick = async () => {
  const res = await apiPost("/api/export", { kind: "public" });
  document.getElementById("verify-raw").textContent = JSON.stringify(res, null, 2);
};
document.getElementById("btn-export-cert").onclick = async () => {
  const res = await apiPost("/api/export", { kind: "certification" });
  document.getElementById("verify-raw").textContent = JSON.stringify(res, null, 2);
};

/* ---------- TAB 4: TSP & Live HM ---------- */
const WIN_COLORS = ["#38bdf8", "#4ade80", "#fbbf24", "#c084fc", "#f472b6", "#fb7185", "#a3e635", "#2dd4bf"];

function renderTimeline(val) {
  const box = document.getElementById("tsp-timeline");
  const byCore = {};
  (val.timeline || []).forEach((w) => {
    byCore[w.core_id] = byCore[w.core_id] || [];
    byCore[w.core_id].push(w);
  });
  box.innerHTML = Object.keys(byCore)
    .map((cid) => {
      const wins = byCore[cid];
      const total = wins.reduce((acc, w) => acc + w.duration_ticks, 0) || 1;
      const bars = wins
        .map((w) => {
          const pct = (w.duration_ticks / total) * 100;
          const col = WIN_COLORS[w.partition_id % WIN_COLORS.length];
          return `<div class="tl-win" style="width:${pct}%;background:${col}">P${w.partition_id} (${w.duration_ticks}t)</div>`;
        })
        .join("");
      return `<div class="tl-row"><span class="tl-core">Core ${cid}</span><div class="tl-bar">${bars}</div></div>`;
    })
    .join("");
}

function renderHealthMonitor(hm) {
  const stMsg = document.getElementById("hm-status-msg");
  if (stMsg) {
    if (hm.ok === false) {
      stMsg.style.display = "block";
      stMsg.className = "status-banner status-err";
      stMsg.textContent = `HM operation returned status ${hm.status_code}: ${hm.status_message || "denied"}`;
    } else {
      stMsg.style.display = "none";
    }
  }
  const hb = hm.heartbeat || {};
  const hbBadge = document.getElementById("hm-hb-badge");
  hbBadge.textContent = `HB: ${hb.state || "ONLINE"} (seq=${hb.last_seq || 0}, missed=${hb.missed_ticks || 0}/${hb.timeout_ticks || 0}) | safe_mode=${hm.safe_mode}`;
  hbBadge.className = "tag " + (hb.state === "ONLINE" ? "pub" : "cert");

  const partsEl = document.getElementById("hm-parts-view");
  partsEl.innerHTML = (hm.parts || [])
    .map((p) => {
      const recBtn = p.state === "RESTARTING" || p.state === "STOPPED"
        ? `<button class="btn-xs" data-hm-recover="${p.partition_id}">Recover</button>`
        : "";
      return `<div class="diag-item" style="display:flex;justify-content:space-between;align-items:center">` +
        `<span>P${p.partition_id}: <strong>${escapeHtml(p.state)}</strong> | faults=${p.fault_count} | restarts=${p.restart_count} | last_rip=${escapeHtml(p.last_rip)}</span>` +
        `${recBtn}</div>`;
    })
    .join("");

  const presetSel = document.getElementById("hm-rip-preset");
  if (presetSel && (hm.elf_symbols || []).length && presetSel.options.length === 0) {
    presetSel.innerHTML = (hm.elf_symbols || [])
      .map((s) => `<option value="${escapeHtml(s.addr)}">${escapeHtml(s.symbol)} (${escapeHtml(s.addr)})</option>`)
      .join("");
  }

  const traceEl = document.getElementById("hm-view");
  traceEl.innerHTML = (hm.trace || [])
    .map((e) => {
      const dec = e.rip_decoded || {};
      const loc = dec.file ? `${dec.file}:${dec.line}` : "";
      const sym = dec.symbol ? `${dec.symbol}+0x${(dec.offset || 0).toString(16)}` : e.rip;
      return `<div class="diag-item" data-file="${escapeHtml(dec.file || "")}" data-line="${dec.line || 1}">` +
        `[seq=${e.seq} t=${e.tick}] P${e.partition_id} <strong>${escapeHtml(e.fault_class)}</strong> -&gt; ${escapeHtml(e.action)} ` +
        `| RIP=${escapeHtml(e.rip)} (${escapeHtml(sym)}${loc ? " @ " + escapeHtml(loc) : ""})</div>`;
    })
    .join("") || '<div class="diag-item">No faults recorded yet in kernel/hm.c trace ring.</div>';
}

async function loadTspAndViews() {
  const tsp = await apiGet("/api/tsp/default");
  document.getElementById("tsp-json").value = JSON.stringify(tsp.config, null, 2);
  renderTimeline(tsp.validation);
  document.getElementById("tsp-status").textContent = tsp.validation.valid ? "CAST-32A Valid" : tsp.validation.errors.join("; ");

  const mm = await apiGet("/api/memmap");
  document.getElementById("memmap-view").innerHTML =
    `<div class="diag-item">Protections: ${mm.hardware_protections.join(", ")} | ELF W^X: ${mm.kernel_elf_wx_valid}</div>` +
    mm.partitions
      .map((p) => `<div class="diag-item">P${p.partition_id} (${p.name}) PML4=${p.pml4_phys} | ${p.regions.map((r) => `${r.kind}:${r.perms}`).join(" ")}</div>`)
      .join("") +
    mm.static_slots.map((s) => `<div class="diag-item">Slot ${s.slot_id}: ${s.phys_base}..${s.phys_end} (1 MiB)</div>`).join("");

  const hm = await apiGet("/api/hm");
  renderHealthMonitor(hm);

  const dbg = await apiGet("/api/debug/status");
  document.getElementById("debug-out").textContent = JSON.stringify(dbg, null, 2);
}

document.getElementById("hm-parts-view").addEventListener("click", async (e) => {
  const btn = e.target.closest("[data-hm-recover]");
  if (!btn) return;
  const hm = await apiPost("/api/hm/recover", { part_id: Number(btn.dataset.hmRecover) });
  renderHealthMonitor(hm);
});

document.getElementById("hm-view").addEventListener("click", (e) => {
  const item = e.target.closest("[data-file]");
  if (item && item.dataset.file) {
    switchTab("sdd");
    openFile(item.dataset.file, Number(item.dataset.line || 1));
  }
});

document.getElementById("btn-hm-refresh").onclick = async () => renderHealthMonitor(await apiGet("/api/hm"));
document.getElementById("btn-hm-reset").onclick = async () => renderHealthMonitor(await apiPost("/api/hm/reset", {}));
document.getElementById("btn-hm-inject").onclick = async () => {
  const customRip = document.getElementById("hm-rip-custom").value.trim();
  const presetRip = document.getElementById("hm-rip-preset").value || "0x0";
  const hm = await apiPost("/api/hm/fault", {
    part_id: Number(document.getElementById("hm-fault-part").value),
    fault_class: document.getElementById("hm-fault-class").value,
    rip: customRip || presetRip,
    err_code: "0x2",
  });
  renderHealthMonitor(hm);
};
document.getElementById("btn-hm-hb-feed").onclick = async () => renderHealthMonitor(await apiPost("/api/hm/heartbeat", { action: "feed" }));
document.getElementById("btn-hm-hb-tick").onclick = async () => renderHealthMonitor(await apiPost("/api/hm/heartbeat", { action: "tick", linux_part_id: 1 }));
document.getElementById("btn-open-live-dbg").onclick = () => switchTab("debug");

document.getElementById("btn-tsp-validate").onclick = async () => {
  const st = document.getElementById("tsp-status");
  try {
    const cfg = JSON.parse(document.getElementById("tsp-json").value);
    const val = await apiPost("/api/tsp/validate", cfg);
    st.className = "status-banner mt-sm " + (val.valid ? "status-ok" : "status-err");
    st.textContent = val.valid ? "CAST-32A Mutual Exclusion & Power Slack VALID" : val.errors.join("; ");
    renderTimeline(val);
  } catch (err) {
    st.className = "status-banner mt-sm status-err";
    st.textContent = `Schedule validation error: ${err.message}`;
  }
};

document.getElementById("btn-run-qemu").onclick = async () => {
  document.getElementById("debug-out").textContent = "Running QEMU selftest...";
  const res = await apiPost("/api/debug/qemu", {});
  document.getElementById("debug-out").textContent = res.output || JSON.stringify(res, null, 2);
};

/* ---------- TAB 5: Shell & Deploy ---------- */
function renderSlots(slots) {
  document.getElementById("slot-table-view").innerHTML = (slots || [])
    .map((s) => `<div class="diag-item">Slot ${s.slot_id}: ${s.state} | base=${s.phys_base} | scrub=${s.scrub_count} | zero=${s.backing_all_zero}</div>`)
    .join("");
}

async function runShell(cmd, reset = false) {
  const res = await apiPost("/api/shell/exec", { cmd, reset });
  const term = document.getElementById("shell-transcript");
  if (!reset) {
    term.textContent += `jana(${res.op_mode})> ${cmd}\n${res.output}`;
  } else {
    term.textContent = `[JANA Ring 3 Maintenance Shell reset -> ${res.op_mode}]\n`;
  }
  term.scrollTop = term.scrollHeight;
  renderSlots(res.slots);
}

document.getElementById("btn-shell-send").onclick = () => {
  const inp = document.getElementById("shell-input");
  const cmd = inp.value.trim();
  if (cmd) runShell(cmd);
  inp.value = "";
};
document.getElementById("shell-input").addEventListener("keydown", (e) => {
  if (e.key === "Enter") {
    e.preventDefault();
    document.getElementById("btn-shell-send").click();
  }
});
document.getElementById("btn-shell-reset").onclick = () => runShell("", true);
document.querySelectorAll("[data-shell]").forEach((b) => {
  b.onclick = () => runShell(b.dataset.shell);
});

document.getElementById("btn-run-deploy").onclick = async () => {
  const slotId = Number(document.getElementById("deploy-slot-id").value);
  document.getElementById("deploy-out").textContent = `Building, signing, deploying, and scrubbing slot ${slotId}...`;
  const res = await apiPost("/api/deploy/run", { slot_id: slotId });
  document.getElementById("deploy-out").textContent = JSON.stringify(res, null, 2);
};

document.getElementById("btn-run-ipc").onclick = async () => {
  const msg = document.getElementById("ipc-msg-input").value;
  const res = await apiPost("/api/ipc/exchange", { message: msg });
  document.getElementById("ipc-out").textContent = JSON.stringify(res, null, 2);
};

/* ---------- QEMU LIVE E2E (M8) ---------- */
function renderQemuLiveStatus(st) {
  const badge = document.getElementById("qemu-live-badge");
  if (!badge) return;
  if (st && st.running) {
    badge.textContent = `RUNNING | SMP=${st.smp} | vUART:${st.vuart_port} | GDB:${st.gdb_remote}`;
    badge.className = "badge ok";
  } else {
    badge.textContent = "STOPPED";
    badge.className = "badge";
  }
}

document.getElementById("btn-ql-start").onclick = async () => {
  document.getElementById("ql-out").textContent = "Starting live QEMU (-smp 2 + IVSHMEM BAR2 + vUART + GDB)...";
  const st = await apiPost("/api/qemu/live/start", { smp: 2 });
  renderQemuLiveStatus(st);
  document.getElementById("ql-transcript").textContent = st.boot_log || "";
  document.getElementById("ql-out").textContent = JSON.stringify(st, null, 2);
  refreshLiveTelemetryBoard().catch(() => {});
};
document.getElementById("btn-ql-stop").onclick = async () => {
  const st = await apiPost("/api/qemu/live/stop", {});
  renderQemuLiveStatus(st);
  document.getElementById("ql-out").textContent = JSON.stringify(st, null, 2);
  refreshLiveTelemetryBoard().catch(() => {});
};
document.getElementById("btn-ql-send").onclick = async () => {
  const inp = document.getElementById("ql-cmd-input");
  const cmd = inp.value.trim() || "status";
  const res = await apiPost("/api/qemu/live/shell", { cmd });
  const term = document.getElementById("ql-transcript");
  term.textContent += `\njana> ${cmd}\n${res.output || ""}\n`;
  term.scrollTop = term.scrollHeight;
  inp.value = "";
};
document.getElementById("btn-ql-ipc").onclick = async () => {
  const msg = document.getElementById("ql-ipc-input").value.trim() || "JANA_QEMU_PING";
  const res = await apiPost("/api/qemu/live/ivshmem", { message: msg });
  document.getElementById("ql-out").textContent = JSON.stringify(res, null, 2);
};
document.getElementById("btn-ql-deploy").onclick = async () => {
  document.getElementById("ql-out").textContent = "Uploading ELF64 via IVSHMEM mailbox & executing in Ring 3 PML4...";
  const res = await apiPost("/api/qemu/live/deploy", { slot_id: 0 });
  document.getElementById("ql-out").textContent = JSON.stringify(res, null, 2);
};
document.getElementById("btn-ql-gdb").onclick = async () => {
  const res = await apiPost("/api/qemu/live/gdb-probe", {});
  document.getElementById("ql-out").textContent = JSON.stringify(res, null, 2);
};

/* ---------- M9: Ring 3 SDK (libjana-posix) & 1-Click Pipeline ---------- */
function renderSdkTimeline(entries) {
  const box = document.getElementById("sdk-timeline-view");
  if (!box) return;
  if (!entries || !entries.length) {
    box.innerHTML = `<div class="diag-item">No RDTSC timeline samples captured yet.</div>`;
    return;
  }
  box.innerHTML = entries
    .map(
      (e) =>
        `<div class="diag-item">slot=${e.slot_id} | steps=${e.steps} | yields=${e.yields} | preempts=${e.preempts} | tsc_delta=${e.tsc_delta} cycles | hb=${e.hb_word}</div>`
    )
    .join("");
}

document.getElementById("btn-sdk-build").onclick = async () => {
  const app = document.getElementById("sdk-app-select").value;
  const slotId = Number(document.getElementById("sdk-slot-id").value);
  document.getElementById("sdk-out").textContent = `Building & signing ${app} (libjana-posix.a) for slot ${slotId}...`;
  const res = await apiPost("/api/sdk/build", { app, slot_id: slotId });
  document.getElementById("sdk-out").textContent = JSON.stringify(res, null, 2);
};

document.getElementById("btn-sdk-oneclick").onclick = async () => {
  const app = document.getElementById("sdk-app-select").value;
  const slotId = Number(document.getElementById("sdk-slot-id").value);
  document.getElementById("sdk-out").textContent = `Running 1-click pipeline for ${app} on slot ${slotId} (Build -> Check -> Sign -> Live QEMU -> RDTSC)...`;
  const res = await apiPost("/api/sdk/one-click", { app, slot_id: slotId, keep_qemu_running: true });
  renderSdkTimeline(res.timeline || []);
  if (res.telemetry) {
    renderSlotTelemetryBoard(res.telemetry);
  } else if (res.rdtsc_stats || res.rdtsc_svg) {
    renderRdtscVisualizer(res.rdtsc_stats, res.rdtsc_svg, res.timeline || []);
  }
  document.getElementById("sdk-out").textContent = JSON.stringify(res, null, 2);
};

document.getElementById("btn-sdk-isolation").onclick = async () => {
  const probe = document.getElementById("sdk-probe-select").value;
  document.getElementById("sdk-out").textContent = `Running live multi-slot #PF isolation proof (Slot 0 pid_controller + Slot 1 ${probe})...`;
  const res = await apiPost("/api/sdk/isolation-proof", { probe, keep_qemu_running: true });
  document.getElementById("sdk-out").textContent = JSON.stringify(res, null, 2);
  refreshLiveTelemetryBoard().catch(() => {});
};

document.getElementById("btn-sdk-custom-run").onclick = async () => {
  const slotId = Number(document.getElementById("sdk-slot-id").value);
  const src = document.getElementById("code-editor").value || "";
  document.getElementById("sdk-out").textContent = `Compiling & running active editor C file in live QEMU slot ${slotId}...`;
  const res = await apiPost("/api/sdk/custom-run", {
    app_name: "editor_custom_app",
    source_code: src,
    slot_id: slotId,
    keep_qemu_running: true,
  });
  renderSdkTimeline(res.timeline || []);
  if (res.telemetry) {
    renderSlotTelemetryBoard(res.telemetry);
  } else if (res.rdtsc_stats || res.rdtsc_svg) {
    renderRdtscVisualizer(res.rdtsc_stats, res.rdtsc_svg, res.timeline || []);
  }
  document.getElementById("sdk-out").textContent = JSON.stringify(res, null, 2);
};

/* ---------- M14: JANA Studio v4 (Ring 3 App Wizard, RDTSC Jitter SVG, Multi-Slot 0..3 Board, Session Report) ---------- */
let telemPollTimer = null;
let telemPollInFlight = false;

function setWizardBanner(msg, ok = null) {
  const el = document.getElementById("wiz-status-banner");
  if (!el) return;
  el.className = "status-banner mt-sm" + (ok === true ? " status-ok" : ok === false ? " status-err" : "");
  el.textContent = msg;
}

function getWizardFormValues() {
  return {
    app_name: (document.getElementById("wiz-app-name").value || "my_rt_app").trim(),
    template: document.getElementById("wiz-template").value || "periodic_heartbeat",
    slot_id: Number(document.getElementById("wiz-slot-id").value || 0),
    hb_tag: (document.getElementById("wiz-hb-tag").value || "").trim() || null,
    run_lint: Boolean(document.getElementById("wiz-run-lint").checked),
  };
}

function loadVirtualSourceIntoEditor(virtualPath, sourceCode) {
  currentFile = virtualPath;
  currentContent = sourceCode || "";
  savedContent = "";
  currentLang = "c";
  setDirty(true);
  hideAutocomplete();
  document.getElementById("editor-hover-box").style.display = "none";
  document.getElementById("editor-title").textContent = `${virtualPath} (unsaved wizard buffer)`;
  document.getElementById("editor-lang").textContent = "c (wizard Ring 3)";
  document.getElementById("code-editor").value = currentContent;
  document.getElementById("code-container").classList.add("editing");
  document.getElementById("btn-toggle-edit").textContent = "View Highlighted";
  document.getElementById("code-highlight").innerHTML = highlightCode(currentContent, "c", null);
  updateCursorLabel();
}

function renderRdtscVisualizer(stats, svgHtml, entries) {
  const st = stats || {};
  const setTxt = (id, v) => {
    const el = document.getElementById(id);
    if (el) el.textContent = String(v ?? 0);
  };
  setTxt("kpi-rdtsc-count", st.count ?? 0);
  setTxt("kpi-rdtsc-min", st.min_cycles ?? 0);
  setTxt("kpi-rdtsc-avg", st.avg_cycles ?? 0);
  setTxt("kpi-rdtsc-p50", st.p50_cycles ?? 0);
  setTxt("kpi-rdtsc-p99", st.p99_cycles ?? 0);
  setTxt("kpi-rdtsc-max", st.max_cycles ?? 0);
  setTxt("kpi-rdtsc-jitter", st.jitter_cycles ?? 0);

  const svgBox = document.getElementById("rdtsc-jitter-svg");
  if (svgBox && typeof svgHtml === "string") {
    svgBox.innerHTML = svgHtml;
  }
  if (Array.isArray(entries)) {
    renderSdkTimeline(entries);
  }
}

function renderSlotTelemetryBoard(snap) {
  if (!snap) return;
  const grid = document.getElementById("slot-board-grid");
  const banner = document.getElementById("telem-global-banner");
  const hmBadge = document.getElementById("telem-hm-global");
  const hm = snap.hm || {};
  const lm = snap.live_metrics || {};
  const q = snap.qemu || {};

  if (hmBadge) {
    hmBadge.textContent = `HM: ${hm.hb_state_name || "OFFLINE"} | safe_mode=${hm.safe_mode ? "ON" : "OFF"}`;
    hmBadge.className = "tag " + (!snap.running ? "" : hm.safe_mode ? "cert" : "pub");
  }
  if (banner) {
    if (snap.running) {
      banner.className = "status-banner mb-sm status-ok";
      banner.textContent =
        `QEMU LIVE RUNNING (SMP=${q.smp ?? 2}, online=${lm.smp_online ?? "-"}, ap1_ticks=${lm.ap1_ticks ?? "-"}, ` +
        `ivshmem=${lm.ivshmem || "OFF"}) · Captured ${snap.captured_at_utc || ""}`;
    } else {
      banner.className = "status-banner mb-sm";
      banner.textContent = "QEMU Live stopped — start QEMU Live or run a Ring 3 app (1-Click / Wizard) to stream Slots 0..3.";
    }
  }

  if (grid) {
    const slots = snap.slots || [];
    grid.innerHTML = slots
      .map((s) => {
        const faultCls = s.faulted ? "slot-faulted" : "";
        const stTagCls = s.faulted ? "cert" : s.state_name === "RUNNING" ? "running" : s.state_name === "INSTALLED" ? "brk" : "";
        const hmCls = s.hm_state_name === "HEALTHY" ? "pub" : s.hm_state_name === "OFFLINE" ? "" : "cert";
        const tagBadge = s.hb_tag ? ` <span class="tag boost">${escapeHtml(s.hb_tag)}</span>` : "";
        const faultFlagBadge = s.faulted ? '<span class="tag cert">FAULTED</span>' : '<span class="tag pub">OK</span>';
        return (
          `<div class="slot-card ${faultCls}" id="slot-card-${s.slot_id}" style="border-top-color:${escapeHtml(s.color || "#38bdf8")}">` +
          `<div class="slot-card-hdr">` +
          `<span><span class="slot-dot" style="background:${escapeHtml(s.color || "#38bdf8")}"></span><strong>Slot ${s.slot_id}</strong></span>` +
          `<span class="tag ${stTagCls}">${escapeHtml(s.state_name || "EMPTY")}</span>` +
          `</div>` +
          `<div class="slot-kv-grid">` +
          `<div class="slot-kv"><span>steps</span><strong>${s.steps}</strong></div>` +
          `<div class="slot-kv"><span>yields</span><strong>${s.yields}</strong></div>` +
          `<div class="slot-kv"><span>preempts</span><strong>${s.preempts}</strong></div>` +
          `<div class="slot-kv"><span>faults</span><strong>${s.faults}</strong></div>` +
          `<div class="slot-kv"><span>faulted</span>${faultFlagBadge}</div>` +
          `<div class="slot-kv"><span>exited</span><strong>${s.exited ? "YES" : "NO"}</strong></div>` +
          `</div>` +
          `<div class="slot-hb-line" title="Heartbeat word">hb=${escapeHtml(s.hb || "0x0")}${tagBadge}</div>` +
          `<div class="slot-hm-line">` +
          `<span>Health Monitor</span>` +
          `<span class="tag ${hmCls}">${escapeHtml(s.hm_state_name || "OFFLINE")} (f=${s.hm_faults ?? 0})</span>` +
          `</div>` +
          `</div>`
        );
      })
      .join("");
  }

  renderRdtscVisualizer(snap.rdtsc_stats, snap.rdtsc_svg, snap.timeline);
  if (snap.qemu) {
    renderQemuLiveStatus(snap.qemu);
  }
}

async function refreshLiveTelemetryBoard() {
  const snap = await apiGet("/api/qemu/live/telemetry");
  renderSlotTelemetryBoard(snap);
  return snap;
}

document.getElementById("btn-wiz-generate").onclick = async () => {
  const cfg = getWizardFormValues();
  setWizardBanner(`Generating ${cfg.app_name} (${cfg.template}) and checking MISRA + clang-tidy...`);
  try {
    const res = await apiPost("/api/studio/wizard/generate", {
      ...cfg,
      save_to_disk: false,
    });
    const lintOk = !res.lint || res.lint.ok;
    setWizardBanner(
      `Generated ${res.virtual_path} (in-memory, saved_to_disk=false) | MISRA+clang-tidy=${lintOk ? "PASS" : "FAIL"} | hb_prefix=${res.hb_prefix_hex}`,
      lintOk
    );
    document.getElementById("wiz-out").textContent =
      `// ${res.virtual_path} (in-memory preview; sdk/examples/ untouched)\n` +
      `// lint: ${JSON.stringify(res.lint)}\n\n` +
      (res.source_code || "");
  } catch (err) {
    setWizardBanner(`Wizard error: ${err.message}`, false);
  }
};

document.getElementById("btn-wiz-load-editor").onclick = async () => {
  const cfg = getWizardFormValues();
  setWizardBanner(`Generating ${cfg.app_name} (${cfg.template}) for SDD Editor...`);
  try {
    const res = await apiPost("/api/studio/wizard/generate", {
      ...cfg,
      save_to_disk: false,
    });
    loadVirtualSourceIntoEditor(res.virtual_path, res.source_code);
    const sdkSlotInp = document.getElementById("sdk-slot-id");
    if (sdkSlotInp) sdkSlotInp.value = String(res.slot_id);
    const lintOk = !res.lint || res.lint.ok;
    setWizardBanner(
      `Loaded ${res.virtual_path} into SDD Editor (unsaved buffer; sdk/examples/ untouched) | lint=${lintOk ? "PASS" : "FAIL"}`,
      lintOk
    );
    document.getElementById("wiz-out").textContent = JSON.stringify(
      {
        app_name: res.app_name,
        template: res.template,
        slot_id: res.slot_id,
        virtual_path: res.virtual_path,
        saved_to_disk: res.saved_to_disk,
        hb_prefix_hex: res.hb_prefix_hex,
        lint: res.lint,
      },
      null,
      2
    );
    switchTab("sdd");
  } catch (err) {
    setWizardBanner(`Wizard load error: ${err.message}`, false);
  }
};

document.getElementById("btn-wiz-run").onclick = async () => {
  const cfg = getWizardFormValues();
  setWizardBanner(`1-Click Wizard running ${cfg.app_name} (${cfg.template}) on Slot ${cfg.slot_id} in Live QEMU...`);
  document.getElementById("wiz-out").textContent =
    `Generating -> MISRA/clang-tidy Lint -> Build -> Sign -> Live QEMU Slot ${cfg.slot_id} -> RDTSC Jitter...`;
  try {
    const res = await apiPost("/api/studio/wizard/run", {
      ...cfg,
      keep_qemu_running: true,
    });
    if (res.telemetry) {
      renderSlotTelemetryBoard(res.telemetry);
    }
    const passed = Boolean(res.passed);
    setWizardBanner(
      `Wizard 1-Click ${passed ? "PASS" : "FAIL"} | app=${res.app_name} | slot=${res.slot_id} | ` +
      `saved_to_disk=${res.saved_to_disk} | samples=${(res.rdtsc_stats || {}).count ?? 0} | jitter=${(res.rdtsc_stats || {}).jitter_cycles ?? 0} cyc`,
      passed
    );
    document.getElementById("wiz-out").textContent = JSON.stringify(
      {
        ok: res.ok,
        passed: res.passed,
        app_name: res.app_name,
        template: res.template,
        slot_id: res.slot_id,
        saved_to_disk: res.saved_to_disk,
        lint: res.lint,
        slot_metrics: res.slot_metrics,
        rdtsc_stats: res.rdtsc_stats,
      },
      null,
      2
    );
  } catch (err) {
    setWizardBanner(`Wizard run error: ${err.message}`, false);
    document.getElementById("wiz-out").textContent = `Error: ${err.message}`;
  }
};

document.getElementById("btn-rdtsc-refresh").onclick = () => {
  refreshLiveTelemetryBoard().catch((err) => {
    setWizardBanner(`RDTSC refresh error: ${err.message}`, false);
  });
};

document.getElementById("btn-telem-refresh").onclick = () => {
  refreshLiveTelemetryBoard().catch((err) => {
    const b = document.getElementById("telem-global-banner");
    if (b) {
      b.className = "status-banner mb-sm status-err";
      b.textContent = `Telemetry refresh error: ${err.message}`;
    }
  });
};

function stopTelemetryAutoPoll() {
  if (telemPollTimer) {
    clearTimeout(telemPollTimer);
    telemPollTimer = null;
  }
}

function scheduleTelemetryAutoPoll() {
  stopTelemetryAutoPoll();
  const chk = document.getElementById("chk-telem-poll");
  if (!chk || !chk.checked) return;
  telemPollTimer = setTimeout(async () => {
    telemPollTimer = null;
    if (!chk.checked) return;
    if (!telemPollInFlight) {
      telemPollInFlight = true;
      try {
        await refreshLiveTelemetryBoard();
      } catch (_) {
        // Keep auto-poll alive on transient errors
      } finally {
        telemPollInFlight = false;
      }
    }
    if (chk.checked) scheduleTelemetryAutoPoll();
  }, 1500);
}

document.getElementById("chk-telem-poll").addEventListener("change", (e) => {
  stopTelemetryAutoPoll();
  if (e.target.checked) {
    if (!telemPollInFlight) {
      telemPollInFlight = true;
      refreshLiveTelemetryBoard()
        .catch(() => {})
        .finally(() => {
          telemPollInFlight = false;
          if (e.target.checked) scheduleTelemetryAutoPoll();
        });
    } else {
      scheduleTelemetryAutoPoll();
    }
  }
});

document.getElementById("btn-export-session-report").onclick = async () => {
  const preview = document.getElementById("session-report-preview");
  try {
    const report = await apiGet("/api/studio/session-report?include_svg=0");
    const jsonText = JSON.stringify(report, null, 2);
    if (preview) {
      preview.style.display = "block";
      preview.textContent = jsonText;
    }
    const blob = new Blob([jsonText + "\n"], { type: "application/json;charset=utf-8" });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = `jana-studio-session-report-${Date.now()}.json`;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  } catch (err) {
    if (preview) {
      preview.style.display = "block";
      preview.textContent = `Export error: ${err.message}`;
    }
  }
};

/* ---------- TAB 6: LIVE DEBUGGER v3 (EXEC CONTROL, THREADS, QUEUES, WATCHPOINTS, SSE) ---------- */

function formatMemoryDump(memObj) {
  if (!memObj || !memObj.rows) return "No memory data";
  return memObj.rows
    .map((r) => {
      const b = r.bytes || [];
      const hexLeft = b.slice(0, 8).map((x) => x.toString(16).padStart(2, "0")).join(" ");
      const hexRight = b.slice(8, 16).map((x) => x.toString(16).padStart(2, "0")).join(" ");
      const pad = (hexLeft + "  " + hexRight).padEnd(49, " ");
      return `${r.addr}  ${pad} |${r.ascii}|`;
    })
    .join("\n");
}

function fmtCompactNum(v) {
  const av = Math.abs(v);
  if (av >= 1e12) return v.toExponential(1);
  if (av >= 1e6) return (v / 1e6).toFixed(1) + "M";
  if (av >= 1e4) return (v / 1e3).toFixed(1) + "k";
  return String(v);
}

function renderArraySvg(arr) {
  const box = document.getElementById("dbg-array-svg");
  const elems = arr.elements || [];
  if (!elems.length) {
    box.innerHTML = "";
    return;
  }
  const vals = elems.map((el) => Number(el.numeric || 0));
  const rawMin = Math.min(...vals);
  const rawMax = Math.max(...vals);
  let minVal = Math.min(0, rawMin);
  let maxVal = Math.max(1, rawMax);
  if (rawMin > 0 && rawMax > rawMin && (rawMax - rawMin) < rawMax * 0.25) {
    minVal = rawMin - Math.max(1, (rawMax - rawMin) * 0.15);
    maxVal = rawMax;
  }
  const span = maxVal - minVal || 1;
  const maxLbl = fmtCompactNum(Math.round(maxVal));
  const minLbl = fmtCompactNum(Math.round(minVal));
  const padL = Math.max(40, Math.max(maxLbl.length, minLbl.length) * 7 + 8);
  const w = 520;
  const h = 110;
  const padB = 18;
  const chartW = w - padL - 10;
  const chartH = h - padB - 10;
  const barW = Math.max(6, Math.floor(chartW / vals.length) - 4);
  const bars = vals
    .map((v, i) => {
      const x = padL + i * (chartW / vals.length) + 2;
      const barH = Math.max(2, ((v - minVal) / span) * chartH);
      const y = 10 + (chartH - barH);
      const col = v < 0 ? "#fb7185" : "#38bdf8";
      return `<rect x="${x.toFixed(1)}" y="${y.toFixed(1)}" width="${barW}" height="${barH.toFixed(1)}" fill="${col}" rx="2">` +
        `<title>[${i}] = ${v}</title></rect>` +
        `<text x="${(x + barW / 2).toFixed(1)}" y="${h - 4}" fill="#94a3b8" font-size="9" text-anchor="middle">${i}</text>`;
    })
    .join("");
  box.innerHTML =
    `<svg viewBox="0 0 ${w} ${h}" xmlns="http://www.w3.org/2000/svg">` +
    `<line x1="${padL}" y1="10" x2="${padL}" y2="${10 + chartH}" stroke="#334155" />` +
    `<line x1="${padL}" y1="${10 + chartH}" x2="${w - 8}" y2="${10 + chartH}" stroke="#334155" />` +
    `<text x="2" y="16" fill="#94a3b8" font-size="9">${escapeHtml(maxLbl)}</text>` +
    `<text x="2" y="${10 + chartH}" fill="#94a3b8" font-size="9">${escapeHtml(minLbl)}</text>` +
    bars +
    `</svg>`;
}

function getActiveEditExpr() {
  const act = document.activeElement;
  if (!act) return null;
  return act.getAttribute("data-var-inp") || act.getAttribute("data-arr-inp") || null;
}

function renderSelectedArray() {
  if (!currentDebugState || !(currentDebugState.arrays || []).length) return;
  const sel = document.getElementById("dbg-array-select");
  const idx = Math.max(0, Number(sel.value || 0));
  const arr = currentDebugState.arrays[idx] || currentDebugState.arrays[0];
  document.getElementById("dbg-array-meta").textContent =
    `${arr.name} | C type: ${arr.c_type} | sizeof=${arr.size_bytes}B (elem=${arr.elem_size}B x ${arr.length}) | base=${arr.base_addr}`;

  renderArraySvg(arr);

  if (getActiveEditExpr()) return;
  const thead = document.getElementById("dbg-array-thead");
  const tbody = document.getElementById("dbg-array-tbody");
  if (!arr.is_struct_array) {
    thead.innerHTML = "<tr><th>[i]</th><th>Element Addr</th><th>Type</th><th>Dec / Hex</th><th>Inline Edit</th></tr>";
    tbody.innerHTML = (arr.elements || [])
      .map((el) => {
        const editCell = arr.mutable
          ? `<input class="dbg-edit-inp" data-arr-inp="${escapeHtml(el.expr)}" value="${escapeHtml(el.value_dec)}" /> ` +
            `<button class="btn-xs" data-write-expr="${escapeHtml(el.expr)}">Set</button>`
          : '<span class="tag">RO</span>';
        return `<tr><td>[${el.index}]</td><td>${escapeHtml(el.addr)}</td><td>${escapeHtml(arr.elem_type)}</td>` +
          `<td>${escapeHtml(el.value_dec)} <span style="color:#94a3b8">(${escapeHtml(el.value_hex)})</span></td><td>${editCell}</td></tr>`;
      })
      .join("");
  } else {
    thead.innerHTML = "<tr><th>[i]</th><th>Element Addr</th><th>Fields (Name : Type = Value &amp; Inline Edit)</th></tr>";
    tbody.innerHTML = (arr.elements || [])
      .map((el) => {
        const flds = (el.fields || [])
          .map((f) => {
            const ed = f.mutable
              ? `<input class="dbg-edit-inp" data-arr-inp="${escapeHtml(f.expr)}" value="${escapeHtml(f.value_dec)}" />` +
                `<button class="btn-xs" data-write-expr="${escapeHtml(f.expr)}">Set</button>`
              : `<span>${escapeHtml(f.value_dec)} (${escapeHtml(f.value_hex)})</span>`;
            return `<div style="margin-bottom:2px"><strong>.${escapeHtml(f.field)}</strong> <span style="color:#94a3b8">(${escapeHtml(f.c_type)}, ${f.size_bytes}B @ ${escapeHtml(f.addr)})</span> = ${ed}</div>`;
          })
          .join("");
        return `<tr><td>[${el.index}]</td><td>${escapeHtml(el.addr)}</td><td>${flds}</td></tr>`;
      })
      .join("");
  }
}

function renderVariablesTable() {
  if (!currentDebugState || getActiveEditExpr()) return;
  const q = (document.getElementById("dbg-var-filter").value || "").trim().toLowerCase();
  const tbody = document.getElementById("dbg-var-tbody");
  tbody.innerHTML = (currentDebugState.variables || [])
    .filter((v) => !q || v.name.toLowerCase().includes(q) || v.c_type.toLowerCase().includes(q))
    .map((v) => {
      const editHtml = v.mutable
        ? `<input class="dbg-edit-inp" data-var-inp="${escapeHtml(v.name)}" value="${escapeHtml(v.value_dec)}" /> ` +
          `<button class="btn-xs" data-write-expr="${escapeHtml(v.name)}">Write</button>`
        : '<span class="tag">RO / struct</span>';
      return `<tr>` +
        `<td>${escapeHtml(v.name)}</td>` +
        `<td><span style="color:#c084fc">${escapeHtml(v.c_type)}</span></td>` +
        `<td>${v.size_bytes} B</td>` +
        `<td>${escapeHtml(v.addr)}</td>` +
        `<td>${escapeHtml(v.value_dec)}<br/><span style="color:#94a3b8">${escapeHtml(v.value_hex)}</span></td>` +
        `<td>${editHtml}</td>` +
        `</tr>`;
    })
    .join("");
}

function renderThreadsPane(st) {
  const th = st.threads || {};
  document.getElementById("dbg-threads-meta").textContent =
    `Partition ${th.partition_id ?? 0} · Selected TID ${th.selected_tid ?? 0} · Threads=${th.thread_count ?? 0}`;

  document.getElementById("dbg-threads-tbody").innerHTML = (th.threads || [])
    .map((t) => {
      const stCls = t.state === "READY" ? "pub" : t.state === "BLOCKED" ? "cert" : "";
      const boostTag = t.boosted ? ` <span class="tag boost">PRIO_PROTECT &uarr;</span>` : "";
      const runTag = t.running_selected ? `<span class="tag running">SELECTED</span>` : `<span class="tag">QUEUED</span>`;
      return `<tr>` +
        `<td>T${t.tid}</td>` +
        `<td><strong>${escapeHtml(t.name)}</strong></td>` +
        `<td><span class="tag ${stCls}">${escapeHtml(t.state)}</span></td>` +
        `<td>${t.base_priority}</td>` +
        `<td><strong>${t.effective_priority}</strong>${boostTag}</td>` +
        `<td>${t.held_mutex_count}</td>` +
        `<td>${runTag}</td>` +
        `</tr>`;
    })
    .join("") || '<tr><td colspan="7">No POSIX threads initialized.</td></tr>';

  document.getElementById("dbg-mutexes-tbody").innerHTML = (th.mutexes || [])
    .map((m) => {
      const selTid = Number((document.getElementById("dbg-mtx-tid") || {}).value || 1);
      const btn = m.locked
        ? `<button class="btn-xs" data-mtx-op="unlock_mutex" data-mtx-id="${m.mid}" data-mtx-tid="${m.owner_tid}">Unlock (T${m.owner_tid})</button>`
        : `<button class="btn-xs" data-mtx-op="lock_mutex" data-mtx-id="${m.mid}" data-mtx-tid="${selTid}">Lock as T${selTid}</button>`;
      return `<tr>` +
        `<td>M${m.mid} (${escapeHtml(m.name)})</td>` +
        `<td>${escapeHtml(m.protocol)}<br/><span style="color:#94a3b8">ceil=${m.prioceiling}</span></td>` +
        `<td>${m.locked ? `<span class="tag brk">LOCKED T${m.owner_tid}</span>` : `<span class="tag pub">FREE</span>`}</td>` +
        `<td>${btn}</td>` +
        `</tr>`;
    })
    .join("") || '<tr><td colspan="4">No mutexes.</td></tr>';

  document.getElementById("dbg-sems-tbody").innerHTML = (th.semaphores || [])
    .map((s) =>
      `<tr>` +
      `<td>S${s.sid}</td>` +
      `<td>${escapeHtml(s.name)}</td>` +
      `<td><strong>${s.value}</strong> / ${s.max_value}</td>` +
      `<td><button class="btn-xs" data-sem-op="sem_post" data-sem-id="${s.sid}">+ Post</button> ` +
      `<button class="btn-xs" data-sem-op="sem_trywait" data-sem-id="${s.sid}">- Wait</button></td>` +
      `</tr>`
    )
    .join("") || '<tr><td colspan="4">No semaphores.</td></tr>';
}

function renderQueuesPane(st) {
  const q = st.queues || {};
  const cards = [];

  (q.mq || []).forEach((mq) => {
    const pct = mq.maxmsg ? Math.round((mq.used / mq.maxmsg) * 100) : 0;
    const msgRows = (mq.messages || [])
      .map((m) => `<div class="q-msg-row">[#${m.slot} p=${m.prio} ${m.len}B] "${escapeHtml(m.ascii)}" <span style="color:#64748b">${escapeHtml(m.hex)}</span></div>`)
      .join("") || '<div class="q-msg-row" style="color:#64748b">(empty queue)</div>';
    cards.push(
      `<div class="q-card">` +
      `<div class="q-card-hdr"><span>MQ ${escapeHtml(mq.name)} (fd=${mq.mqdes})</span><span class="tag">${mq.used}/${mq.maxmsg}</span></div>` +
      `<div class="q-bar"><div class="q-bar-fill" style="width:${pct}%"></div></div>` +
      `<div style="color:#94a3b8;margin-bottom:4px">head=${mq.head} tail=${mq.tail} msgsize=${mq.msgsize}B</div>` +
      msgRows +
      `</div>`
    );
  });

  if (q.spsc && q.spsc.capacity) {
    const sp = q.spsc;
    const pct = Math.round(((sp.used || 0) / sp.capacity) * 100);
    const msgRows = (sp.messages || [])
      .slice(-4)
      .map((m) => `<div class="q-msg-row">[#${m.slot}] P${m.src_part}&rarr;P${m.dst_part} tag=${m.tag} val=${m.payload}</div>`)
      .join("") || '<div class="q-msg-row" style="color:#64748b">(empty ring)</div>';
    cards.push(
      `<div class="q-card">` +
      `<div class="q-card-hdr"><span>SPSC Ring (C${sp.producer_core}&rarr;C${sp.consumer_core})</span><span class="tag pub">${sp.used}/${sp.capacity}</span></div>` +
      `<div class="q-bar"><div class="q-bar-fill" style="width:${pct}%"></div></div>` +
      `<div style="color:#94a3b8;margin-bottom:4px">head=${sp.head} tail=${sp.tail} (lock-free 64B)</div>` +
      msgRows +
      `</div>`
    );
  }

  if (q.ivshmem && q.ivshmem.capacity) {
    const iv = q.ivshmem;
    const pct = Math.round(((iv.r2l_used || 0) / iv.capacity) * 100);
    const r2lRows = (iv.r2l_messages || [])
      .slice(-3)
      .map((m) => `<div class="q-msg-row">R&rarr;L [seq=${m.seq}] "${escapeHtml(m.text)}"</div>`)
      .join("");
    const l2rRows = (iv.l2r_messages || [])
      .slice(-2)
      .map((m) => `<div class="q-msg-row">L&rarr;R [seq=${m.seq}] "${escapeHtml(m.text)}"</div>`)
      .join("");
    cards.push(
      `<div class="q-card">` +
      `<div class="q-card-hdr"><span>IVSHMEM Wire (${escapeHtml(iv.magic)})</span><span class="tag pub">R2L ${iv.r2l_used} | L2R ${iv.l2r_used}</span></div>` +
      `<div class="q-bar"><div class="q-bar-fill" style="width:${pct}%"></div></div>` +
      `<div style="color:#94a3b8;margin-bottom:4px">rtos_hb=${iv.rtos_heartbeat} linux_hb=${iv.linux_heartbeat}</div>` +
      (r2lRows + l2rRows || '<div class="q-msg-row" style="color:#64748b">(idle)</div>') +
      `</div>`
    );
  }

  document.getElementById("dbg-queues-cards").innerHTML = cards.join("") || '<div class="diag-item">No active queues.</div>';

  document.getElementById("dbg-shm-list").innerHTML = (q.shm || [])
    .map((s) => `<div class="diag-item">fd=${s.fd} <strong>${escapeHtml(s.name)}</strong> @ ${escapeHtml(s.phys_base)} (${s.size_bytes}B, maps=${s.map_count})</div>`)
    .join("") || '<div class="diag-item">No SHM regions mapped.</div>';

  document.getElementById("dbg-caps-list").innerHTML = (q.ipc_caps || [])
    .map((c) => `<div class="diag-item">CH#${c.channel_id}: P${c.sender_partition} &rarr; P${c.receiver_partition} <span class="tag pub">${escapeHtml(c.rights)}</span></div>`)
    .join("") || '<div class="diag-item">No IPC capabilities.</div>';
}

function renderTimelinePane(st) {
  const tl = st.timeline || [];
  document.getElementById("dbg-timeline-tbody").innerHTML = tl
    .slice()
    .reverse()
    .map(
      (e) =>
        `<tr><td>#${e.seq}</td><td>${e.tick}</td><td>C${e.core}/P${e.partition}</td>` +
        `<td><span class="tag">${escapeHtml(e.event)}</span></td>` +
        `<td>${escapeHtml(e.func)}()</td><td>${escapeHtml(e.detail)}</td></tr>`
    )
    .join("");
}

function renderDebugActiveSubpane(st) {
  if (activeDbgSubtab === "threads") {
    renderThreadsPane(st);
  } else if (activeDbgSubtab === "queues") {
    renderQueuesPane(st);
  } else if (activeDbgSubtab === "vars") {
    renderVariablesTable();
    const sel = document.getElementById("dbg-array-select");
    const prevIdx = sel.value || "0";
    if (!getActiveEditExpr()) {
      sel.innerHTML = (st.arrays || [])
        .map((a, idx) => `<option value="${idx}">${escapeHtml(a.name)} [${escapeHtml(a.c_type)}, ${a.size_bytes}B]</option>`)
        .join("");
      if (Number(prevIdx) < (st.arrays || []).length) sel.value = prevIdx;
    }
    renderSelectedArray();
  } else if (activeDbgSubtab === "memory") {
    if (st.memory) {
      document.getElementById("dbg-mem-dump").textContent = formatMemoryDump(st.memory);
    }
    renderTimelinePane(st);
  }
}

async function renderDbgSourcePreview(st) {
  const box = document.getElementById("dbg-src-preview");
  if (!box) return;
  const top = st && st.call_stack && st.call_stack[0];
  if (!top || !top.file || !top.line) {
    box.textContent = "No active RTOS source frame.";
    return;
  }
  const rel = top.file;
  const targetLine = Number(top.line);
  try {
    if (!dbgSourceCache[rel]) {
      const res = await apiGet("/api/file?path=" + encodeURIComponent(rel));
      dbgSourceCache[rel] = (res.content || "").split("\n");
    }
    const lines = dbgSourceCache[rel] || [];
    const start = Math.max(1, targetLine - 2);
    const end = Math.min(lines.length, targetLine + 3);
    const html = [];
    for (let ln = start; ln <= end; ln++) {
      const isPc = ln === targetLine;
      const arrow = isPc ? "=> " : "   ";
      html.push(
        `<span class="dbg-src-line ${isPc ? "dbg-src-pc" : ""}">${arrow}${String(ln).padStart(4, " ")} | ${escapeHtml(lines[ln - 1] || "")}</span>`
      );
    }
    box.innerHTML = html.join("");
  } catch (_) {
    box.textContent = `${rel}:${targetLine}`;
  }
}

function setDbgBanner(msg, isErr = false) {
  const banner = document.getElementById("dbg-status-banner");
  if (!banner) return;
  banner.className = "status-banner mt-sm" + (isErr ? " status-err" : "");
  banner.textContent = msg;
}

function renderDebugState(st) {
  currentDebugState = st;
  const sState = st.session_state || "PAUSED";
  const badge = document.getElementById("dbg-session-badge");
  badge.textContent = sState;
  badge.className = "tag " + (
    sState === "RUNNING" ? "running" :
    sState === "WATCHPOINT" ? "watch" :
    sState === "BREAKPOINT" ? "brk" :
    sState === "STOPPED" ? "cert" : "pub"
  );

  const mini = document.getElementById("dbg-mini-pill");
  mini.textContent = `RTOS: ${sState} · t=${st.tick}`;
  mini.className = "pill " + (
    sState === "RUNNING" ? "pill-running" :
    sState === "WATCHPOINT" ? "pill-watch" :
    sState === "BREAKPOINT" ? "pill-break" : ""
  );

  document.getElementById("dbg-tick-badge").textContent =
    `tick=${st.tick} | phase=${st.phase} (depth=${st.call_depth ?? 0}) | core=${st.active_core} | part=${st.active_partition}`;
  setDbgBanner(
    `Backend: ${st.backend} | RIP=${(st.registers || {}).rip || ""} (${(st.rip_symbol || {}).symbol || ""}) | gdb=${st.gdb_available} | addr2line=${st.addr2line_available}`,
    false
  );

  document.getElementById("dbg-timeline-strip").innerHTML = (st.timeline || [])
    .slice(-10)
    .map((e) => `<span class="tl-chip ev-${escapeHtml(e.event)}" title="${escapeHtml(e.detail)}">t${e.tick} ${escapeHtml(e.event)} · ${escapeHtml(e.func)}</span>`)
    .join("");

  document.getElementById("dbg-bp-list").innerHTML = (st.breakpoints || [])
    .map(
      (bp) =>
        `<div class="diag-item" style="display:flex;justify-content:space-between;align-items:center">` +
        `<span>#${bp.id} ${escapeHtml(bp.location)} (hits=${bp.hit_count}, ${bp.enabled ? "ON" : "OFF"})</span>` +
        `<span><button class="btn-xs" data-bp-toggle="${bp.id}">Toggle</button> <button class="btn-xs" data-bp-del="${bp.id}">Del</button></span></div>`
    )
    .join("") || '<div class="diag-item">No breakpoints set.</div>';

  document.getElementById("dbg-wp-list").innerHTML = (st.watchpoints || [])
    .map(
      (wp) =>
        `<div class="diag-item" style="display:flex;justify-content:space-between;align-items:center">` +
        `<span>W#${wp.id} <strong>${escapeHtml(wp.expr)}</strong> (${escapeHtml(wp.old_value)}&rarr;${escapeHtml(wp.new_value)}, hits=${wp.hit_count})</span>` +
        `<span><button class="btn-xs" data-wp-toggle="${wp.id}">Toggle</button> <button class="btn-xs" data-wp-del="${wp.id}">Del</button></span></div>`
    )
    .join("") || '<div class="diag-item">No data watchpoints set.</div>';

  document.getElementById("dbg-callstack").innerHTML = (st.call_stack || [])
    .map(
      (f) =>
        `<div class="diag-item" data-file="${escapeHtml(f.file || "")}" data-line="${f.line || 1}">` +
        `#${f.level} ${escapeHtml(f.func)}() @ ${escapeHtml(f.file)}:${f.line} (${escapeHtml(f.addr)})</div>`
    )
    .join("");

  const regs = st.registers || {};
  const regKeys = Object.keys(regs);
  const regsChanged = regKeys.some((k) => prevRegisters[k] !== regs[k]);
  if (regsChanged && Object.keys(prevRegisters).length > 0) {
    diffRegisters = Object.assign({}, prevRegisters);
  }
  document.getElementById("dbg-registers").innerHTML = regKeys
    .map((k) => {
      const changed = diffRegisters[k] && diffRegisters[k] !== regs[k];
      return `<div class="reg-cell ${changed ? "reg-changed" : ""}"><span>${escapeHtml(k.toUpperCase())}</span><span>${escapeHtml(regs[k])}</span></div>`;
    })
    .join("");
  prevRegisters = Object.assign({}, regs);

  renderDbgSourcePreview(st);
  renderDebugActiveSubpane(st);
  refreshEditorGutter();
}

function getDebugParams() {
  return {
    backend: document.getElementById("dbg-backend-sel").value || "native-rtos",
    mem_target: document.getElementById("dbg-mem-target").value.trim() || "g_telemetry_samples",
    mem_len: Number(document.getElementById("dbg-mem-len").value || 64),
    interval_ms: Number(document.getElementById("dbg-interval-sel").value || 250),
  };
}

function ensureDebugSse() {
  const { backend } = getDebugParams();
  const sseBadge = document.getElementById("dbg-sse-badge");
  if (backend !== "native-rtos" || typeof EventSource === "undefined") {
    if (dbgEventSource) {
      dbgEventSource.close();
      dbgEventSource = null;
    }
    sseBadge.textContent = "SSE: OFF";
    sseBadge.className = "tag";
    return;
  }
  if (dbgEventSource) return;

  dbgEventSource = new EventSource(`/api/debug/stream?backend=${encodeURIComponent(backend)}`);
  dbgEventSource.onopen = () => {
    sseBadge.textContent = "SSE: LIVE";
    sseBadge.className = "tag pub";
  };
  dbgEventSource.addEventListener("debug_state", (ev) => {
    try {
      pendingSseState = JSON.parse(ev.data);
      if (!sseRafScheduled) {
        sseRafScheduled = true;
        requestAnimationFrame(() => {
          sseRafScheduled = false;
          if (pendingSseState) {
            renderDebugState(pendingSseState);
            pendingSseState = null;
          }
        });
      }
    } catch (_) {}
  });
  dbgEventSource.onerror = () => {
    sseBadge.textContent = "SSE: RECONNECTING";
    sseBadge.className = "tag brk";
  };
}

async function refreshDebugState() {
  const { backend, mem_target, mem_len } = getDebugParams();
  document.getElementById("dbg-gdb-bar").style.display = backend === "gdb-mi2" ? "flex" : "none";
  try {
    const st = await apiGet(`/api/debug/state?backend=${encodeURIComponent(backend)}&mem_target=${encodeURIComponent(mem_target)}&mem_len=${mem_len}`);
    if (backend === "gdb-mi2" && !st.session_active) {
      setDbgBanner(st.message || JSON.stringify(st), false);
      document.getElementById("dbg-session-badge").textContent = st.session_state || "DISCONNECTED";
      return;
    }
    renderDebugState(st);
  } catch (err) {
    setDbgBanner(`Debug state error: ${err.message}`, true);
  }
}

async function sendDebugControl(action) {
  const { backend, mem_target, mem_len, interval_ms } = getDebugParams();
  try {
    const st = await apiPost("/api/debug/control", { action, backend, mem_target, mem_len, interval_ms });
    renderDebugState(st);
  } catch (err) {
    setDbgBanner(`Control '${action}' failed: ${err.message}`, true);
  }
}

async function handleLiveWrite(expr, valueStr) {
  const banner = document.getElementById("dbg-write-status");
  const { backend } = getDebugParams();
  banner.style.display = "block";
  try {
    const res = await apiPost("/api/debug/write", { expr, value: valueStr, backend });
    if (!res.ok) {
      banner.className = "status-banner mt-sm status-err";
      banner.textContent = `Write rejected: ${res.error}`;
      return;
    }
    banner.className = "status-banner mt-sm status-ok";
    banner.textContent =
      `Confirmed live write to ${res.expr} (${res.c_type}, ${res.size_bytes}B @ ${res.addr}): ` +
      `${res.old_value_dec} -> ${res.new_value_dec} (${res.new_value_hex}) [readback=${res.verified_readback}]`;
    await refreshDebugState();
    if (res.memory_dump) {
      document.getElementById("dbg-mem-dump").textContent = formatMemoryDump(res.memory_dump);
    }
  } catch (err) {
    banner.className = "status-banner mt-sm status-err";
    banner.textContent = `Write error: ${err.message}`;
  }
}

document.getElementById("dbg-gdb-connect").onclick = async () => {
  const banner = document.getElementById("dbg-status-banner");
  try {
    const res = await apiPost("/api/debug/start", {
      backend: "gdb-mi2",
      elf_path: document.getElementById("dbg-gdb-elf").value.trim() || "build/jana-rtos.elf",
      remote: document.getElementById("dbg-gdb-remote").value.trim(),
    });
    if (!res.ok) {
      banner.textContent = `GDB/MI error: ${res.error || "connection failed"}`;
      return;
    }
    renderDebugState(res);
  } catch (err) {
    banner.textContent = `GDB/MI error: ${err.message}`;
  }
};

document.getElementById("dbg-btn-attach-ql").onclick = async () => {
  const banner = document.getElementById("dbg-status-banner");
  try {
    banner.className = "status-banner mt-sm";
    banner.textContent = "Attaching live QEMU GDB stub and resolving RIP...";
    const res = await apiPost("/api/debug/attach-qemu-live", { auto_start: true });
    if (!res.ok) {
      banner.className = "status-banner mt-sm status-err";
      banner.textContent = `Live QEMU GDB error: ${res.error || "attach failed"}`;
      return;
    }
    const sym = (res.rip_symbol && (res.rip_symbol.symbol || res.rip_symbol.function)) || "unknown";
    const loc = res.rip_symbol && res.rip_symbol.source ? ` (${res.rip_symbol.source})` : "";
    banner.className = "status-banner mt-sm status-ok";
    banner.textContent = `Live QEMU GDB ${res.gdb_remote} | RIP=${res.rip} -> ${sym}${loc} | gdb_available=${res.gdb_available}`;
    const regMap = res.registers_map || {};
    const keys = Object.keys(regMap);
    document.getElementById("dbg-registers").innerHTML = keys
      .map((k) => `<div class="reg-cell"><span>${escapeHtml(k.toUpperCase())}</span><span>${escapeHtml(regMap[k])}</span></div>`)
      .join("");
  } catch (err) {
    banner.className = "status-banner mt-sm status-err";
    banner.textContent = `Live QEMU GDB error: ${err.message}`;
  }
};

document.getElementById("dbg-btn-run").onclick = () => sendDebugControl("run");
document.getElementById("dbg-btn-pause").onclick = () => sendDebugControl("pause");
document.getElementById("dbg-btn-step").onclick = () => sendDebugControl("step_over");
document.getElementById("dbg-btn-step-into").onclick = () => sendDebugControl("step_into");
document.getElementById("dbg-btn-step-out").onclick = () => sendDebugControl("step_out");
document.getElementById("dbg-btn-continue").onclick = () => sendDebugControl("continue");
document.getElementById("dbg-btn-reset").onclick = () => sendDebugControl("reset");
document.getElementById("dbg-btn-stop").onclick = () => sendDebugControl("stop");
document.getElementById("dbg-btn-refresh").onclick = () => refreshDebugState();
document.getElementById("dbg-backend-sel").onchange = () => {
  ensureDebugSse();
  refreshDebugState();
};
document.getElementById("dbg-var-filter").oninput = () => renderVariablesTable();
document.getElementById("dbg-array-select").onchange = () => renderSelectedArray();

document.getElementById("dbg-bp-add").onclick = async () => {
  const { backend } = getDebugParams();
  try {
    await apiPost("/api/debug/breakpoint", { action: "add", location: document.getElementById("dbg-bp-input").value, backend });
    await refreshDebugState();
  } catch (err) {
    setDbgBanner(`Breakpoint error: ${err.message}`, true);
  }
};
document.getElementById("dbg-bp-clear").onclick = async () => {
  const { backend } = getDebugParams();
  try {
    await apiPost("/api/debug/breakpoint", { action: "clear", backend });
    await refreshDebugState();
  } catch (err) {
    setDbgBanner(`Breakpoint clear error: ${err.message}`, true);
  }
};
document.getElementById("dbg-bp-list").addEventListener("click", async (e) => {
  const tog = e.target.closest("[data-bp-toggle]");
  const del = e.target.closest("[data-bp-del]");
  const { backend } = getDebugParams();
  try {
    if (tog) {
      await apiPost("/api/debug/breakpoint", { action: "toggle", id: Number(tog.dataset.bpToggle), backend });
      await refreshDebugState();
    } else if (del) {
      await apiPost("/api/debug/breakpoint", { action: "remove", id: Number(del.dataset.bpDel), backend });
      await refreshDebugState();
    }
  } catch (err) {
    setDbgBanner(`Breakpoint op error: ${err.message}`, true);
  }
});

document.getElementById("dbg-wp-add").onclick = async () => {
  const { backend } = getDebugParams();
  try {
    await apiPost("/api/debug/watchpoint", { action: "add", expr: document.getElementById("dbg-wp-input").value, backend });
    await refreshDebugState();
  } catch (err) {
    setDbgBanner(`Watchpoint error: ${err.message}`, true);
  }
};
document.getElementById("dbg-wp-clear").onclick = async () => {
  const { backend } = getDebugParams();
  try {
    await apiPost("/api/debug/watchpoint", { action: "clear", backend });
    await refreshDebugState();
  } catch (err) {
    setDbgBanner(`Watchpoint clear error: ${err.message}`, true);
  }
};
document.getElementById("dbg-wp-list").addEventListener("click", async (e) => {
  const tog = e.target.closest("[data-wp-toggle]");
  const del = e.target.closest("[data-wp-del]");
  const { backend } = getDebugParams();
  try {
    if (tog) {
      await apiPost("/api/debug/watchpoint", { action: "toggle", id: Number(tog.dataset.wpToggle), backend });
      await refreshDebugState();
    } else if (del) {
      await apiPost("/api/debug/watchpoint", { action: "remove", id: Number(del.dataset.wpDel), backend });
      await refreshDebugState();
    }
  } catch (err) {
    setDbgBanner(`Watchpoint op error: ${err.message}`, true);
  }
});

document.getElementById("dbg-callstack").addEventListener("click", (e) => {
  const item = e.target.closest("[data-file]");
  if (item && item.dataset.file) {
    switchTab("sdd");
    openFile(item.dataset.file, Number(item.dataset.line || 1));
  }
});
document.getElementById("dbg-open-pc-file").onclick = () => {
  const top = currentDebugState && currentDebugState.call_stack && currentDebugState.call_stack[0];
  if (top && top.file) {
    switchTab("sdd");
    openFile(top.file, Number(top.line || 1));
  }
};
document.getElementById("dbg-mtx-tid").onchange = () => {
  if (currentDebugState) renderThreadsPane(currentDebugState);
};

async function runThreadSyncAction(action, target_id, tid) {
  try {
    const res = await apiPost("/api/debug/thread-op", { action, target_id, tid });
    await refreshDebugState();
    if (res.ok === false) {
      setDbgBanner(`POSIX sync op '${action}' returned code ${res.posix_rc}`, true);
    }
  } catch (err) {
    setDbgBanner(`Thread op error: ${err.message}`, true);
  }
}

document.getElementById("dbg-mutexes-tbody").addEventListener("click", (e) => {
  const btn = e.target.closest("[data-mtx-op]");
  if (!btn) return;
  runThreadSyncAction(btn.dataset.mtxOp, Number(btn.dataset.mtxId), Number(btn.dataset.mtxTid));
});

document.getElementById("dbg-sems-tbody").addEventListener("click", (e) => {
  const btn = e.target.closest("[data-sem-op]");
  if (!btn) return;
  runThreadSyncAction(btn.dataset.semOp, Number(btn.dataset.semId), 0);
});

async function runQueueAction(action, index, payload, prio) {
  try {
    const res = await apiPost("/api/debug/queue-op", { action, index, payload, prio });
    await refreshDebugState();
    if (res.ok === false) {
      setDbgBanner(`Queue op '${action}' rejected (queue full or empty)`, true);
    }
  } catch (err) {
    setDbgBanner(`Queue op error: ${err.message}`, true);
  }
}

document.getElementById("dbg-q-mq-send").onclick = () => {
  const idx = Number((document.getElementById("dbg-q-mq-idx") || {}).value || 1);
  const payload = document.getElementById("dbg-q-payload").value || "IDE_MSG";
  runQueueAction("mq_send", idx, payload, 2);
};
document.getElementById("dbg-q-mq-recv").onclick = () => {
  const idx = Number((document.getElementById("dbg-q-mq-idx") || {}).value || 1);
  runQueueAction("mq_recv", idx, "", 0);
};
document.getElementById("dbg-q-spsc-enq").onclick = () => {
  runQueueAction("spsc_enqueue", 0, "7777", 0);
};
document.getElementById("dbg-q-spsc-deq").onclick = () => {
  runQueueAction("spsc_dequeue", 0, "", 0);
};
document.getElementById("dbg-q-iv-send").onclick = () => {
  const payload = document.getElementById("dbg-q-payload").value || "IV_TX";
  runQueueAction("ivshmem_send", 0, payload, 1);
};
document.getElementById("dbg-q-iv-recv").onclick = () => {
  runQueueAction("ivshmem_recv", 0, "", 0);
};

document.getElementById("dbg-var-tbody").addEventListener("click", (e) => {
  const btn = e.target.closest("[data-write-expr]");
  if (!btn) return;
  const expr = btn.dataset.writeExpr;
  const inp = document.querySelector(`[data-var-inp="${CSS.escape(expr)}"]`);
  if (inp) handleLiveWrite(expr, inp.value);
});
document.getElementById("dbg-var-tbody").addEventListener("keydown", (e) => {
  const inp = e.target.closest("[data-var-inp]");
  if (!inp) return;
  if (e.key === "Enter") {
    e.preventDefault();
    const expr = inp.getAttribute("data-var-inp");
    inp.blur();
    handleLiveWrite(expr, inp.value);
  } else if (e.key === "Escape") {
    inp.blur();
  }
});

document.getElementById("dbg-array-tbody").addEventListener("click", (e) => {
  const btn = e.target.closest("[data-write-expr]");
  if (!btn) return;
  const expr = btn.dataset.writeExpr;
  const inp = document.querySelector(`[data-arr-inp="${CSS.escape(expr)}"]`);
  if (inp) handleLiveWrite(expr, inp.value);
});
document.getElementById("dbg-array-tbody").addEventListener("keydown", (e) => {
  const inp = e.target.closest("[data-arr-inp]");
  if (!inp) return;
  if (e.key === "Enter") {
    e.preventDefault();
    const expr = inp.getAttribute("data-arr-inp");
    inp.blur();
    handleLiveWrite(expr, inp.value);
  } else if (e.key === "Escape") {
    inp.blur();
  }
});

document.getElementById("dbg-btn-mem").onclick = async () => {
  const { backend, mem_target, mem_len } = getDebugParams();
  try {
    const res = await apiGet(`/api/debug/memory?target=${encodeURIComponent(mem_target)}&length=${mem_len}&backend=${encodeURIComponent(backend)}`);
    document.getElementById("dbg-mem-dump").textContent = res.ok ? formatMemoryDump(res.memory) : `Error: ${res.error}`;
  } catch (err) {
    document.getElementById("dbg-mem-dump").textContent = `Error: ${err.message}`;
  }
};

loadProject();
loadAcrnProfiles(0);
loadTspAndViews();
runShell("status");
refreshLiveTelemetryBoard().catch(() => {});
