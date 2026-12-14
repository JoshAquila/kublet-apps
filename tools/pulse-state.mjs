#!/usr/bin/env node

import { execFileSync } from 'node:child_process';

const STATES = new Set([
  'idle',
  'thinking',
  'building',
  'success',
  'needs_attention',
  'sleeping',
  'offline',
  'error',
]);

const defaults = {
  idle: ['Clank is idle', 'Standing by.'],
  thinking: ['Clank is thinking', 'Working through the next move.'],
  building: ['Clank is building', 'Making useful things happen.'],
  success: ['Task complete', 'That one is in the bag.'],
  needs_attention: ['Clank needs attention', 'A human decision is required.'],
  sleeping: ['Clank is sleeping', 'Quiet hours.'],
  offline: ['Clank is offline', 'Last known state is stale.'],
  error: ['Clank hit an error', 'Something needs a closer look.'],
};

function usage(exitCode = 0) {
  console.log(`Usage:
  node tools/pulse-state.mjs --state <state> [options]

Options:
  --headline <text>       Override the display headline.
  --detail <text>         Override the display detail.
  --template <name>       companion (default), counter, status, notification, or celebration.
  --progress <0-100>      Optional progress value.
  --expires-in <seconds>  Clear this state after the specified duration.
  --metric <label=value>  Repeat up to four times.
  --device <slug>         Default: kublet-clank-01.
  --agent <id>            Default: clank.
  --endpoint <url>        Defaults to production Agent Control.
  --help                  Show this help.

The runtime key is read from macOS Keychain service
"ai.openclaw.pulse.runtime-key", account "clank". It is never printed.`);
  process.exit(exitCode);
}

const args = { metrics: [] };
for (let i = 2; i < process.argv.length; i += 1) {
  const arg = process.argv[i];
  if (arg === '--help') usage();
  if (!arg.startsWith('--')) usage(1);
  const key = arg.slice(2);
  const value = process.argv[i + 1];
  if (value === undefined || value.startsWith('--')) usage(1);
  i += 1;
  if (key === 'metric') args.metrics.push(value);
  else args[key] = value;
}

if (!args.state || !STATES.has(args.state) || args.metrics.length > 4) usage(1);

const [defaultHeadline, defaultDetail] = defaults[args.state];
const metrics = args.metrics.map((entry) => {
  const separator = entry.indexOf('=');
  if (separator < 1 || separator === entry.length - 1) {
    throw new Error(`Invalid metric "${entry}"; use label=value.`);
  }
  return { label: entry.slice(0, separator), value: entry.slice(separator + 1) };
});

let key;
try {
  key = execFileSync('security', [
    'find-generic-password', '-w',
    '-s', 'ai.openclaw.pulse.runtime-key',
    '-a', 'clank',
  ], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim();
} catch {
  throw new Error('No Pulse runtime key found in macOS Keychain. Run the local one-time setup prompt.');
}

const display = {
  template: args.template ?? 'companion',
  state: args.state,
  headline: args.headline ?? defaultHeadline,
  detail: args.detail ?? defaultDetail,
  metrics,
};
if (!['companion', 'counter', 'configur', 'status', 'notification', 'celebration'].includes(display.template)) {
  throw new Error('--template must be companion, counter, configur, status, notification, or celebration.');
}
if (args.progress !== undefined) {
  const progress = Number(args.progress);
  if (!Number.isFinite(progress) || progress < 0 || progress > 100) {
    throw new Error('--progress must be between 0 and 100.');
  }
  display.progress = progress;
}
if (args['expires-in'] !== undefined) {
  const seconds = Number(args['expires-in']);
  if (!Number.isFinite(seconds) || seconds < 1 || seconds > 86400) {
    throw new Error('--expires-in must be between 1 and 86400 seconds.');
  }
  display.expiresAt = new Date(Date.now() + seconds * 1000).toISOString();
}

const endpoint = args.endpoint ?? 'https://be.getever.ai/runtime/pulse/publish';
const response = await fetch(endpoint, {
  method: 'POST',
  headers: { 'content-type': 'application/json', 'x-agent-control-key': key },
  body: JSON.stringify({
    deviceSlug: args.device ?? 'kublet-clank-01',
    agentId: args.agent ?? 'clank',
    display,
  }),
});

if (!response.ok) {
  throw new Error(`Pulse publish failed (${response.status}).`);
}

const result = await response.json();
console.log(JSON.stringify({
  accepted: result.accepted === true,
  device: result.device?.slug,
  revision: result.state?.revision,
  state: display.state,
}, null, 2));
