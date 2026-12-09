# The server window's recorded documents

What the Apogee Server window reads (GUI 10b, 10d, 10e, 10c), recorded from a real `apogee` by
`lib/src/darwin/scripts/refresh-server-fixtures.sh <binary>` in a throwaway home on the mock backend. The sandbox's
paths are written as `/Users/someone`. A file ending `-handmade` is written by hand, where recording it would install
something (the background service) or need a second device (a pairing redeemed, an app asking for more than it has), or a busy server (an activity with a request queued, a live session and a revoked device; an idle one).

**The one rewrite.** `devices-pair.json` is the offer `devices pair --output-format json` prints. Its pairing code and
its QR payload's `secret` are live credentials, so the script writes each as the one marked placeholder of the same
shape: the code `FIXTR-PLACE` and the secret `FIXTUREPLACEHOLDERSECRET00`. The offer's addresses, the recording Mac's
own, are written as documentation addresses (`192.0.2.10`, `192.0.2.11`). Nothing else is changed. The suite's secrets
sweep fails any code- or secret-shaped value in these fixtures or in `source/presentation/server/Previews/` that is not
the placeholder.

**The activity and audit (10e).** `serve-activity.json` is read after the script's own loopback traffic: the paired phone asks for two answers and a caller with no token is refused, each by `curl`, the phone's token held in a shell variable alone and never written. `audit-list.json` and `audit-list-devices.json` are that run's log; an entry's local `user`, the recording Mac's account, is written `someone`. `serve-activity-none.err` is the refusal with no server running, its path a person's.

**People (10c).** The script adds a household on the same sandbox: a metered mock backend `household` beside a stored `openai` key (`not-a-real-key`, sent on standard input and never in a document -- `auth list` prints providers and dates alone), bob on Family (previewed first: `people-add-family-dry-run.json`, then `people-add-family.json`), carol on Limited, dave on Family narrowed, erin on Family; the three refusals of `people access` it records (`people-access-refused-*.err`: a metered backend by `--allow`, a family never a member's (`command:config`), a cost limit on a backend with no price), dave's widening previewed (`people-access-dry-run.json`); bob's phone and app paired `--for bob`, his access narrowed below the app's scope (`apps-list-beyond.json`) and the household key granted him with a limit. A second `serve --all-backends` on loopback takes bob's phone's traffic by `curl` -- its token in a shell variable alone -- for `usage-bob.json`, `usage-all.json` and, one call on, `usage-bob-at-limit.json`. The task limits are `config get tasks.<key>`'s text, and `people-remove.txt` is dave's removal. `people-older.err` is the refusal of an unknown word (`peoplex`), written as `people` -- what a binary before 63a prints -- and cut to its two lines. `people-grants-handmade.json` is by hand: a standing answer is given in a member's chat, which nothing here runs.
