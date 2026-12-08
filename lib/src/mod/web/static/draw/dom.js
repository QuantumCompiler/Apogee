// The page's one way to make an element: its tag, its classes and
// attributes, and its children -- text set as text (`textContent` by way of
// text nodes), never as HTML, so a document's words are never markup. No
// inline style: the CSP's style-src 'self' allows the stylesheet alone.

/**
 * `h('p', {class: 'muted'}, 'words', child)`: an element. `class` takes a
 * string (falsy parts dropped from an array); every other key is an
 * attribute, left out when undefined or false.
 */
export function h(tag, attributes = {}, ...children) {
  const element = document.createElement(tag)
  for (const [key, value] of Object.entries(attributes)) {
    if (value === undefined || value === false || value === null) continue
    if (key === 'class') element.className = Array.isArray(value) ? value.filter(Boolean).join(' ') : value
    else element.setAttribute(key, value === true ? '' : String(value))
  }
  for (const child of children.flat()) {
    if (child === undefined || child === null || child === false) continue
    element.append(typeof child === 'string' ? document.createTextNode(child) : child)
  }
  return element
}

/** A `<button type="button">` saying `label`, `onPress` on its click (a listener, never an inline handler). */
export function button(label, onPress, attributes = {}) {
  const element = h('button', { type: 'button', class: 'btn', ...attributes }, label)
  element.addEventListener('click', onPress)
  return element
}
