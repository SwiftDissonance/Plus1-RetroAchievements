#ifndef BUTTON_ICONS_H
#define BUTTON_ICONS_H
#include <stdint.h>
typedef struct { const char *name; uint32_t at, size; } button_icon;   /* its PNG in button_icon_data */
extern const button_icon button_icons[];
extern const int button_icons_n;
extern const uint8_t button_icon_data[];
#endif
