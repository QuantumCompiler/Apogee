import { useEffect, useRef } from 'react'

/**
 * The CLI's own interactive graph page (`graph export html --graph <g> -o
 * -`), in a sandboxed frame (design 2a; mod 3e serves it): `srcdoc`, scripts
 * allowed and no same origin, so it runs as it would on its own and can
 * reach nothing of the page around it. The captured page is inlined by the
 * build, so the built file still opens from disk with no request.
 */
export function EmbeddedGraph({ page, title, height = 420 }: { readonly page: string; readonly title: string; readonly height?: number }) {
  const frame = useRef<HTMLIFrameElement>(null)
  // Set once mounted, not in the markup: the page is the CLI's own, its words its own, and it never runs outside the sandbox.
  useEffect(() => {
    if (frame.current) frame.current.srcdoc = page
  }, [page])
  return <iframe ref={frame} title={title} sandbox="allow-scripts" style={{ display: 'block', width: '100%', height, border: '1px solid var(--line-border)', borderRadius: 'var(--radius-card)', background: 'var(--surface-card)' }} />
}
