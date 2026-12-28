# Multi Mode with friends

Multi Mode, the second entry of Mode Select, was the PSP's local wireless play. In ∞+1 it connects up to 4 players' PCs directly, with no server. One player hosts, and the others type in the host's address. (Internet Multi Mode, the first entry, plays on a server instead.)

## Hosting

1. Go to **Multi Mode > Matching Counter** and form a party.
2. Keep the port the game suggests, **27321**, and set a room password if you want one.
3. Give the others your address. Which one depends on where they are:
   - **On your home network:** your PC's local address, such as `192.168.1.20`. The game's join window shows it as "This PC".
   - **Over the internet:** your public address, which any "what is my IP" page shows. Forward **TCP port 27321** on your router to your PC.
   - **If you can't forward a port:** put everyone on a virtual LAN such as ZeroTier, Tailscale or Radmin VPN, and use your address there.

If Windows asks, allow the game through the firewall. Only the host needs to open anything.

## Joining

1. Go to **Multi Mode > Matching Counter** and join a party.
2. Type in the host's address and port.
3. Pick the host's party from the list. You can also join after they have started. If the host uses plugins, you see which ones first.

## If it doesn't connect

The join window opens again and says why. Correct the address or port there, or choose CANCEL.

| Message | What to check |
| --- | --- |
| NOBODY ANSWERED AT THAT ADDRESS AND PORT | the address and port, that the host has formed the party, and the host's port forwarding and firewall |
| ADDRESS NOT FOUND | the spelling: no such name exists |
| CONNECTED, BUT NO GAME ANSWERED THERE | the port: something other than a hosting game is using it |

To use another address or port later, go back to Mode Select and enter Multi Mode again. You can also change them in **F1 > NETWORK**, for the next time you enter Multi Mode.

> **On a controller,** press Circle to edit the text. Up/Down change a character, Left/Right move, Triangle deletes, Circle keeps and Cross cancels.

## Settings

`Plus1.ini` remembers the last host (`adhoc_address=`), the port (`adhoc_port=`) and your name in the player list (`adhoc_name=`).

> **For testing:** the environment variable `PSP2I_ADHOC=host` hosts without asking, and `PSP2I_ADHOC=join:<address>` joins without asking.
