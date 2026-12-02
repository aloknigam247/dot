# Chat architecture

## Components

| Component | Role |
| --- | --- |
| [ChatPanel.qml](../../desktop/qml/ChatPanel.qml) | Owns `ChatBackend`; tracks draft edits after a send |
| [ChatBackend](../../desktop/src/ChatBackend.cpp) | Owns the transcript model, bridge process, request correlation, deadlines, and process lifetime |
| [BridgeProtocol](../../desktop/src/BridgeProtocol.cpp) | Classifies each stdout line as a record |
| [ChatModel](../../desktop/src/ChatModel.cpp) | Passive transcript; the backend appends one `system` row per record |

The bridge record reference is the [Copilot CLI bridge](../../README.md#copilot-cli-bridge) protocol table.

## Correlation

- Each send gets a fresh `request_id`. `send` serializes the complete request line before returning; the
  backend writes that line once, after a compatible `ready`.
- `ready` is compatible only when its top-level `protocol` is the number `1`. `cli.protocol` is ignored.
- `send_accepted`, `send_rejected`, and `turn_ended` need nonempty string IDs (`request_id`; also `turn_id` for
  acceptance and turn end). A record without them is malformed output.
- Matching acceptance associates the request with its `turn_id`. Both IDs are cleared on a matching `turn_ended` or
  on connection failure.
- A `send_accepted` or `send_rejected` matches only a written request while awaiting acceptance; a `turn_ended`
  matches only the active turn. Any other such record is an unmatched reply.
- A `ready` after startup, an `item` before `ready`, and any `cancel_acknowledged` or `cancel_rejected` are
  out-of-sequence records; dot never sends `cancel`.

## Connection states

| From | Event | To |
| --- | --- | --- |
| Idle | First non-empty send; launch the bridge | Starting |
| Starting | Compatible `ready`; write the request | AwaitingAcceptance |
| Ready | Queue a follow-up send | Queued |
| Queued | Request written | AwaitingAcceptance |
| AwaitingAcceptance | Matching `send_accepted` | Active |
| Active | Matching `turn_ended` | Ready |
| Starting | Incompatible `ready` or ready timeout | Failed |
| AwaitingAcceptance | Acceptance timeout, or matching `send_rejected` | Failed |
| Any running state | `error`, unmatched reply, out-of-sequence record, launch failure, malformed line, write failure, process error, or exit | Failed |

Failed is terminal until dot restarts: later output is ignored and sends are rejected. A send outside Idle or Ready
is rejected locally. Send results are delivered after `send` returns.

The ready deadline is a backstop for a hung bridge; the bridge enforces its own limit on each startup step. Deadline
and grace defaults are in [ChatBackend](../../desktop/include/ChatBackend.h).

## Process lifetime

On Windows, the bridge is created inside a private kill-on-close job, so the job also contains the CLI it starts.
Retirement closes stdin, allows a grace period for a graceful exit, then closes the job. Destruction closes stdin,
waits briefly, then closes the job and reaps the bridge.
