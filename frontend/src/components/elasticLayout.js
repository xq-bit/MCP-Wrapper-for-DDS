import { forceCollide, forceLink, forceManyBody, forceSimulation, forceX, forceY } from 'd3-force'

// Cytoscape owns rendering and input; D3 owns only transient layout coordinates.
// Never pass API objects into D3: its simulation mutates nodes and links in place.
export function createElasticLayout(cy, { onRunning = () => {}, onSettled = () => {} } = {}) {
  let nodes = new Map()
  let signature = ''
  let enabled = true
  let destroyed = false
  const dragging = new Set()
  const links = forceLink().id((node) => node.id)
    .distance((edge) => edge.kind === 'binds' ? 205 : 180)
    .strength((edge) => edge.kind === 'binds' ? 0.12 : 0.28)
  const simulation = forceSimulation().stop()
    .alphaDecay(0.025)
    .velocityDecay(0.32)
    .force('link', links)
    .force('charge', forceManyBody().strength(-1100).distanceMax(1400))
    .force('collision', forceCollide((node) => node.radius).strength(0.9).iterations(2))
    // Weak positional forces keep the graph near its original centre without
    // translating every node when a single node is held under the pointer.
    .force('x', forceX(500).strength(0.012))
    .force('y', forceY(285).strength(0.012))
    .on('tick', render)
    .on('end', () => { onRunning(false); onSettled() })

  function render() {
    if (destroyed) return
    cy.nodes().positions((element) => {
      const node = nodes.get(element.id())
      return !node || dragging.has(node.id) ? element.position() : { x: node.x, y: node.y }
    })
  }

  function reheat(alpha = 0.45) {
    if (!enabled || destroyed) return
    simulation.alpha(Math.max(simulation.alpha(), alpha))
      .alphaTarget(dragging.size ? 0.22 : 0).restart()
    onRunning(true)
  }

  function hold(event) {
    const node = nodes.get(event.target.id())
    if (!node) return
    const position = event.target.position()
    node.x = node.fx = position.x
    node.y = node.fy = position.y
    node.vx = node.vy = 0
    dragging.add(node.id)
    reheat()
  }

  function release(event) {
    const node = nodes.get(event.target.id())
    if (!node) return
    const position = event.target.position()
    node.x = position.x
    node.y = position.y
    node.fx = node.pinned ? position.x : null
    node.fy = node.pinned ? position.y : null
    dragging.delete(node.id)
    reheat()
  }

  cy.on('grab drag', 'node', hold)
  cy.on('free', 'node', release)

  return {
    sync({ reset = false } = {}) {
      const nextSignature = JSON.stringify([
        cy.nodes().map((node) => node.id()).sort(),
        cy.edges().map((edge) => [edge.id(), edge.data('source'), edge.data('target'), edge.data('kind')]).sort(),
      ])
      if (!reset && signature === nextSignature) return false
      signature = nextSignature
      simulation.stop()
      if (reset) { nodes.clear(); dragging.clear() }
      const nextNodes = new Map()
      cy.nodes().forEach((element) => {
        const node = nodes.get(element.id()) ?? { id: element.id(), ...element.position() }
        node.radius = Math.hypot(element.outerWidth(), element.outerHeight()) / 2 + 12
        nextNodes.set(node.id, node)
      })
      nodes = nextNodes
      for (const id of dragging) if (!nodes.has(id)) dragging.delete(id)
      // Clear old links before replacing nodes so removed endpoints cannot linger.
      links.links([])
      simulation.nodes([...nodes.values()])
      links.links(cy.edges().map((edge) => ({
        source: edge.data('source'), target: edge.data('target'), kind: edge.data('kind'),
      })))
      if (reset) {
        simulation.alpha(1).tick(35)
        render()
      }
      reheat(reset ? 0.7 : 0.4)
      return true
    },
    setEnabled(value) {
      enabled = value
      if (enabled) reheat()
      else { simulation.stop(); onRunning(false) }
    },
    setPinned(id, pinned) {
      const node = nodes.get(id)
      if (!node) return
      node.pinned = pinned
      node.fx = pinned ? node.x : null
      node.fy = pinned ? node.y : null
      cy.getElementById(id).toggleClass('pinned', pinned)
      reheat()
    },
    destroy() {
      destroyed = true
      simulation.stop().on('tick', null).on('end', null)
      cy.off('grab drag', 'node', hold)
      cy.off('free', 'node', release)
      nodes.clear()
      dragging.clear()
    },
  }
}
