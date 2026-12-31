/* In place of the game's code (allegrexrecomp emit writes the real one from an EBOOT): with
 * -DPSP2I_GEN_DIR=port/nogame/gen everything else builds without the game. The program made this way
 * has no game in it and is never shipped; the setup builds the real one on the player's PC.
 *
 * MIT License (see LICENSE at the repository root). */
void psp_recomp_register(void);
void psp_recomp_register(void) { }
