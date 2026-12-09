/**
 * The Apogee Server window's keys (the Apple apps' APP-10a, drawn here
 * first): its own, taken only while it is the focused window, so they never
 * collide with the harness window's ⌘1–⌘0. ⌘1–⌘6 go to its six places, in
 * the sidebar's order. The way in, ⌥⌘S, is the harness's Apogee menu's, on
 * the Mac that serves; Settings › Keyboard lists it (the shell's key map).
 */

/** The window's six places, in the sidebar's order. */
export const serverPlaces = ['server', 'devices', 'apps', 'activity', 'audit', 'people'] as const

export type ServerPlace = (typeof serverPlaces)[number]

/** Each place's name, as the sidebar and its key line say it. */
export const serverPlaceTitles: Readonly<Record<ServerPlace, string>> = {
  server: 'Server',
  devices: 'Devices',
  apps: 'Apps',
  activity: 'Activity',
  audit: 'Audit',
  people: 'People',
}

/** A place's key: ⌘1 for Server … ⌘6 for People. */
export function serverKeyOf(place: ServerPlace): string {
  return `⌘${serverPlaces.indexOf(place) + 1}`
}

/** The place a key press goes to, when it is ⌘ and a digit from 1 to 6 and nothing else. */
export function serverPlaceFor(press: { readonly code?: string; readonly metaKey: boolean; readonly ctrlKey: boolean; readonly altKey: boolean; readonly shiftKey: boolean }): ServerPlace | undefined {
  if (!press.metaKey || press.ctrlKey || press.altKey || press.shiftKey) return undefined
  const digit = /^Digit([1-6])$/.exec(press.code ?? '')?.[1]
  return digit === undefined ? undefined : serverPlaces[Number(digit) - 1]
}

/** The words of the harness's line for the way in, as Settings › Keyboard lists it. */
export const serverWindowLine = 'Apogee Server window, on the Mac that serves'

/** The way in, from the harness's Apogee menu. */
export const serverWindowKeys = '⌥⌘S'

/**
 * The window's own key lines, as the layout page draws them beside the
 * harness's (`app` hands both to the gallery): its places, in one line.
 */
export const serverKeyLines: ReadonlyArray<{ readonly label: string; readonly keys: string }> = [{ label: 'Server, Devices, Apps, Activity, Audit, People, in the server window', keys: '⌘1 – ⌘6' }]
