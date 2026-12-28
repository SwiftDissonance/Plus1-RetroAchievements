# How other players move online

In the original game, other players drift away from where they really are, most of all when they walk in circles. ∞+1 fixes that. The defaults suit most people, so you only need this page if you want to tune it.

## What was wrong

The game sends a walking player's position every 0.75 s, with a guess of where they are heading. Other games only steer the character towards that guess and never correct its position until the player stops.

## What ∞+1 does

- **Sending:** your game sends an update as soon as you turn, or drift from the guess the others have. Walking straight needs no more updates than before.
- **Showing:** each update moves the other player's character part of the way to their true position, in small steps.
- **Sharp turns:** a turn through the stick's centre no longer looks like a stop to the others.

## Settings

These are in `Plus1.ini`:

| Setting | Default | What it does |
| --- | --- | --- |
| `movement_updates` | `on` | `off` sends updates as the original game does |
| `movement_max_rate` | `10` | most updates a second (2-30); the server can set a lower limit |
| `movement_drift` | `3` | how far you may drift from the others' guess before an update (0.5-50 game units) |
| `movement_turn` | `10` | how far you may turn before an update (1-90 degrees) |
| `movement_stop_hold` | `150` | how long a stop waits, in case you walk on (0-500 ms) |
| `movement_correct` | `30` | how much of the distance to their true position others are moved at each update (0-100 %); `0` is the original game's way |
| `movement_aim` | `6` | how far ahead others' characters steer (3-8); `3` is the original game's way |

For smoother movement, lower `movement_drift` and `movement_turn` or raise `movement_max_rate`. All of these use more network traffic.
