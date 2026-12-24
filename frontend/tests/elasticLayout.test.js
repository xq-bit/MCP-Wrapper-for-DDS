import test from 'node:test'
import assert from 'node:assert/strict'
import { setTimeout as delay } from 'node:timers/promises'
import cytoscape from 'cytoscape'
import { createElasticLayout } from '../src/components/elasticLayout.js'

function setup(t) {
  const cy = cytoscape({ headless: true, styleEnabled: true, layout: { name: 'preset' }, elements: [
    { data: { id: 'a' }, position: { x: 400, y: 285 } },
    { data: { id: 'b' }, position: { x: 600, y: 285 } },
    { data: { id: 'ab', source: 'a', target: 'b', kind: 'owns' } },
  ] })
  let runs = 0
  let settled = false
  const layout = createElasticLayout(cy, { onRunning: (running) => { if (running) { runs++; settled = false } }, onSettled: () => { settled = true } })
  layout.sync({ reset: true })
  t.after(() => { layout.destroy(); cy.destroy() })
  return { cy, layout, runs: () => runs, settled: () => settled }
}
const position = (node) => ({ ...node.position() })
const distance = (a, b) => Math.hypot(a.x - b.x, a.y - b.y)

test('dragging pulls a neighbor, keeps the held node at the pointer, and releases it', async (t) => {
  const { cy, layout } = setup(t)
  layout.setEnabled(false)
  const a = cy.getElementById('a'), b = cy.getElementById('b')
  const before = position(b)
  a.emit('grab')
  a.position({ x: 150, y: 100 }).emit('drag')
  layout.setEnabled(true)
  await delay(350)
  assert.deepEqual(position(a), { x: 150, y: 100 })
  assert.ok(distance(before, position(b)) > 5, 'neighbor should respond to spring force')
  a.emit('free')
  await delay(300)
  assert.ok(distance(position(a), { x: 150, y: 100 }) > 5, 'released node should settle freely')
})

test('pins survive topology updates; pause and destroy stop movement', async (t) => {
  const { cy, layout } = setup(t)
  const a = cy.getElementById('a')
  layout.setPinned('a', true)
  const pinned = position(a)
  cy.add([{ data: { id: 'c' }, position: { x: 480, y: 310 } }, { data: { id: 'bc', source: 'b', target: 'c' } }])
  layout.sync()
  await delay(250)
  assert.deepEqual(position(a), pinned)
  layout.setEnabled(false)
  const paused = cy.nodes().map(position)
  await delay(100)
  assert.deepEqual(cy.nodes().map(position), paused)
  layout.setPinned('a', false)
  layout.setEnabled(true)
  await delay(150)
  assert.ok(distance(position(a), pinned) > 0.1)
  layout.destroy()
  const stopped = cy.nodes().map(position)
  await delay(100)
  assert.deepEqual(cy.nodes().map(position), stopped)
})

test('metadata refresh preserves positions and viewport without reheating; removed links are safe', (t) => {
  const { cy, layout, runs } = setup(t)
  layout.setEnabled(false)
  cy.zoom(0.8); cy.pan({ x: 25, y: 50 })
  const before = cy.nodes().map(position), runCount = runs()
  cy.getElementById('a').data('info', { state: 'updated' })
  assert.equal(layout.sync(), false)
  assert.equal(runs(), runCount)
  assert.deepEqual(cy.nodes().map(position), before)
  assert.equal(cy.zoom(), 0.8)
  assert.deepEqual(cy.pan(), { x: 25, y: 50 })
  cy.getElementById('b').remove()
  assert.doesNotThrow(() => layout.sync())
  assert.equal(cy.edges().length, 0)
})

test('removing a dragged node cools the simulation instead of keeping it alive', async (t) => {
  const { cy, layout, settled } = setup(t)
  cy.getElementById('b').emit('grab').remove()
  layout.sync()
  // One-node topology remains finite and settles after the drag target disappears.
  const deadline = Date.now() + 15000
  while (!settled() && Date.now() < deadline) await delay(50)
  assert.ok(settled(), 'simulation must stop after the dragged node is removed')
  assert.ok(Number.isFinite(cy.getElementById('a').position('x')))
})
