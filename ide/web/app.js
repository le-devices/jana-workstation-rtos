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

function highlightCode(text, lang, focusLine) {
  let html = escapeHtml(text);
  html = html.replace(/(\/\*@[\s\S]*?\*\/|\/\/@[^\n]*)/g, '<span class="tok-acsl">$1</span>');
  if (lang === "tlaplus") {
    html = html.replace(/\b(MODULE|EXTENDS|CONSTANTS|VARIABLES|INVARIANT|PROPERTY|THEOREM|IF|THEN|ELSE|UNCHANGED|LET|IN)\b/g, '<span class="tok-tla">$1</span>');
  } else {
    html = html.replace(/\b(uint8_t|uint16_t|uint32_t|uint64_t|int32_t|int64_t|size_t|bool|void|static|inline|const|typedef|struct|enum|return|if|else|for|while|true|false)\b/g, '<span class="tok-kw">$1</span>');
  }
  return html
    .split("\n")
    .map((ln, idx) => {
      const lineNo = idx + 1;
      const cls = focusLine === lineNo ? "code-line line-focus" : "code-line";
      return `<span class="${cls}" data-line="${lineNo}"><span class="ln-num">${lineNo}</span>${ln}</span>`;
    })
    .join("");
}

let currentFile = "";
let currentContent = "";
let savedContent = "";
let currentLang = "text";
let currentAcrnModel = null;
let acItems = [];
let acIndex = 0;
let acPrefixLen = 0;
let currentDebugState = null;

function switchTab(tabId) {
  document.querySelectorAll(".tab").forEach((b) => {
    b.classList.toggle("active", b.dataset.tab === tabId);
  });
  document.querySelectorAll(".tab-pane").forEach((p) => {
    p.classList.toggle("active", p.id === "tab-" + tabId);
  });
  if (tabId === "debug" && !currentDebugState) {
    refreshDebugState();
  }
}

