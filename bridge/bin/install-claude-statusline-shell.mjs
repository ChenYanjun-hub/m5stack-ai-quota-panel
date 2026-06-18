#!/usr/bin/env node
import { chmod, copyFile, mkdir, readFile, writeFile } from "node:fs/promises";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const home = process.env.HOME || "/Users/Zhuanz";
const settingsPath = process.env.CLAUDE_SETTINGS || resolve(home, ".claude", "settings.json");
const shellPath = process.env.CLAUDE_STATUSLINE_SHELL || resolve(home, ".claude", "statusline-ai-quota.sh");
const updaterPath = resolve(here, "claude-statusline.mjs");
const nodePath = process.env.CLAUDE_STATUSLINE_NODE || "/usr/local/bin/node";

await mkdir(dirname(shellPath), { recursive: true });
await writeFile(
  shellPath,
  `#!/bin/sh\nexec ${JSON.stringify(nodePath)} ${JSON.stringify(updaterPath)}\n`
);
await chmod(shellPath, 0o755);

const raw = await readFile(settingsPath, "utf8");
const settings = JSON.parse(raw);
const statusLine = {
  type: "command",
  command: shellPath,
  padding: 0
};

if (JSON.stringify(settings.statusLine || null) !== JSON.stringify(statusLine)) {
  const stamp = new Date().toISOString().replace(/[:.]/g, "-");
  const backupPath = `${settingsPath}.ai-quota-backup-${stamp}`;
  await copyFile(settingsPath, backupPath);
  settings.statusLine = statusLine;
  await writeFile(settingsPath, JSON.stringify(settings, null, 2) + "\n");
  console.log(`Configured Claude statusLine in ${settingsPath}`);
  console.log(`Backup: ${backupPath}`);
} else {
  console.log(`Claude statusLine already configured in ${settingsPath}`);
}
console.log(`Script: ${shellPath}`);
