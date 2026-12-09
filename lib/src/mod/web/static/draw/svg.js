// The charts' one DOM step (the mod's 3e): an SVG element description
// (charts/loss.js, charts/timeline.js: `{tag, attrs, children, text}`) made
// into SVG elements -- attributes set as attributes, text as text, never
// markup and never an inline style (the CSP allows the stylesheet alone).

const NS = 'http://www.w3.org/2000/svg'

/** The element a description describes, with its children. */
export function svgOf(description) {
  const element = document.createElementNS(NS, description.tag)
  for (const [key, value] of Object.entries(description.attrs ?? {})) {
    if (value === undefined || value === null || value === false) continue
    element.setAttribute(key, String(value))
  }
  if (description.text !== undefined) element.textContent = description.text
  for (const child of description.children ?? []) element.append(svgOf(child))
  return element
}
