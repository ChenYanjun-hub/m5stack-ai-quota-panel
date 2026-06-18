#!/usr/bin/env node
const endpoint = process.env.QUOTA_BRIDGE_URL || "http://127.0.0.1:8765/update";
const { execFile } = await import("node:child_process");
const { mkdir, readFile, writeFile } = await import("node:fs/promises");
const { dirname, resolve } = await import("node:path");
const { promisify } = await import("node:util");
const { fileURLToPath } = await import("node:url");
const execFileAsync = promisify(execFile);
const here = dirname(fileURLToPath(import.meta.url));
const statePath = process.env.QUOTA_BRIDGE_STATE || resolve(here, "..", "state", "quota.json");

function readArg(name) {
  const eq = process.argv.find(arg => arg.startsWith(`${name}=`));
  if (eq) return eq.slice(name.length + 1);
  const idx = process.argv.indexOf(name);
  return idx >= 0 ? process.argv[idx + 1] : undefined;
}

function usage() {
  console.log(`Usage:
  node bin/update-codex.mjs --remaining-5h 80 --reset-5h 21:30
  node bin/update-codex.mjs --used-5h 20 --remaining-7d 65

This updater is intentionally manual until Codex exposes a confirmed
non-interactive quota/status field on this machine.`);
}

if (process.argv.includes("--help") || process.argv.includes("-h")) {
  usage();
  process.exit(0);
}

const payload = {
  provider: "codex",
  source: "manual",
  remaining_5h_pct: readArg("--remaining-5h"),
  used_5h_pct: readArg("--used-5h"),
  reset_5h_at: readArg("--reset-5h"),
  remaining_7d_pct: readArg("--remaining-7d"),
  used_7d_pct: readArg("--used-7d"),
  reset_7d_at: readArg("--reset-7d"),
  note: readArg("--note") || "Manual Codex quota update."
};

async function postUpdate(payload) {
  const body = JSON.stringify(payload);
  try {
    const res = await fetch(endpoint, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body
    });
    if (!res.ok) throw new Error(`${res.status} ${await res.text()}`);
    return await res.json();
  } catch (fetchError) {
    const { stdout } = await execFileAsync("curl", [
      "--silent",
      "--show-error",
      "--fail",
      "-X",
      "POST",
      endpoint,
      "-H",
      "content-type: application/json",
      "-d",
      body
    ]);
    return JSON.parse(stdout);
  }
}

function numeric(value) {
  if (value === null || value === undefined || value === "") return null;
  const n = Number(value);
  return Number.isFinite(n) ? Math.max(0, Math.min(100, Math.round(n * 10) / 10)) : null;
}

async function writeDirect(payload) {
  let state = {};
  try {
    state = JSON.parse(await readFile(statePath, "utf8"));
  } catch {
    state = {};
  }

  const remaining5h = numeric(payload.remaining_5h_pct);
  const used5h = numeric(payload.used_5h_pct);
  const remaining7d = numeric(payload.remaining_7d_pct);
  const used7d = numeric(payload.used_7d_pct);
  const updatedAt = new Date().toISOString();

  state.version = state.version || 1;
  state.updated_at = updatedAt;
  state.codex = {
    label: "Codex",
    ...(state.codex || {}),
    source: payload.source,
    updated_at: updatedAt,
    remaining_5h_pct: remaining5h ?? (used5h === null ? null : numeric(100 - used5h)),
    used_5h_pct: used5h ?? (remaining5h === null ? null : numeric(100 - remaining5h)),
    reset_5h_at: payload.reset_5h_at || null,
    remaining_7d_pct: remaining7d ?? (used7d === null ? null : numeric(100 - used7d)),
    used_7d_pct: used7d ?? (remaining7d === null ? null : numeric(100 - remaining7d)),
    reset_7d_at: payload.reset_7d_at || null,
    note: payload.note
  };
  await mkdir(dirname(statePath), { recursive: true });
  await writeFile(statePath, JSON.stringify(state, null, 2) + "\n");
  return { ok: true, state };
}

try {
  let data;
  try {
    data = await postUpdate(payload);
  } catch {
    data = await writeDirect(payload);
  }
  console.log(JSON.stringify(data.state.codex, null, 2));
} catch (error) {
  console.error(`Failed to update Codex quota: ${error.message}`);
  process.exit(1);
}
