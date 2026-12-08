import { useEffect, useState } from 'react'
import { SheetHost } from '../../shell/Views/Hosts'
import type { ConnectionsSettings } from '../ViewModels/ConnectionsSettings'
import { ConnectionsPane, PairSheet } from '../Views/ConnectionsPane'
import { connectionsIn, presetWorld, setUpConnections } from './ConnectionsWorlds'
import type { ConnectionsPreset, ServerWorld } from './ConnectionsWorlds'

/**
 * Settings › Connections and the pair sheet on their own (the Apple apps'
 * APP-7a, drawn here first), each over the stand-in server's world, set up by
 * the person's own acts as the presets are, and each refusal the sheet says.
 */
const frame = { width: 820, padding: '8px 28px 32px', background: 'var(--surface-window)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)', fontSize: 'var(--t-body)', lineHeight: 1.5 } as const
const sheetFrame = { position: 'relative', width: 960, height: 560, background: 'var(--surface-window)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)' } as const

function useConnections(preset: ConnectionsPreset, world: ServerWorld = presetWorld(preset), then?: (model: ConnectionsSettings) => Promise<void>): ConnectionsSettings {
  const [state] = useState(() => ({ model: connectionsIn(world), setUp: undefined as Promise<void> | undefined }))
  useEffect(() => {
    // Once, however often the effect runs (React's StrictMode runs it twice).
    state.setUp ??= (async () => {
      await setUpConnections(state.model, preset)
      await then?.(state.model)
    })()
  }, [state, preset, then])
  return state.model
}

function Pane({ preset }: { readonly preset: ConnectionsPreset }) {
  const model = useConnections(preset)
  return (
    <div className="ap" data-theme="dark" style={frame}>
      <ConnectionsPane model={model} />
    </div>
  )
}

function Sheet({ preset, world, then }: { readonly preset: ConnectionsPreset; readonly world?: ServerWorld; readonly then?: (model: ConnectionsSettings) => Promise<void> }) {
  const model = useConnections(preset, world, then)
  const sheet = model.face().sheet
  return (
    <div className="ap" data-theme="dark" style={sheetFrame}>
      <SheetHost
        title={sheet.title}
        width={520}
        right={[
          { label: 'Cancel', run: () => {} },
          sheet.step === 'compare' ? { label: 'Pair', kind: 'btn-p', run: () => {}, disabled: !sheet.canPair } : { label: 'Connect', kind: 'btn-p', run: () => {}, disabled: !sheet.canConnect },
        ]}
      >
        <PairSheet model={model} />
      </SheetHost>
    </div>
  )
}

/** studio.local paired and tested, This Mac in use. */
export const ServerPaired = () => <Pane preset="connections" />

/** Nothing paired: This Mac alone, and how to start. */
export const NothingPaired = () => <Pane preset="connections-empty" />

/** studio.local in use. */
export const ServerInUse = () => <Pane preset="on-server" />

/** Pair…, by its code, filled in. */
export const PairByCode = () => <Sheet preset="pair-code" />

/** Pair…, by its QR code, read. */
export const PairByQRCode = () => <Sheet preset="pair-qr" />

/** Step 2: the server's name and the pin's first groups, to compare. */
export const PairCompare = () => <Sheet preset="pair-confirm" />

/** Refused: a dev server for the release app. */
export const RefusedWrongChannel = () => <Sheet preset="pair-wrong-channel" />

/** Refused: this Mac itself. */
export const RefusedThisMac = () => <Sheet preset="pair-own-mac" />

/** Refused: a code the server would not take. */
export const RefusedCode = () => <Sheet preset="pair-code" then={async (model) => {
  model.typeCode('AAAAA-BBBBB')
  await model.connect()
  await model.pair()
}} />

/** Refused: a server with no TLS identity, in its words. */
export const RefusedNoIdentity = () => <Sheet preset="pair-confirm" world="noIdentity" then={(model) => model.pair()} />

/** Refused: an address that does not answer. */
export const RefusedUnreachable = () => <Sheet preset="pair-code" world="gone" then={(model) => model.connect()} />