document.querySelectorAll(".tab").forEach((btn) => {
  btn.addEventListener("click", () => switchTab(btn.dataset.tab));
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
    listEl.innerHTML = "";
    proj.files
      .filter((f) => !q || f.path.toLowerCase().includes(q))
      .forEach((f) => {
        const div = document.createElement("div");
        div.className = "file-item";
        div.innerHTML = `<span>${escapeHtml(f.path)}</span><span class="tag ${f.scope === "public" ? "pub" : "cert"}">${f.license}</span>`;
        div.onclick = () => openFile(f.path);
        listEl.appendChild(div);
      });
  }

  filterEl.addEventListener("input", renderFiles);
  renderFiles();
  if (proj.files.length > 0) {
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

document.getElementById("autocomplete-popup").addEventListener("click", (e) => {
  const row = e.target.closest("[data-ac-idx]");
  if (row) applyAutocomplete(Number(row.dataset.acIdx));
});

document.getElementById("btn-toggle-edit").onclick = () => {
  const container = document.getElementById("code-container");
  const isEditing = container.classList.toggle("editing");
  document.getElementById("btn-toggle-edit").textContent = isEditing ? "View Highlighted" : "Edit Source";
  if (!isEditing) {
    hideAutocomplete();
    document.getElementById("code-highlight").innerHTML = highlightCode(currentContent, currentLang, null);
  } else {
    codeEditor.focus();
  }
};
document.getElementById("btn-complete").onclick = () => triggerAutocomplete().catch(() => {});
document.getElementById("btn-hover").onclick = () => triggerHover().catch(() => {});
document.getElementById("btn-goto-def").onclick = () => triggerGotoDef().catch(() => {});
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

/* ---------- TAB 6: LIVE DEBUGGER, VARIABLE/ARRAY INSPECTOR & MEMORY DUMP ---------- */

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

function renderSelectedArray() {
  if (!currentDebugState || !(currentDebugState.arrays || []).length) return;
  const sel = document.getElementById("dbg-array-select");
  const idx = Math.max(0, Number(sel.value || 0));
  const arr = currentDebugState.arrays[idx] || currentDebugState.arrays[0];
  document.getElementById("dbg-array-meta").textContent =
    `${arr.name} | C type: ${arr.c_type} | sizeof=${arr.size_bytes}B (elem=${arr.elem_size}B x ${arr.length}) | base=${arr.base_addr}`;

  renderArraySvg(arr);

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
  if (!currentDebugState) return;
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

function renderDebugState(st) {
  currentDebugState = st;
  const badge = document.getElementById("dbg-session-badge");
  badge.textContent = st.session_state || "PAUSED";
  badge.className = "tag " + (st.session_state === "STOPPED" ? "cert" : "pub");
  document.getElementById("dbg-tick-badge").textContent =
    `tick=${st.tick} | phase=${st.phase} | core=${st.active_core} | part=${st.active_partition}`;
  document.getElementById("dbg-status-banner").textContent =
    `Backend: ${st.backend} | RIP=${(st.registers || {}).rip || ""} (${(st.rip_symbol || {}).symbol || ""}) | gdb=${st.gdb_available} | addr2line=${st.addr2line_available}`;

  document.getElementById("dbg-bp-list").innerHTML = (st.breakpoints || [])
    .map(
      (bp) =>
        `<div class="diag-item" style="display:flex;justify-content:space-between;align-items:center">` +
        `<span>#${bp.id} ${escapeHtml(bp.location)} (hits=${bp.hit_count}, ${bp.enabled ? "ON" : "OFF"})</span>` +
        `<span><button class="btn-xs" data-bp-toggle="${bp.id}">Toggle</button> <button class="btn-xs" data-bp-del="${bp.id}">Del</button></span></div>`
    )
    .join("") || '<div class="diag-item">No breakpoints set.</div>';

  document.getElementById("dbg-callstack").innerHTML = (st.call_stack || [])
    .map(
      (f) =>
        `<div class="diag-item" data-file="${escapeHtml(f.file || "")}" data-line="${f.line || 1}">` +
        `#${f.level} ${escapeHtml(f.func)}() @ ${escapeHtml(f.file)}:${f.line} (${escapeHtml(f.addr)})</div>`
    )
    .join("");

  const regs = st.registers || {};
  document.getElementById("dbg-registers").innerHTML = Object.keys(regs)
    .map((k) => `<div class="diag-item">${escapeHtml(k.toUpperCase())}: ${escapeHtml(regs[k])}</div>`)
    .join("");

  renderVariablesTable();

  const sel = document.getElementById("dbg-array-select");
  const prevIdx = sel.value || "0";
  sel.innerHTML = (st.arrays || [])
    .map((a, idx) => `<option value="${idx}">${escapeHtml(a.name)} [${escapeHtml(a.c_type)}, ${a.size_bytes}B]</option>`)
    .join("");
  if (Number(prevIdx) < (st.arrays || []).length) sel.value = prevIdx;
  renderSelectedArray();

  if (st.memory) {
    document.getElementById("dbg-mem-dump").textContent = formatMemoryDump(st.memory);
  }
}

function getDebugParams() {
  return {
    backend: document.getElementById("dbg-backend-sel").value || "native-rtos",
    mem_target: document.getElementById("dbg-mem-target").value.trim() || "g_telemetry_samples",
    mem_len: Number(document.getElementById("dbg-mem-len").value || 64),
  };
}

async function refreshDebugState() {
  const { backend, mem_target, mem_len } = getDebugParams();
  document.getElementById("dbg-gdb-bar").style.display = backend === "gdb-mi2" ? "flex" : "none";
  const st = await apiGet(`/api/debug/state?backend=${encodeURIComponent(backend)}&mem_target=${encodeURIComponent(mem_target)}&mem_len=${mem_len}`);
  if (backend === "gdb-mi2" && !st.session_active) {
    document.getElementById("dbg-status-banner").textContent = st.message || JSON.stringify(st);
    document.getElementById("dbg-session-badge").textContent = st.session_state || "DISCONNECTED";
    return;
  }
  renderDebugState(st);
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

document.getElementById("dbg-btn-step").onclick = async () => {
  const { backend, mem_target, mem_len } = getDebugParams();
  renderDebugState(await apiPost("/api/debug/control", { action: "step", backend, mem_target, mem_len }));
};
document.getElementById("dbg-btn-continue").onclick = async () => {
  const { backend, mem_target, mem_len } = getDebugParams();
  renderDebugState(await apiPost("/api/debug/control", { action: "continue", backend, mem_target, mem_len }));
};
document.getElementById("dbg-btn-reset").onclick = async () => {
  const { backend, mem_target, mem_len } = getDebugParams();
  renderDebugState(await apiPost("/api/debug/control", { action: "reset", backend, mem_target, mem_len }));
};
document.getElementById("dbg-btn-stop").onclick = async () => {
  const { backend, mem_target, mem_len } = getDebugParams();
  renderDebugState(await apiPost("/api/debug/control", { action: "stop", backend, mem_target, mem_len }));
};
document.getElementById("dbg-btn-refresh").onclick = () => refreshDebugState();
document.getElementById("dbg-backend-sel").onchange = () => refreshDebugState();
document.getElementById("dbg-var-filter").oninput = () => renderVariablesTable();
document.getElementById("dbg-array-select").onchange = () => renderSelectedArray();

document.getElementById("dbg-bp-add").onclick = async () => {
  const { backend } = getDebugParams();
  await apiPost("/api/debug/breakpoint", { action: "add", location: document.getElementById("dbg-bp-input").value, backend });
  await refreshDebugState();
};
document.getElementById("dbg-bp-clear").onclick = async () => {
  const { backend } = getDebugParams();
  await apiPost("/api/debug/breakpoint", { action: "clear", backend });
  await refreshDebugState();
};
document.getElementById("dbg-bp-list").addEventListener("click", async (e) => {
  const tog = e.target.closest("[data-bp-toggle]");
  const del = e.target.closest("[data-bp-del]");
  const { backend } = getDebugParams();
  if (tog) {
    await apiPost("/api/debug/breakpoint", { action: "toggle", id: Number(tog.dataset.bpToggle), backend });
    await refreshDebugState();
  } else if (del) {
    await apiPost("/api/debug/breakpoint", { action: "remove", id: Number(del.dataset.bpDel), backend });
    await refreshDebugState();
  }
});
document.getElementById("dbg-callstack").addEventListener("click", (e) => {
  const item = e.target.closest("[data-file]");
  if (item && item.dataset.file) {
    switchTab("sdd");
    openFile(item.dataset.file, Number(item.dataset.line || 1));
  }
});

document.getElementById("dbg-var-tbody").addEventListener("click", (e) => {
  const btn = e.target.closest("[data-write-expr]");
  if (!btn) return;
  const expr = btn.dataset.writeExpr;
  const inp = document.querySelector(`[data-var-inp="${CSS.escape(expr)}"]`);
  if (inp) handleLiveWrite(expr, inp.value);
});

document.getElementById("dbg-array-tbody").addEventListener("click", (e) => {
  const btn = e.target.closest("[data-write-expr]");
  if (!btn) return;
  const expr = btn.dataset.writeExpr;
  const inp = document.querySelector(`[data-arr-inp="${CSS.escape(expr)}"]`);
  if (inp) handleLiveWrite(expr, inp.value);
});

document.getElementById("dbg-btn-mem").onclick = async () => {
  const { backend, mem_target, mem_len } = getDebugParams();
  const res = await apiGet(`/api/debug/memory?target=${encodeURIComponent(mem_target)}&length=${mem_len}&backend=${encodeURIComponent(backend)}`);
  document.getElementById("dbg-mem-dump").textContent = res.ok ? formatMemoryDump(res.memory) : `Error: ${res.error}`;
};

loadProject();
loadAcrnProfiles(0);
loadTspAndViews();
runShell("status");
