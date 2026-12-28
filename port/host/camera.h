
#ifndef PSP2I_CAMERA_H
#define PSP2I_CAMERA_H

#include <stdint.h>

#define CAMERA_SPEED_MIN   1.0f
#define CAMERA_SPEED_MAX   2.0f
#define CAMERA_SPEED_STEP  0.25f

float camera_axis(uint8_t byte, float speed);

void  camera_init(float speed);
void  camera_set_speed(float speed);
void  camera_set_speed_y(float speed);
float camera_speed(void);
float camera_speed_y(void);

void  camera_set_stick(uint8_t rx, uint8_t ry);

#define MOUSE_FULL_SPEED 1200.0f
#define MOUSE_MAX        3.0f
void  camera_mouse(int dx, int dy, double dt);

void  stick_deadzone(uint8_t *x, uint8_t *y, int pct);

float camera_x(void);
float camera_y(void);

#define CAMERA_GROUND_UP 0.3f   /* a surface's normal, upward part: 1 level ground, 0.3 a slope of 72 degrees, 0 a wall.
                                 * Seen in the game: walls up to 0.064, slopes from 0.52 */
int   camera_is_ground(float up);

#include <stdio.h>
void  camera_report(FILE *out);

#endif
