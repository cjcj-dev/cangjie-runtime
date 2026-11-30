#!/usr/bin/env node
// A test-owned launcher: record the real compiler result, without caching it.
import { spawnSync } from 'node:child_process';
import { appendFileSync } from 'node:fs';
import 'zx';

const [compiler, ...args] = process.argv.slice(2);
const result = spawnSync(compiler, args, { stdio: 'inherit' });
appendFileSync(process.env.CJ_CACHE_TEST_LOG, `${JSON.stringify({
  launcher: process.argv[1], compiler, args, cwd: process.cwd(),
  rc: result.status, error: result.error?.message, signal: result.signal,
})}\n`);
process.exit(result.status ?? 127);
