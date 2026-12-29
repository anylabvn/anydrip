#!/usr/bin/env node
// Repeatable loopback load test for AnyDrip gateway capacity.
//
// Modes:
//   input  client -> gateway input relay -> fake 9Router (loopback)
//   full   client -> input relay -> fake 9Router -> bridge -> output relay -> fake provider
//
// Everything runs on 127.0.0.1 with temporary state. Ports come from 22400..22499 by default so a
// run never touches a live gateway or the console fixture server.
//
//   node tests/load/load.mjs out/work/anydrip.exe --mode input --concurrency 100 --seconds 30
//   node tests/load/load.mjs out/work/anydrip.exe --mode full --concurrency 100 --seconds 30 --report r.json

import http from 'node:http';
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const HOST = '127.0.0.1';
const SELF = fileURLToPath(import.meta.url);
const ROOT = path.resolve(path.dirname(SELF), '../..');
const GOOD = '{"choices":[{"message":{"content":"ok"},"finish_reason":"stop"}]}';
const STREAM = 'data: {"choices":[{"delta":{"content":"ok"}}]}\n\ndata: [DONE]\n\n';
const CHAT = '/v1/chat/completions';

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function parseArgs(argv) {
  const args = { exe: null, mode: 'input', concurrency: 50, clients: 2, seconds: 30, warmup: 3,
    timeout: 30, connections: 1024, bodyBytes: 256, upstream: 'json', upstreamDelayMs: 0,
    report: null, ports: '22400-22499' };
  const values = { '--mode': 'mode', '--concurrency': 'concurrency', '--clients': 'clients',
    '--seconds': 'seconds', '--warmup': 'warmup', '--timeout': 'timeout', '--connections': 'connections',
    '--body-bytes': 'bodyBytes', '--upstream': 'upstream', '--upstream-delay-ms': 'upstreamDelayMs',
    '--report': 'report', '--ports': 'ports' };
  for (let i = 0; i < argv.length; i++) {
    const key = argv[i];
    if (values[key]) {
      const raw = argv[++i];
      const name = values[key];
      args[name] = ['mode', 'upstream', 'report', 'ports'].includes(name) ? raw : Number(raw);
    } else if (!args.exe) {
      args.exe = path.resolve(key);
    } else {
      throw new Error(`unknown option ${key}`);
    }
  }
  if (!args.exe) throw new Error('usage: load.mjs <anydrip.exe> [options]');
  return args;
}

function freePorts(count, range) {
  const [low, high] = range.split('-').map(Number);
  return new Promise((resolve, reject) => {
    const found = [];
    let port = low;
    const next = () => {
      if (found.length === count) return resolve(found);
      if (port > high) return reject(new Error(`need ${count} free ports in ${range}`));
      const probe = net.createServer();
      probe.once('error', () => { port++; next(); });
      probe.listen(port, HOST, () => {
        const chosen = port++;
        probe.close(() => { found.push(chosen); next(); });
      });
    };
    next();
  });
}

function control(admin, op, fields = {}) {
  return new Promise((resolve, reject) => {
    const body = Buffer.from(JSON.stringify({ op, ...fields }));
    const req = http.request({ host: HOST, port: admin, method: 'POST', path: '/control', agent: false,
      headers: { 'Content-Type': 'application/json', 'Content-Length': body.length, 'X-AnyDrip': '1' } },
      (res) => {
        const chunks = [];
        res.on('data', (c) => chunks.push(c));
        res.on('end', () => {
          const text = Buffer.concat(chunks).toString();
          if (res.statusCode !== 200) return reject(new Error(`${op}: ${res.statusCode} ${text}`));
          resolve(JSON.parse(text));
        });
      });
    req.on('error', reject);
    req.end(body);
  });
}

async function waitPort(port, seconds) {
  const deadline = Date.now() + seconds * 1000;
  while (Date.now() < deadline) {
    const ok = await new Promise((resolve) => {
      const socket = net.connect(port, HOST);
      socket.once('connect', () => { socket.destroy(); resolve(true); });
      socket.once('error', () => resolve(false));
    });
    if (ok) return true;
    await sleep(25);
  }
  return false;
}

function percentile(ordered, fraction) {
  if (!ordered.length) return null;
  const index = Math.min(ordered.length - 1, Math.max(0, Math.round(fraction * (ordered.length - 1))));
  return Math.round(ordered[index] * 100) / 100;
}

