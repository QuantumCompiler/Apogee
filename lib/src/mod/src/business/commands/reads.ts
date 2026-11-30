// The reads of the `/apogee` set, each its command's own document, decoded.
import type { EngineInterface } from 'claude-code'

import { decodeCheck } from '../../data/documents/check'
import type { CheckReport } from '../../data/documents/check'
import { decodeGraphList } from '../../data/documents/graphs'
import type { GraphList } from '../../data/documents/graphs'
import { decodeKnowledgeQuery } from '../../data/documents/knowledge'
import type { KnowledgeAnswer } from '../../data/documents/knowledge'
import { decodeModelsList } from '../../data/documents/models'
import type { ModelsList } from '../../data/documents/models'
import { decodeTrainStatus } from '../../data/documents/training'
import type { TrainStatus } from '../../data/documents/training'
import { readDocument } from '../client/client'
import type { FoundBinary, Read } from '../client/client'
import type { Plan } from './plan'

/** A read of the set, as planned. */
export type ReadPlan = Extract<Plan, { kind: 'read' }>

/** A read of the set, done: which, and its document or why there is none. */
export type ReadDone =
  | { read: 'check'; document: Read<CheckReport> }
  | { read: 'models'; document: Read<ModelsList> }
  | { read: 'train status'; document: Read<TrainStatus> }
  | { read: 'graphs'; document: Read<GraphList> }
  | { read: 'knowledge'; question: string; document: Read<KnowledgeAnswer> }

/** Runs one read of the set on the binary, by the plan's own words. */
export async function runRead($: EngineInterface, binary: FoundBinary, plan: ReadPlan): Promise<ReadDone> {
  if (plan.read === 'knowledge') return { read: 'knowledge', question: plan.question, document: await readDocument($, binary, plan.args, decodeKnowledgeQuery) }
  if (plan.read === 'check') return { read: 'check', document: await readDocument($, binary, plan.args, decodeCheck) }
  if (plan.read === 'models') return { read: 'models', document: await readDocument($, binary, plan.args, decodeModelsList) }
  if (plan.read === 'graphs') return { read: 'graphs', document: await readDocument($, binary, plan.args, decodeGraphList) }

  return { read: 'train status', document: await readDocument($, binary, plan.args, decodeTrainStatus) }
}
