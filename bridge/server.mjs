#!/usr/bin/env node
import http from "node:http";
import { mkdir, readFile, writeFile } from "node:fs/promises";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const statePath = resolve(here, "state", "quota.json");
const port = Number(process.env.QUOTA_BRIDGE_PORT || 8765);
const host = process.env.QUOTA_BRIDGE_HOST || "0.0.0.0";
const staleAfterMs = Number(process.env.QUOTA_STALE_AFTER_MS || 5 * 60 * 1000);

const baseState = {
  version: 1,
  updated_at: null,
  claude: {
    label: "Claude Code",
    source: "not_configured",
    updated_at: null,
    remaining_5h_pct: null,
    used_5h_pct: null,
    reset_5h_at: null,
    remaining_7d_pct: null,
    used_7d_pct: null,
    reset_7d_at: null,
    note: "Configure the Claude statusline updater."
  },
  codex: {
    label: "Codex",
    source: "manual",
    updated_at: null,
    remaining_5h_pct: null,
    used_5h_pct: null,
    reset_5h_at: null,
    remaining_7d_pct: null,
    used_7d_pct: null,
    reset_7d_at: null,
    note: "Codex has no confirmed non-interactive quota command here yet."
  }
};

function nowIso() {
  return new Date().toISOString();
}

function clampPercent(value) {
  if (value === null || value === undefined || value === "") return null;
  const n = Number(value);
  if (!Number.isFinite(n)) return null;
  return Math.max(0, Math.min(100, Math.round(n * 10) / 10));
}

function normalizeProviderPatch(provider, patch) {
  const clean = {};
  for (const key of [
    "source",
    "label",
    "reset_5h_at",
    "reset_7d_at",
    "note"
  ]) {
    if (patch[key] !== undefined) clean[key] = String(patch[key]);
  }

  for (const key of [
    "remaining_5h_pct",
    "used_5h_pct",
    "remaining_7d_pct",
    "used_7d_pct"
  ]) {
    if (patch[key] !== undefined) clean[key] = clampPercent(patch[key]);
  }

  if (clean.used_5h_pct !== undefined && clean.remaining_5h_pct === undefined) {
    clean.remaining_5h_pct = clampPercent(100 - clean.used_5h_pct);
  }
  if (clean.remaining_5h_pct !== undefined && clean.used_5h_pct === undefined) {
    clean.used_5h_pct = clampPercent(100 - clean.remaining_5h_pct);
  }
  if (clean.used_7d_pct !== undefined && clean.remaining_7d_pct === undefined) {
    clean.remaining_7d_pct = clampPercent(100 - clean.used_7d_pct);
  }
  if (clean.remaining_7d_pct !== undefined && clean.used_7d_pct === undefined) {
    clean.used_7d_pct = clampPercent(100 - clean.remaining_7d_pct);
  }

  clean.updated_at = patch.updated_at ? String(patch.updated_at) : nowIso();
  return { [provider]: clean };
}

async function loadState() {
  try {
    const raw = await readFile(statePath, "utf8");
    return { ...baseState, ...JSON.parse(raw) };
  } catch {
    return structuredClone(baseState);
  }
}

async function saveState(state) {
  await mkdir(dirname(statePath), { recursive: true });
  await writeFile(statePath, JSON.stringify(state, null, 2) + "\n");
}

function withFreshness(state) {
  const now = Date.now();
  const copy = structuredClone(state);
  copy.now = nowIso();
  for (const provider of ["claude", "codex"]) {
    const updated = copy[provider]?.updated_at ? Date.parse(copy[provider].updated_at) : NaN;
    copy[provider].stale = !Number.isFinite(updated) || now - updated > staleAfterMs;
  }
  return copy;
}

async function readBody(req) {
  const chunks = [];
  for await (const chunk of req) chunks.push(chunk);
  const raw = Buffer.concat(chunks).toString("utf8");
  return raw ? JSON.parse(raw) : {};
}

function sendJson(res, status, payload) {
  const body = JSON.stringify(payload, null, 2) + "\n";
  res.writeHead(status, {
    "content-type": "application/json; charset=utf-8",
    "cache-control": "no-store",
    "access-control-allow-origin": "*",
    "access-control-allow-methods": "GET,POST,OPTIONS",
    "access-control-allow-headers": "content-type"
  });
  res.end(body);
}

function sendText(res, status, body) {
  res.writeHead(status, {
    "content-type": "text/plain; charset=utf-8",
    "cache-control": "no-store"
  });
  res.end(body);
}

const server = http.createServer(async (req, res) => {
  try {
    const url = new URL(req.url || "/", `http://${req.headers.host || "localhost"}`);

    if (req.method === "OPTIONS") {
      sendJson(res, 200, { ok: true });
      return;
    }

    if (req.method === "GET" && (url.pathname === "/" || url.pathname === "/health")) {
      sendJson(res, 200, { ok: true, service: "quota-bridge", port });
      return;
    }

    if (req.method === "GET" && url.pathname === "/quota.json") {
      sendJson(res, 200, withFreshness(await loadState()));
      return;
    }

    if (req.method === "POST" && url.pathname === "/update") {
      const body = await readBody(req);
      const provider = String(body.provider || "").toLowerCase();
      if (!["claude", "codex"].includes(provider)) {
        sendJson(res, 400, { ok: false, error: "provider must be claude or codex" });
        return;
      }
      const state = await loadState();
      const patch = normalizeProviderPatch(provider, body);
      state[provider] = { ...state[provider], ...patch[provider] };
      state.updated_at = nowIso();
      await saveState(state);
      sendJson(res, 200, { ok: true, state: withFreshness(state) });
      return;
    }

    sendText(res, 404, "not found\n");
  } catch (error) {
    sendJson(res, 500, { ok: false, error: error.message });
  }
});

server.listen(port, host, () => {
  console.log(`quota-bridge listening on http://${host}:${port}`);
  console.log(`device endpoint: http://<this-computer-ip>:${port}/quota.json`);
});
