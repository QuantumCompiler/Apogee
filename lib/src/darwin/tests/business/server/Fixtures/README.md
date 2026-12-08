# The server window's recorded documents

What the Apogee Server window reads (GUI 10b, 10d, 10e), recorded from a real `apogee` by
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
