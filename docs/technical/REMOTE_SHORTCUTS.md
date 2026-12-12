# Paired Sender keyboard shortcuts

In **Setup → Shortcuts** for network video, or **App settings → Keyboard
shortcuts**, choose **Pair a Sender for shortcuts**.
Paste the key privately into the FrameSender Windows app, turn on **Enable Receiver shortcuts**, and select **Test shortcuts**. Both apps start with the
feature off. The pairing lives in memory; a Receiver restart requires a new
pairing key. Choosing **Stop Sender shortcut control** revokes the active key
and ends the remote session without interrupting video.

By default, use Ctrl+Alt+A to arm, Ctrl+Alt+F10 to disarm, Ctrl+Alt+V/H to
show/hide the preview, Ctrl+Alt+U for status, and Ctrl+Alt+Q/E to change settings
page. Ctrl+Alt+C saves a frame or opens an instant replay according to the
selected Receiver capture mode. The default model shortcut is Ctrl+Alt+backslash.
Enable keyboard model switching in Receiver to use it.

Choose **App settings → Keyboard shortcuts** on Receiver or **Hotkeys**
on Sender. Choose modifiers and a key, or select **Off**. Save to apply
on that PC. The two PCs store their bindings independently. Delete remains
available on Receiver even if Disarm is unassigned. By default, page and model keys
also work alone when Receiver has focus outside text fields. Turn off
**Allow single-key shortcuts** to require modifiers.

Use left Alt on Windows. Sender
and Windows Receiver shortcuts work out of focus; Linux Receiver shortcuts
require its window to have focus. The original Windows global Delete stop and
the focus-dependent Linux Delete are unchanged.

Receiver applies the same action handlers and readiness rules to local and
paired shortcuts. Assistance starts and reconnects disarmed. If a paired Sender
armed the session, losing the link or disabling paired shortcuts disarms it.
Receiver acknowledges changes to its own state, not physical USB delivery.
No raw key event or pointer command is forwarded.

This feature uses a separate UDP listener on port 39571. It validates HMAC-SHA256
tags using a random pairing key, endpoint and session binding, and increasing
sequence numbers. It requires a fresh per-lease challenge, and a duplicate does
not repeat an action. The control loop expires remotely armed sessions even if
the desktop UI stops polling the network. Open inbound port 39571 only where
needed, and keep the pairing key private. Existing Sender discovery and video
streaming continue to work independently.

The portable loopback suite covers authentication, stale packets, duplicate
commands, disconnect and reconnect. A second loopback suite runs Receiver's
core in simulation to verify the arm lease and disarm on expiry. Physical mouse
output and Windows foreground/minimized behavior require device testing.
