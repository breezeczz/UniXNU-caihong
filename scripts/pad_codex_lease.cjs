// Control the original chat through the host's Codex App Server Unix socket.
const fs = require('node:fs');
const WebSocket = require('ws');

const request = JSON.parse(fs.readFileSync(0, 'utf8'));
const {socket, threadId, action, savedGoal, message} = request;
const ws = new WebSocket(`ws+unix://${socket}:/`);
const pending = new Map();
let nextId = 0;

function rpc(method, params) {
  const id = ++nextId;
  return new Promise((resolve, reject) => {
    pending.set(id, {resolve, reject});
    ws.send(JSON.stringify({id, method, params}), error => {
      if (error) reject(error);
    });
  });
}

ws.on('message', bytes => {
  const response = JSON.parse(bytes);
  const call = pending.get(response.id);
  if (!call) return;
  pending.delete(response.id);
  if (response.error) call.reject(new Error(response.error.message));
  else call.resolve(response.result);
});

function sameGoal(goal, saved) {
  return goal && saved && goal.createdAt === saved.createdAt && goal.objective === saved.objective;
}

function checkPausedGoal(goal) {
  if (savedGoal && (goal?.status !== 'paused' || !sameGoal(goal, savedGoal))) {
    throw new Error('The paused goal changed while waiting for the device');
  }
}

async function setGoalStatus(goal, status) {
  const {goal: updated} = await rpc('thread/goal/set', {threadId, status, origin: 'automatic'});
  if (!sameGoal(updated, goal) || updated.status !== status) {
    throw new Error(`Codex did not confirm the original goal as ${status}`);
  }
}

async function control() {
  await rpc('initialize', {clientInfo: {name: 'pad_device_lease', version: '1.0.0'}});
  ws.send(JSON.stringify({method: 'initialized'}));
  const {goal} = await rpc('thread/goal/get', {threadId});
  if (action === 'batteryPause') {
    const paused = goal?.status === 'active';
    if (paused) {
      await setGoalStatus(goal, 'paused');
      const temporary = `${request.goalRecord}.${process.pid}.tmp`;
      fs.writeFileSync(temporary, JSON.stringify({createdAt: goal.createdAt, objective: goal.objective}));
      fs.renameSync(temporary, request.goalRecord);
    }
    const {thread} = await rpc('thread/read', {threadId});
    if (thread.status.type !== 'active') return {paused};
    const {data} = await rpc('thread/turns/list', {
      threadId, limit: 1, sortDirection: 'desc', itemsView: 'notLoaded'
    });
    if (data[0]?.status !== 'inProgress') return {paused};
    await rpc('turn/interrupt', {threadId, turnId: data[0].id});
    return {paused, interrupted: true};
  }
  if (action === 'pause') {
    if (goal?.status === 'active') {
      await setGoalStatus(goal, 'paused');
      return {goal: {createdAt: goal.createdAt, objective: goal.objective}};
    }
    return {goal: goal?.status === 'paused' && sameGoal(goal, savedGoal) ? savedGoal : null};
  }

  checkPausedGoal(goal);
  if (goal?.status === 'active') {
    throw new Error('The chat has an active goal outside this lease request');
  }
  const {thread} = await rpc('thread/read', {threadId});
  if (thread.status.type === 'active') return {phase: 'busy'};
  if (thread.status.type === 'notLoaded') {
    const resumed = await rpc('thread/resume', {threadId, excludeTurns: true});
    if (resumed.thread.status.type === 'active') return {phase: 'busy'};
  } else if (!['idle', 'systemError'].includes(thread.status.type)) {
    throw new Error(`The chat cannot be resumed from ${thread.status.type}`);
  }

  const {turn} = await rpc('turn/start', {threadId, input: [{type: 'text', text: message}]});
  if (savedGoal) {
    const {goal: current} = await rpc('thread/goal/get', {threadId});
    checkPausedGoal(current);
    await setGoalStatus(current, 'active');
  }
  return {phase: 'started', turnId: turn.id};
}

function fail(error) {
  console.error(error.message);
  process.exitCode = 1;
  ws.terminate();
}

ws.on('error', fail);
ws.on('open', () => control().then(result => {
  console.log(JSON.stringify(result));
  ws.terminate();
}, fail));
