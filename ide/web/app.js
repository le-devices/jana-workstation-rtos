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
let currentLang = "text";
let currentAcrnModel = null;

function switchTab(tabId) {
  document.querySelectorAll(".tab").forEach((b) => {
    b.classList.toggle("active", b.dataset.tab === tabId);
  });
  document.querySelectorAll(".tab-pane").forEach((p) => {
    p.classList.toggle("active", p.id === "tab-" + tabId);
  });
}

document.querySelectorAll(".tab").forEach((btn) => {
  btn.addEventListener("click", () => switchTab(btn.dataset.tab));
});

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
  currentLang = data.analysis.language || "text";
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

document.getElementById("code-editor").addEventListener("input", (e) => {
  currentContent = e.target.value;
});

document.getElementById("btn-toggle-edit").onclick = () => {
  const container = document.getElementById("code-container");
  const isEditing = container.classList.toggle("editing");
  document.getElementById("btn-toggle-edit").textContent = isEditing ? "View Highlighted" : "Edit Source";
  if (!isEditing) {
    document.getElementById("code-highlight").innerHTML = highlightCode(currentContent, currentLang, null);
  }
};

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
  document.getElementById("hm-view").innerHTML = hm.sample_trace
    .map((e) => `<div class="diag-item">[seq=${e.seq} t=${e.tick}] P${e.partition_id} ${e.fault_class} -&gt; ${e.action} (${e.containment})</div>`)
    .join("");

  const dbg = await apiGet("/api/debug/status");
  document.getElementById("debug-out").textContent = JSON.stringify(dbg, null, 2);
}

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

loadProject();
loadAcrnProfiles(0);
loadTspAndViews();
runShell("status");
