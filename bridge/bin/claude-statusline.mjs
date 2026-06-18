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

function clampPercent(value) {
  if (value === null || value === undefined || value === "") return null;
  const n = Number(value);
  if (!Number.isFinite(n)) return null;
  return Math.max(0, Math.min(100, Math.round(n * 10) / 10));
}

function pickRateLimit(input) {
  const limits = input.rate_limits || input.rateLimits || {};
  const five = limits.five_hour || limits.fiveHour || limits["5h"] || {};
  const seven = limits.seven_day || limits.sevenDay || limits["7d"] || {};
  return { five, seven };
}

function resetText(limit) {
  return limit.resets_at || limit.reset_at || limit.resetsAt || limit.resetAt || null;
}

function statusLine(payload) {
  const five = payload.remaining_5h_pct;
  const seven = payload.remaining_7d_pct;
  const parts = [];
  if (five !== null) parts.push(`C5h ${five}%`);
  if (seven !== null) parts.push(`C7d ${seven}%`);
  return parts.length ? parts.join(" ") : "Claude quota ?";
}

async function readExistingClaude() {
  try {
    const state = JSON.parse(await readFile(statePath, "utf8"));
    return state.claude || null;
  } catch {
    return null;
  }
}

async function writeDiagnostic(input, hasRateLimits) {
  try {
    let state = {};
    try {
      state = JSON.parse(await readFile(statePath, "utf8"));
    } catch {
      state = {};
    }
    const limits = input.rate_limits || input.rateLimits || {};
    state.version = state.version || 1;
    state.diagnostics = {
      ...(state.diagnostics || {}),
      claude_statusline: {
        updated_at: new Date().toISOString(),
        has_rate_limits: hasRateLimits,
        top_level_keys: Object.keys(input).slice(0, 20),
        rate_limit_keys: Object.keys(limits).slice(0, 20)
      }
    };
    if (!hasRateLimits) {
      state.claude = {
        ...(state.claude || {}),
        label: "Claude Code",
        source: "no_limits",
        note: "Claude Code statusline ran, but did not include rate_limits."
      };
    }
    await mkdir(dirname(statePath), { recursive: true });
    await writeFile(statePath, JSON.stringify(state, null, 2) + "\n");
  } catch {
    // Diagnostics must never break the statusline.
  }
}

async function postUpdate(payload) {
  const body = JSON.stringify(payload);
  try {
    await fetch(endpoint, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body
    });
    return;
  } catch {
    // Some managed shells block Node's socket calls but allow curl.
  }

  await execFileAsync("curl", [
    "-s",
    "-X",
    "POST",
    endpoint,
    "-H",
    "content-type: application/json",
    "-d",
    body
  ]);
}

async function writeDirect(payload) {
  let state = {};
  try {
    state = JSON.parse(await readFile(statePath, "utf8"));
  } catch {
    state = {};
  }
  const updatedAt = new Date().toISOString();
  state.version = state.version || 1;
  state.updated_at = updatedAt;
  state.claude = {
    label: "Claude Code",
    ...(state.claude || {}),
    source: payload.source,
    updated_at: updatedAt,
    remaining_5h_pct: payload.remaining_5h_pct,
    used_5h_pct: payload.used_5h_pct,
    reset_5h_at: payload.reset_5h_at,
    remaining_7d_pct: payload.remaining_7d_pct,
    used_7d_pct: payload.used_7d_pct,
    reset_7d_at: payload.reset_7d_at,
    note: payload.note
  };
  await mkdir(dirname(statePath), { recursive: true });
  await writeFile(statePath, JSON.stringify(state, null, 2) + "\n");
}

let raw = "";
process.stdin.setEncoding("utf8");
for await (const chunk of process.stdin) raw += chunk;

let input = {};
try {
  input = raw.trim() ? JSON.parse(raw) : {};
} catch {
  input = {};
}

const { five, seven } = pickRateLimit(input);
const used5h = clampPercent(five.used_percentage ?? five.usedPercent ?? five.percentage_used);
const used7d = clampPercent(seven.used_percentage ?? seven.usedPercent ?? seven.percentage_used);
const hasRateLimits = used5h !== null || used7d !== null;
const payload = {
  provider: "claude",
  source: "claude_statusline",
  used_5h_pct: used5h,
  remaining_5h_pct: used5h === null ? null : clampPercent(100 - used5h),
  reset_5h_at: resetText(five),
  used_7d_pct: used7d,
  remaining_7d_pct: used7d === null ? null : clampPercent(100 - used7d),
  reset_7d_at: resetText(seven),
  note: "Updated from Claude Code statusline input."
};

await writeDiagnostic(input, hasRateLimits);

if (!hasRateLimits) {
  const existing = await readExistingClaude();
  process.stdout.write(existing ? statusLine(existing) : "Claude quota ?");
  process.exit(0);
}

try {
  await postUpdate(payload);
} catch {
  try {
    await writeDirect(payload);
  } catch {
    // Statusline must remain quiet if the bridge is not running.
  }
}

process.stdout.write(statusLine(payload));
