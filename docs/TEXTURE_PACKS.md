# Texture packs

∞+1 can use HD texture packs made for PPSSPP: a folder with a `textures.ini` and its images. They work in both Direct3D 11 and OpenGL.

## Adding a pack

Copy the pack's folder, as it is, to `TEXTURES\NPJH50332\` next to `InfinityPlus1.exe`, so that `textures.ini` is directly inside `NPJH50332`. It is used from the next start.

To go back to the game's own textures, set `texture_pack=off` in `Plus1.ini`.

> A pack may also sit where PPSSPP keeps it on its memory stick: `memstick\PSP\TEXTURES\NPJH50332\` or `GameData\ms\PSP\TEXTURES\NPJH50332\` in the game's folder. The first folder that has a `textures.ini` is used.

## Which packs work

| | Works | Not yet |
| --- | --- | --- |
| **Images** | PNG | `.dds`, `.ktx2`, `.zim`, and packs inside a `textures.zip` |
| **Hash** (`hash =` in `textures.ini`) | `xxh64` | `quick`, `xxh32` |
| **Sections** | `[options]`, `[hashes]` (with wildcards), `[hashranges]`, `[filtering]` | |
| **Mip levels** (`_1`, `_2`... entries) | ∞+1 makes its own | the pack's own |

If an image in `textures.ini` is missing from the folder, the game's own texture is shown.

## Good to know

- **Images load while you play**, starting with the area you are in, so you may see the game's own texture for a moment first.
- **Texture smoothing** (**F1 > GRAPHICS > TEXTURE SCALING**) also smooths pack images that are no larger than the texture they replace. HD images are left alone.
- **Colour variants:** if a pack lists one image for a texture, it is used for every colour version of it. If it lists several, versions it doesn't list keep the game's own texture.
- **Checking a pack:** `logs\game_log.txt` says at start which folder was used and how many of its images were found, and at exit how many were drawn.

## For testing

Environment variables:

| Variable | Default | What it does |
| --- | --- | --- |
| `PSP2I_TEXTURE_PACK_DIR` | | use the pack in this folder |
| `PSP2I_TEXTURE_PACK_GPU_MB` | 1024 | memory for images on the graphics card; the least used are dropped first |
| `PSP2I_TEXTURE_PACK_CPU_MB` | 512 | memory for images waiting to be uploaded |
| `PSP2I_TEXTURE_PACK_UPLOAD_MB` | 4 | most uploaded per frame |
| `PSP2I_TEXTURE_PACK_WAIT_US` | 0 | how long a frame may wait for an image |
| `PSP2I_TEXTURE_PACK_PROBE` | | `1` writes a line per texture to `logs\texture_pack_probe.txt` |
