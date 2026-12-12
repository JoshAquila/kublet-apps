#!/usr/bin/env node

import { execFileSync } from 'node:child_process';

function usage(exitCode = 0) {
  console.log(`Usage:
  node tools/pulse-chekit-metrics.mjs --metrics-url <https-url> [options]

Options:
  --device <slug>     Default: kublet-chekit-01.
  --endpoint <url>    Defaults to production Agent Control.
  --help              Show this help.

Reads the Clank Pulse runtime key from macOS Keychain. It never prints the key.`);
  process.exit(exitCode);
}

const args = {};
for (let index = 2; index < process.argv.length; index += 1) {
  const argument = process.argv[index];
  if (argument === '--help') usage();
  if (!argument.startsWith('--')) usage(1);
  const key = argument.slice(2);
  const value = process.argv[index + 1];
  if (value === undefined || value.startsWith('--')) usage(1);
  args[key] = value;
  index += 1;
}

if (!args['metrics-url']) usage(1);

const metricsUrl = new URL(args['metrics-url']);
if (metricsUrl.protocol !== 'https:') {
  throw new Error('--metrics-url must use HTTPS.');
}

let runtimeKey;
try {
  runtimeKey = execFileSync('security', [
    'find-generic-password', '-w',
    '-s', 'ai.openclaw.pulse.runtime-key',
    '-a', 'clank',
  ], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim();
} catch {
  throw new Error('No Pulse runtime key found in macOS Keychain.');
}

const metricsResponse = await fetch(metricsUrl, { headers: { accept: 'application/json' } });
if (!metricsResponse.ok) {
  throw new Error(`ChekIt metrics request failed (${metricsResponse.status}).`);
}

const metrics = await metricsResponse.json();
if (!Number.isSafeInteger(metrics?.today) || metrics.today < 0 ||
    !Number.isSafeInteger(metrics?.lifetime) || metrics.lifetime < 0) {
  throw new Error('ChekIt metrics response must contain non-negative integer today and lifetime values.');
}

const numberFormat = new Intl.NumberFormat('en-US');

const response = await fetch(args.endpoint ?? 'https://be.getever.ai/runtime/pulse/publish', {
  method: 'POST',
  headers: { 'content-type': 'application/json', 'x-agent-control-key': runtimeKey },
  body: JSON.stringify({
    deviceSlug: args.device ?? 'kublet-chekit-01',
    agentId: 'clank',
    display: {
      template: 'counter',
      state: 'idle',
      headline: 'ChekIt',
      detail: 'Product checks',
      metrics: [
        { label: 'Lifetime', value: numberFormat.format(metrics.lifetime) },
        { label: 'Today', value: numberFormat.format(metrics.today) },
      ],
    },
  }),
});

if (!response.ok) {
  throw new Error(`Pulse publish failed (${response.status}).`);
}

const published = await response.json();
console.log(JSON.stringify({
  accepted: published.accepted === true,
  device: published.device?.slug,
  revision: published.state?.revision,
  today: metrics.today,
  lifetime: metrics.lifetime,
}, null, 2));
