#!/usr/bin/env node
// Automated headful Chrome CDP runner for BrowserBench (Speedometer 3.1 & MotionMark 1.3).
// Requires Node.js >= 22 (built-in WebSocket + fetch) and Chrome launched with --remote-debugging-port.
import fs from 'node:fs';

const args = process.argv.slice(2);
const suite = args[0] || 'speedometer'; // 'speedometer' | 'motionmark'
const port = Number(args[1] || 9222);
const outJson = args[2] || '';

const URLS = {
  speedometer: 'https://browserbench.org/Speedometer3.1/?startAutomatically',
  motionmark: 'https://browserbench.org/MotionMark1.3/',
};

if (!URLS[suite]) {
  console.error(`Unknown suite: ${suite} (use speedometer | motionmark)`);
  process.exit(2);
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function getTarget(url) {
  for (let i = 0; i < 40; i++) {
    try {
      const res = await fetch(`http://127.0.0.1:${port}/json/new?${encodeURIComponent(url)}`, { method: 'PUT' });
      if (res.ok) return await res.json();
    } catch {}
    await sleep(250);
  }
  throw new Error(`Chrome CDP not reachable on port ${port}`);
}

class CDP {
  constructor(wsUrl) {
    this.ws = new WebSocket(wsUrl);
    this.nextId = 1;
    this.pending = new Map();
    this.ready = new Promise((resolve, reject) => {
      this.ws.addEventListener('open', resolve, { once: true });
      this.ws.addEventListener('error', reject, { once: true });
    });
    this.ws.addEventListener('message', (ev) => {
      const msg = JSON.parse(String(ev.data));
      if (msg.id && this.pending.has(msg.id)) {
        const { resolve, reject } = this.pending.get(msg.id);
        this.pending.delete(msg.id);
        if (msg.error) reject(new Error(JSON.stringify(msg.error)));
        else resolve(msg.result);
      }
    });
  }
  async send(method, params = {}) {
    await this.ready;
    const id = this.nextId++;
    const p = new Promise((resolve, reject) => this.pending.set(id, { resolve, reject }));
    this.ws.send(JSON.stringify({ id, method, params }));
    return p;
  }
  async evalJS(expression) {
    const res = await this.send('Runtime.evaluate', {
      expression,
      awaitPromise: true,
      returnByValue: true,
    });
    if (res.exceptionDetails) {
      throw new Error(`JS exception: ${JSON.stringify(res.exceptionDetails)}`);
    }
    return res.result?.value;
  }
  close() {
    try { this.ws.close(); } catch {}
  }
}

async function runSpeedometer(cdp) {
  console.log('Speedometer 3.1 loading (?startAutomatically)...');
  const t0 = Date.now();
  let clickedFallback = false;
  for (let i = 0; i < 420; i++) {
    await sleep(1000);
    const st = await cdp.evalJS(`(() => {
      const hash = location.hash;
      const scoreEl = document.querySelector('#result-number');
      const scoreText = scoreEl ? scoreEl.textContent.trim() : '';
      const confEl = document.querySelector('#confidence-number');
      const progEl = document.querySelector('#info-label');
      const progText = progEl ? progEl.textContent.trim() : '';
      const hasClient = !!(window.benchmarkClient && typeof window.benchmarkClient.start === 'function');
      const isDone = (hash === '#summary' || scoreText.length > 0) && scoreText.length > 0;
      if (!isDone) {
        return { done: false, hash, progText, hasClient, readyState: document.readyState };
      }
      let metrics = null;
      try {
        if (window.benchmarkClient && window.benchmarkClient._metrics) {
          metrics = {};
          for (const [k, v] of Object.entries(window.benchmarkClient._metrics)) {
            metrics[k] = { mean: v.mean, min: v.min, max: v.max, geomean: v.geomean, unit: v.unit };
          }
        }
      } catch {}
      return {
        done: true,
        score: scoreText,
        confidence: confEl ? confEl.textContent.trim() : '',
        metrics,
      };
    })()`);
    if (st.done) {
      const elapsedSec = ((Date.now() - t0) / 1000).toFixed(1);
      const result = { suite: 'Speedometer3.1', elapsedSec: Number(elapsedSec), ...st };
      console.log(`Speedometer 3.1 DONE in ${elapsedSec}s: score=${st.score} ${st.confidence}`);
      return result;
    }
    if (!clickedFallback && i >= 6 && st.hash === '' && st.progText === '' && st.readyState === 'complete') {
      clickedFallback = true;
      await cdp.evalJS(`(() => {
        if (window.benchmarkClient && typeof window.benchmarkClient.start === 'function') {
          window.benchmarkClient.start();
        } else {
          document.querySelector('.start-tests-button')?.click();
        }
      })()`);
      console.log('Triggered Speedometer fallback start');
    }
    if (i % 10 === 0) console.log(`  [t=${i}s] hash=${st.hash} prog="${st.progText}"`);
  }
  throw new Error('Speedometer 3.1 timed out after 420s');
}

async function runMotionMark(cdp) {
  // Wait for MotionMark's asynchronous 300-frame determineFrameRate() to complete
  // (#frame-rate-label populated and #start-button enabled) before starting; clicking early
  // before onload/initialize() finishes races with frameRateDeterminationComplete() mutating
  // benchmarkDefaultParameters["frame-rate"] in-place (60 -> 144), collapsing subtests 2..9 to 1.00.
  for (let i = 0; i < 60; i++) {
    const ready = await cdp.evalJS(`(() => {
      const b = document.querySelector('#start-button');
      const lbl = (document.querySelector('#frame-rate-label')?.textContent || '').replace(/\\u00a0/g, '').trim();
      return !!(b && !b.disabled && lbl.length > 0 && typeof window.benchmarkController !== 'undefined');
    })()`);
    if (ready) break;
    await sleep(500);
  }
  const detectedHz = await cdp.evalJS(`window.benchmarkController?.benchmarkDefaultParameters?.["frame-rate"] || 0`);
  await cdp.evalJS(`document.querySelector('#start-button').click()`);
  console.log(`MotionMark 1.3 started via #start-button click (detected frame-rate=${detectedHz} Hz)...`);
  const t0 = Date.now();
  for (let i = 0; i < 420; i++) {
    await sleep(1500);
    const st = await cdp.evalJS(`(() => {
      const resultsSec = document.querySelector('#results');
      const scoreEl = document.querySelector('#results .score');
      const scoreText = scoreEl ? scoreEl.textContent.trim() : '';
      const isDone = resultsSec && resultsSec.classList.contains('selected') && scoreText.length > 0;
      const curClass = document.body.className || '';
      const runningSec = document.querySelector('#running')?.className || '';
      if (!isDone) return { done: false, curClass, runningSec };
      const rows = [...document.querySelectorAll('#results-score tr')].map(tr =>
        [...tr.querySelectorAll('td,th')].map(td => td.textContent.trim())
      ).filter(r => r.length >= 2);
      const dataRows = [...document.querySelectorAll('#results-data tr')].map(tr =>
        [...tr.querySelectorAll('td,th')].map(td => td.textContent.trim())
      ).filter(r => r.length >= 2);
      return {
        done: true,
        score: scoreText,
        confidence: document.querySelector('#results .confidence')?.textContent?.trim() || '',
        rows,
        dataRows,
      };
    })()`);
    if (st.done) {
      const elapsedSec = ((Date.now() - t0) / 1000).toFixed(1);
      const result = { suite: 'MotionMark1.3', elapsedSec: Number(elapsedSec), ...st };
      console.log(`MotionMark 1.3 DONE in ${elapsedSec}s: score=${st.score} ${st.confidence}`);
      return result;
    }
    if (i % 15 === 0) console.log(`  [t=${Math.round((Date.now() - t0) / 1000)}s] running (${st.runningSec})`);
  }
  throw new Error('MotionMark 1.3 timed out after 420s');
}

const target = await getTarget(URLS[suite]);
const cdp = new CDP(target.webSocketDebuggerUrl);
await cdp.send('Page.enable');
await cdp.send('Runtime.enable');
await cdp.send('Page.bringToFront');
await sleep(2000);

let result;
try {
  result = suite === 'speedometer' ? await runSpeedometer(cdp) : await runMotionMark(cdp);
} finally {
  cdp.close();
}

if (outJson) {
  fs.writeFileSync(outJson, JSON.stringify(result, null, 2) + '\n');
}
console.log(JSON.stringify(result, null, 2));
