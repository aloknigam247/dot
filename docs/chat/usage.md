# Chat usage

Drag the divider between the editor and chat to resize the pane. If the window becomes too narrow, chat closes;
widen the window and reopen chat to return to your draft.

## Sending a prompt

Open the chat pane, type a prompt, and press Enter. dot starts the Copilot CLI bridge (`dot_copilot_bridge.exe` beside
`dot.exe`) on the first non-empty send and keeps it running for later turns. Enter on an empty draft does nothing.

Only one send or turn runs at a time. Enter while a send is pending or a turn is active adds a `dot:` row and keeps
the draft. dot cannot stop a turn; if one never ends, restart dot.

## Transcript rows

Every record the bridge prints becomes one `system` row, in arrival order:

- SDK items show the SDK's own JSON serialization, byte for byte. Your prompt first appears as the `user.message`
  item.
- Every other record (`ready`, `send_accepted`, `send_rejected`, `turn_ended`, `error`, or an unknown type) shows the
  raw line.
- Rows starting `dot:` are dot's own diagnostics.

Rows are never merged, reformatted, or trimmed.

The transcript keeps the newest row in view. After you scroll away from the end, new rows leave your position alone
until you scroll back to the end.

## Draft

The draft stays in the input until the bridge accepts the send. On acceptance it clears only if you did not edit it
after pressing Enter. Any edit counts, including input-method composition and edits that restore the original text.
A rejected or failed send keeps the draft and input focus.

## Failures

A failure adds a `dot:` row, keeps the draft, ends any active turn, and closes the connection. The row includes the
bridge's most recent stderr output when there is any. See [connection states](architecture.md#connection-states) for
every trigger. dot never resends a prompt, because an acceptance timeout does not prove it was not delivered.

After the connection closes, restart dot to send again.

## Workspace

The Copilot session runs in dot's current directory at the first send, not Neovim's current directory.

See the [chat architecture](architecture.md) for correlation and lifecycle rules.
