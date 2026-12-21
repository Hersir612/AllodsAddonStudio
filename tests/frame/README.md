# Frame regressions

Run `ctest --test-dir build -R '^cli_frame_' --output-on-failure`. Each case has a
standalone addon, a world and an external test. The tests observe addon state after
initialization and after the emulator delivers events and delayed calls.

| Case | Inspiration | Assertion |
| --- | --- | --- |
| stock | MyrrhAlert | Two separated stacks total eight. An equal or disabled threshold clears the warning. |
| raid | RaidPartyLeader | The roster reflects a cross-group swap, then loses management rights on a leader change. |
| stats | StatsCopy | Equipment bonuses drive two operations. Stale or duplicate confirmations cannot advance the queue. |
| contacts | MyContacts | Re-reading a member preserves identity, and updating settings preserves other fields. |
| filters | BestAutoAccept | Only a request matching all fields reaches the accepting handler. |
| dialog | MyLabs | A duplicate event while waiting for an answer produces one selection and the expected NPC response. |

The tests use the 18.0 API reference
and client errata.
The confirmation and invitation events are synthetic. Consumption of items, private
invitation APIs, same-group raid swaps, identity formatting across logins and device
discovery in a zone still require live client checks. The config case checks a round
trip within one run. Each new process starts with fresh settings.
