# Enhanced Lock On

Lock onto an enemy, let go of the button, and stay locked on until the enemy dies or leaves range.

Turn it on in **F1 > CONTROLS > ENHANCED LOCK ON**, and set the game's own lock-on option to **HOLD**. With the game's option on TOGGLE, nothing changes.

| | No enemy in range and view | An enemy in range and view |
|---|---|---|
| **Tap** | The camera snaps behind your character. | You lock on, and stay locked on. |
| **Hold** | You strafe, and lock on as soon as an enemy comes into range and view. | You lock on and strafe, and stay locked on when you let go. |

- **To let go of a lock,** tap the button again.
- **When the enemy dies or leaves range,** the lock ends and you move at full speed again. If you are still holding the button, you lock onto the next enemy.
- **Which enemy** you lock onto, and from how far, is up to the game, as always.

> **How it works:** the game asks every frame whether the lock-on button is held (at 0x08A160A4). While a lock is kept, ∞+1 answers yes. A tap is a press shorter than 0.25 s. `logs\game_log.txt` notes each press, lock and release in lines starting `[lockon]`.
