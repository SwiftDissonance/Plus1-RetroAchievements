#!/usr/bin/env python3
"""Makes port/third_party/kenney/button_icons.c from Kenney's "Input Prompts" pack (CC0, www.kenney.nl):

    python3 tools/make_button_icons.py <the unpacked pack> port/third_party/kenney/button_icons.c

Needs Pillow. Only the icons named here go in, each as the PNG it is (64 x 64, repacked smaller)."""
import io
import sys
from PIL import Image

X, P, S, D, K = "Xbox Series", "PlayStation Series", "Nintendo Switch", "Steam Deck", "Keyboard & Mouse"
DPAD = ["dpad_up", "dpad_down", "dpad_left", "dpad_right"]
STICKS = ["stick_l_press", "stick_r_press"]
ICONS = (
    [(X, "xbox_" + n) for n in ["button_color_a", "button_color_b", "button_color_x", "button_color_y", "lb", "rb", "lt", "rt", "button_view", "button_menu",
                                "button_back", "button_start", "button_share", "elite_paddle_top_left", "elite_paddle_top_right",
                                "elite_paddle_bottom_left", "elite_paddle_bottom_right"] + DPAD + STICKS]
    + [(P, "playstation_" + n) for n in ["button_color_circle_outline", "button_color_cross_outline", "button_color_square_outline",
                                         "button_color_triangle_outline", "trigger_l1", "trigger_r1", "trigger_l2", "trigger_r2", "button_l3",
                                         "button_r3"] + DPAD]
    + [(P, n) for n in ["playstation5_button_create", "playstation5_button_options", "playstation5_button_mute", "playstation5_touchpad_press",
                        "playstation4_button_share", "playstation4_button_options", "playstation4_touchpad_press", "playstation3_button_select",
                        "playstation3_button_start"]]
    + [(S, "switch_" + n) for n in ["button_a", "button_b", "button_x", "button_y", "button_l", "button_r", "button_zl", "button_zr", "button_minus",
                                    "button_plus"] + DPAD + STICKS]
    + [(D, "steamdeck_" + n) for n in ["button_a", "button_b", "button_x", "button_y", "button_l1", "button_r1", "button_l2", "button_r2",
                                       "button_view", "button_options", "button_l4", "button_l5", "button_r4", "button_r5"] + DPAD + STICKS]
    + [(K, "keyboard_" + n) for n in list("abcdefghijklmnopqrstuvwxyz0123456789") + ["f%d" % i for i in range(1, 13)]
       + ["arrow_up", "arrow_down", "arrow_left", "arrow_right", "space", "space_icon", "shift", "shift_icon", "ctrl", "alt", "tab", "tab_icon",
          "enter", "return", "escape", "backspace", "backspace_icon", "capslock", "capslock_icon", "page_up", "page_down", "home", "end",
          "insert", "delete", "semicolon", "equals", "comma", "minus", "period", "slash_forward", "slash_back", "tilde", "bracket_open",
          "bracket_close", "apostrophe", "asterisk", "plus"]]
    + [(K, n) for n in ["mouse_left", "mouse_right", "mouse_scroll", "mouse_side_back", "mouse_side_forward"]]
)

pack, out = sys.argv[1], sys.argv[2]
data, rows = [], []
for folder, name in ICONS:
    im = Image.open("%s/%s/Default/%s.png" % (pack, folder, name)).convert("RGBA")
    assert im.size == (64, 64), name
    r, g, b, a = im.split()
    if all(c.getextrema()[0] == 255 for c in (Image.composite(c, Image.new("L", im.size, 255), a.point(lambda v: 255 if v else 0)) for c in (r, g, b))):
        im = Image.merge("LA", (Image.new("L", im.size, 255), a))      # a white one: only its shape
    best = None
    for q in (im, im.convert("RGBA").quantize(64, method=Image.Quantize.FASTOCTREE)):
        f = io.BytesIO()
        q.save(f, "PNG", optimize=True)
        if best is None or len(f.getvalue()) < len(best):
            best = f.getvalue()
    rows.append((name, len(data), len(best)))
    data += best
with open(out, "w", newline="\n") as f:
    f.write("/* Button icons from Kenney's Input Prompts 1.5 (www.kenney.nl), CC0: LICENSE.txt. Made by tools/make_button_icons.py. */\n")
    f.write('#include "button_icons.h"\n\nconst int button_icons_n = %d;\nconst button_icon button_icons[] = {\n' % len(rows))
    for name, at, n in rows:
        f.write('    { "%s", %d, %d },\n' % (name, at, n))
    f.write("};\nconst uint8_t button_icon_data[] = {\n")
    for i in range(0, len(data), 24):
        f.write(",".join(map(str, data[i:i + 24])) + ",\n")
    f.write("};\n")
print("%d icons, %d bytes" % (len(rows), len(data)))
