/* dense-dragonslayer - the window, GL context and input, behind one small
 * interface. view_platform_sdl3.c is the primary implementation;
 * view_platform_sdl2.c serves systems that only package SDL2 (it is what
 * the headless tests use in containers without SDL3). The rest of the
 * viewer never includes an SDL header. */
#ifndef VW_PLATFORM_H
#define VW_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* New keys are appended before VW_KEY_COUNT: the offline fixture maps key
 * names to these values by position (view_main.c). */
typedef enum vw_key {
    VW_KEY_NONE = 0,
    VW_KEY_ESCAPE,
    VW_KEY_LEFT,
    VW_KEY_RIGHT,
    VW_KEY_UP,
    VW_KEY_DOWN,
    VW_KEY_HOME,
    VW_KEY_END,
    VW_KEY_PAGE_UP,
    VW_KEY_PAGE_DOWN,
    VW_KEY_SPACE,
    VW_KEY_TAB,
    VW_KEY_RETURN,
    VW_KEY_1,
    VW_KEY_2,
    VW_KEY_3,
    VW_KEY_4,
    VW_KEY_5,
    VW_KEY_6,
    VW_KEY_7,
    VW_KEY_8,
    VW_KEY_L,
    VW_KEY_R,
    VW_KEY_Q,
    VW_KEY_B,
    VW_KEY_C,
    VW_KEY_F,
    VW_KEY_V,
    VW_KEY_X,
    VW_KEY_Z,
    VW_KEY_Y,
    VW_KEY_A,
    VW_KEY_BACKSPACE,
    VW_KEY_DELETE,
    VW_KEY_9,
    VW_KEY_0,
    VW_KEY_PLUS,   /* = and + on the main row, + on the keypad */
    VW_KEY_MINUS,  /* - on the main row and the keypad */
    VW_KEY_PERIOD,
    VW_KEY_F10,
    VW_KEY_F11,
    VW_KEY_M,
    VW_KEY_T,
    VW_KEY_S,
    VW_KEY_COUNT
} vw_key;

typedef struct vw_input {
    bool quit;
    bool ctrl, shift, alt;
    bool mouse_down;   /* left button held */
    bool middle_down;  /* middle button held */
    bool right_down;   /* right button held */
    char text[4096];
    char dropped[8][4096];
    int drop_count;
    bool pressed[VW_KEY_COUNT]; /* went down this frame */
    float mouse_x;
    float mouse_y;
    bool clicked;        /* left button went down this frame */
    bool released;       /* left button went up this frame */
    bool double_clicked; /* the left press this frame was a double click */
    bool middle_clicked; /* middle button went down this frame */
    bool right_clicked;  /* right button went down this frame */
    float wheel;      /* lines scrolled this frame, positive = up; fractional on touchpads */
    float wheel_x;    /* horizontal lines this frame, positive = right */
    int width;        /* drawable size in pixels */
    int height;
    float pixel_ratio; /* drawable pixels per window unit: 2 on most high-density displays */
    bool events;       /* at least one window event arrived this frame */
} vw_input;

typedef struct vw_window_options {
    const char *title;
    int width;
    int height;
    bool gles;   /* OpenGL ES 3.0 instead of OpenGL 3.3 core */
    bool hidden; /* headless screenshots */
    bool vsync;
    bool fullscreen;
} vw_window_options;

int vw_platform_open(const vw_window_options *options, char *err, size_t err_cap);
void vw_platform_poll(vw_input *input);
void vw_platform_swap(void);
uint64_t vw_platform_ms(void);
void vw_platform_delay(uint32_t ms);
/* Sleeps until an event arrives or ms pass, leaving the event queued for
 * the next vw_platform_poll: the idle frame rate without missing input. */
void vw_platform_wait(uint32_t ms);
void *vw_platform_gl_proc(const char *name);
const char *vw_platform_name(void);
void vw_platform_close(void);
int vw_platform_copy(const char *text);
char *vw_platform_paste(void);
void vw_platform_text_input(bool active);
void vw_platform_set_fullscreen(bool on);
bool vw_platform_fullscreen(void);
/* Plays the short alert chime; -1 when the host has no audio. */
int vw_platform_beep(void);

#endif