// ---------------------------------------------------------------------------------------------------
// Client child process: runs `concurrency` workers and prints one JSON summary line.
// ---------------------------------------------------------------------------------------------------
async function runClient(spec) {
  const agent = new http.Agent({ keepAlive: false, maxSockets: spec.concurrency + 16 });
  const body = Buffer.from(spec.body);
  const headers = { ...spec.headers, 'Content-Type': 'application/json', 'Content-Length': body.length };
  const started = performance.now();
  const measureFrom = started + spec.warmup * 1000;
  const deadline = measureFrom + spec.seconds * 1000;
  const latencies = [];
  const statuses = {};
  const errors = {};
  let requests = 0;
  let ok = 0;

  const one = () => new Promise((resolve) => {
    const t0 = performance.now();
    let settled = false;
    const finish = (status, error) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      const now = performance.now();
      if (now >= measureFrom) {
        requests++;
        const key = String(status);
        statuses[key] = (statuses[key] || 0) + 1;
        if (status === 200) { ok++; latencies.push(now - t0); }
        if (error) errors[error] = (errors[error] || 0) + 1;
      }
      resolve();
    };
    const req = http.request({ host: HOST, port: spec.port, method: 'POST', path: spec.path, agent, headers },
      (res) => {
        res.resume();
        res.on('end', () => finish(res.statusCode, null));
        res.on('error', (error) => finish(0, error.code || error.message));
      });
    const timer = setTimeout(() => req.destroy(new Error('timeout')), spec.timeout * 1000);
    req.on('error', (error) => finish(0, error.code || error.message));
    req.end(body);
  });

  const worker = async () => { while (performance.now() < deadline) await one(); };
  const cpuStart = process.cpuUsage();
  await Promise.all(Array.from({ length: spec.concurrency }, worker));
  const cpu = process.cpuUsage(cpuStart);
  const cpuPercent = Math.round(((cpu.user + cpu.system) / 1000 / (performance.now() - started)) * 1000) / 10;
  agent.destroy();
  process.stdout.write(JSON.stringify({ requests, ok, statuses, errors, latencies, cpuPercent }));
  process.exit(0);
}

// ---------------------------------------------------------------------------------------------------
// Primary process: fake upstream, gateway, client children, monitor sampling.
// ---------------------------------------------------------------------------------------------------
async function main() {
  const args = parseArgs(process.argv.slice(2));
  const [api, admin, routerPort, providerPort] = await freePorts(4, args.ports);
  const state = fs.mkdtempSync(path.join(os.tmpdir(), 'anydrip-load-'));
  const env = { ...process.env, ANYDRIP_KEY_LOAD: 'load-key' };
  const upstreamRequests = { count: 0 };
  let bridge = null;
  let gateway = null;
  const servers = [];

  const respond = (res, status, type, payload) => {
    res.writeHead(status, { 'Content-Type': type, 'Content-Length': Buffer.byteLength(payload) });
    res.end(payload);
  };

  const makeUpstream = (forward) => http.createServer((req, res) => {
    const chunks = [];
    req.on('data', (c) => chunks.push(c));
    req.on('end', async () => {
      const body = Buffer.concat(chunks);
      upstreamRequests.count++;
      if (args.upstreamDelayMs) await sleep(args.upstreamDelayMs);
      if (forward) {
        const result = await forward(req, body);
        return respond(res, result.status, result.type, result.body);
      }
      const stream = args.upstream === 'stream';
      respond(res, 200, stream ? 'text/event-stream' : 'application/json', stream ? STREAM : GOOD);
    });
  });

  const listen = (server, port) => new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(port, HOST, () => resolve(server));
  });

  try {
    if (args.mode === 'full') {
      const provider = makeUpstream(null);
      servers.push(provider);
      await listen(provider, providerPort);
    }
    const router = makeUpstream(args.mode === 'full' ? async (req, body) => {
      // Only the inference surface reaches the bridge; 9Router's own management calls stay local.
      if (!req.url.startsWith('/v1/'))
        return { status: 404, type: 'application/json', body: '{"error":"not_found"}' };
      if (!bridge) return { status: 502, type: 'application/json', body: '{"error":"no_bridge"}' };
      return bridge(req, body);
    } : null);
    servers.push(router);
    await listen(router, routerPort);

    gateway = spawn(args.exe, ['--port', String(api), '--admin', String(admin), '--state', state,
      '--router', `http://${HOST}:${routerPort}`, '--probe', 'http://127.0.0.1:1/health', '--sources', state,
      '--ui', path.join(ROOT, 'apps/console'), '--connections', String(args.connections)],
      { env, stdio: ['ignore', 'ignore', 'ignore'] });
    if (!(await waitPort(admin, 20))) throw new Error('gateway did not start');

    if (args.mode === 'full') {
      await control(admin, 'settings', { values: { 'fleet.reconcileSec': 1, 'fleet.backoffMs': 100,
        'proxy.reserve': 0 } });
      const saved = await control(admin, 'fleets', { action: 'save', fleet: {
        name: 'Lab', count: 1,
        upstream: { kind: 'openai-compatible', apiType: 'chat',
          baseUrl: `http://${HOST}:${providerPort}/v1`, keyEnv: 'ANYDRIP_KEY_LOAD', models: ['test'] },
        proxy: { mode: 'direct' } } });
      const fleetId = saved.fleet.id;
      const { DatabaseSync } = await import('node:sqlite');
      let credential = null;
      for (let i = 0; i < 200 && !credential; i++) {
        try {
          const db = new DatabaseSync(path.join(state, 'gateway.sqlite'));
          const row = db.prepare('SELECT v FROM data WHERE k=?').get(`fleet:${fleetId}`);
          db.close();
          if (row) credential = JSON.parse(row.v).credential;
        } catch { /* database still opening */ }
        if (!credential) await sleep(50);
      }
      if (!credential) throw new Error('fleet credential was not stored');
      const bridgeAgent = new http.Agent({ keepAlive: false, maxSockets: 4096 });
      bridge = (req, body) => new Promise((resolve) => {
        const headers = { 'Content-Type': req.headers['content-type'] || 'application/json',
          'Content-Length': body.length, Authorization: `Bearer ${credential}`, Connection: 'close' };
        if (req.headers['x-anydrip-trace']) headers['X-AnyDrip-Trace'] = req.headers['x-anydrip-trace'];
        const out = http.request({ host: HOST, port: admin, method: req.method,
          path: `/bridge/${fleetId}${req.url}`, headers, agent: bridgeAgent }, (res) => {
          const chunks = [];
          res.on('data', (c) => chunks.push(c));
          res.on('end', () => resolve({ status: res.statusCode,
            type: res.headers['content-type'] || 'application/json', body: Buffer.concat(chunks) }));
        });
        out.on('error', () => resolve({ status: 502, type: 'application/json', body: '{"error":"bridge"}' }));
        out.end(body);
      });
      for (let i = 0; i < 200; i++) {
        const fleets = (await control(admin, 'fleets')).fleets;
        if (fleets.length && fleets[0].phase === 'ready') break;
        await sleep(50);
      }
    }

    const settings = {
      'input.maxActive': Math.min(args.concurrency, 128),
      'input.maxPerSecond': 0, 'input.maxPerMinute': 0,
      'input.queueSize': Math.min(1000, Math.max(100, args.concurrency)),
      'input.memoryMiB': 2048, 'input.responseBufferKiB': 1024,
      'router.retries': 0, 'system.seriesStepSec': 5,
    };
    await control(admin, 'settings', { values: settings });

    const body = JSON.stringify({ model: args.mode === 'full' ? 'Lab/test' : 'oc/lab',
      messages: [{ role: 'user', content: 'x'.repeat(args.bodyBytes) }] });
    const perClient = Math.max(1, Math.floor(args.concurrency / args.clients));
    const totalConcurrency = perClient * args.clients;
    const spec = { port: api, path: CHAT, body, headers: { 'X-AnyDrip-Harness': 'load' },
      concurrency: perClient, seconds: args.seconds, warmup: args.warmup, timeout: args.timeout };

    const samples = [];
    let sampling = true;
    const upstreamCpuStart = process.cpuUsage();
    const upstreamStarted = performance.now();
    const sampler = (async () => {
      while (sampling) {
        try {
          const snapshot = await control(admin, 'monitor');
          samples.push({ cpu: snapshot.process.cpu, ramMiB: snapshot.process.ramMiB,
            active: snapshot.input.active, queued: snapshot.input.queued,
            reserved: snapshot.input.reservedBytes });
        } catch { /* sampling must never break the run */ }
        await sleep(1000);
      }
    })();

    const started = performance.now();
    const children = Array.from({ length: args.clients }, () => new Promise((resolve, reject) => {
      const child = spawn(process.execPath, [SELF, 'client', JSON.stringify(spec)],
        { stdio: ['ignore', 'pipe', 'ignore'] });
      let out = '';
      child.stdout.on('data', (d) => { out += d; });
      const guard = setTimeout(() => child.kill(), (args.warmup + args.seconds + 30) * 1000);
      child.on('close', (code) => {
        clearTimeout(guard);
        if (code !== 0) return reject(new Error(`client exited ${code}`));
        try { resolve(JSON.parse(out)); } catch (error) { reject(error); }
      });
    }));
    const results = await Promise.all(children);
    const elapsed = (performance.now() - started) / 1000;
    const upstreamCpu = process.cpuUsage(upstreamCpuStart);
    const upstreamCpuPercent = Math.round(((upstreamCpu.user + upstreamCpu.system) / 1000 /
      (performance.now() - upstreamStarted)) * 1000) / 10;
    sampling = false;
    await sampler;
    const after = await control(admin, 'monitor');

    const latencies = [];
    const statuses = {};
    const errors = {};
    let requests = 0, ok = 0, clientCpu = 0;
    for (const result of results) {
      requests += result.requests;
      ok += result.ok;
      clientCpu += result.cpuPercent || 0;
      for (const [key, value] of Object.entries(result.statuses)) statuses[key] = (statuses[key] || 0) + value;
      for (const [key, value] of Object.entries(result.errors)) errors[key] = (errors[key] || 0) + value;
      for (const ms of result.latencies) latencies.push(ms);
    }
    latencies.sort((a, b) => a - b);
    const measured = elapsed - args.warmup;
    const report = {
      mode: args.mode,
      concurrency: totalConcurrency,
      clients: args.clients,
      seconds: Math.round(measured * 100) / 100,
      requests,
      ok,
      rps: Math.round((requests / measured) * 10) / 10,
      okRps: Math.round((ok / measured) * 10) / 10,
      errorRate: Math.round((1 - ok / Math.max(1, requests)) * 10000) / 10000,
      statuses,
      errors,
      latencyMs: { p50: percentile(latencies, 0.5), p95: percentile(latencies, 0.95),
        p99: percentile(latencies, 0.99), max: latencies.length ? Math.round(latencies.at(-1) * 100) / 100 : null },
      gateway: {
        cpuAvg: Math.round((samples.reduce((a, s) => a + s.cpu, 0) / Math.max(1, samples.length)) * 10) / 10,
        cpuMax: Math.round(Math.max(0, ...samples.map((s) => s.cpu)) * 10) / 10,
        ramMaxMiB: Math.max(0, ...samples.map((s) => s.ramMiB)),
        reservedMax: Math.max(0, ...samples.map((s) => s.reserved)),
        activeMax: Math.max(0, ...samples.map((s) => s.active)),
        queuedMax: Math.max(0, ...samples.map((s) => s.queued)),
      },
      upstreamRequests: upstreamRequests.count,
      upstreamCpuPercent,
      clientCpuPercent: Math.round(clientCpu * 10) / 10,
      settings,
      gatewayTotals: {
        input: after.input.totals,
        router: after.router.totals,
        output: after.output.http.totals,
        rejections: after.input.rejections,
        inputLatency: after.input.latency,
        routerLatency: after.router.latency,
        outputLatency: after.output.http.latency,
      },
    };
    console.log(JSON.stringify(report, null, 2));
    if (args.report) fs.writeFileSync(args.report, JSON.stringify(report, null, 2));
  } finally {
    if (gateway) {
      gateway.kill();
      await new Promise((resolve) => { gateway.once('exit', resolve); setTimeout(resolve, 3000); });
    }
    for (const server of servers) server.close();
    await sleep(100);
    try { fs.rmSync(state, { recursive: true, force: true }); } catch { /* best effort */ }
  }
}

if (process.argv[2] === 'client') {
  runClient(JSON.parse(process.argv[3])).catch((error) => { console.error(error); process.exit(1); });
} else {
  main().catch((error) => { console.error(error); process.exit(1); });
}
