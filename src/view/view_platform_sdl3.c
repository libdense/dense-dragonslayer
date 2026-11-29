/* dense-dragonslayer - platform layer on SDL3 (the primary backend).
 *
 * Written against the SDL 3.2 API: bool returns, float mouse
 * coordinates, SDL_EVENT_* names, upper-case SDLK_ letters,
 * SDL_GL_DestroyContext and SDL_GetTicks in milliseconds as Uint64. */
#include "view_platform.h"

#define SDL_MAIN_HANDLED /* our main() is plain C in ds_main.c */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static SDL_Window *vw_window = NULL;
static SDL_GLContext vw_context = NULL;
static SDL_AudioStream *vw_audio = NULL;
static bool vw_audio_tried = false;

static vw_key vw_map_key(SDL_Keycode key)
{
    switch (key) {
    case SDLK_ESCAPE:
        return VW_KEY_ESCAPE;
    case SDLK_LEFT:
        return VW_KEY_LEFT;
    case SDLK_RIGHT:
        return VW_KEY_RIGHT;
    case SDLK_UP:
        return VW_KEY_UP;
    case SDLK_DOWN:
        return VW_KEY_DOWN;
    case SDLK_HOME:
        return VW_KEY_HOME;
    case SDLK_END:
        return VW_KEY_END;
    case SDLK_PAGEUP:
        return VW_KEY_PAGE_UP;
    case SDLK_PAGEDOWN:
        return VW_KEY_PAGE_DOWN;
    case SDLK_SPACE:
        return VW_KEY_SPACE;
    case SDLK_TAB:
        return VW_KEY_TAB;
    case SDLK_RETURN:
        return VW_KEY_RETURN;
    case SDLK_1:
        return VW_KEY_1;
    case SDLK_2:
        return VW_KEY_2;
    case SDLK_3:
        return VW_KEY_3;
    case SDLK_4:
        return VW_KEY_4;
    case SDLK_5:
        return VW_KEY_5;
    case SDLK_L:
        return VW_KEY_L;
    case SDLK_R:
        return VW_KEY_R;
    case SDLK_Q:
        return VW_KEY_Q;
    case SDLK_6: return VW_KEY_6;
    case SDLK_7: return VW_KEY_7;
    case SDLK_8: return VW_KEY_8;
    case SDLK_B: return VW_KEY_B;
    case SDLK_C: return VW_KEY_C;
    case SDLK_F: return VW_KEY_F;
    case SDLK_V: return VW_KEY_V;
    case SDLK_X: return VW_KEY_X;
    case SDLK_Z: return VW_KEY_Z;
    case SDLK_Y: return VW_KEY_Y;
    case SDLK_A: return VW_KEY_A;
    case SDLK_BACKSPACE: return VW_KEY_BACKSPACE;
    case SDLK_DELETE: return VW_KEY_DELETE;
    case SDLK_9: return VW_KEY_9;
    case SDLK_0: return VW_KEY_0;
    case SDLK_EQUALS:
    case SDLK_PLUS:
    case SDLK_KP_PLUS: return VW_KEY_PLUS;
    case SDLK_MINUS:
    case SDLK_KP_MINUS: return VW_KEY_MINUS;
    case SDLK_PERIOD: return VW_KEY_PERIOD;
    case SDLK_F10: return VW_KEY_F10;
    case SDLK_F11: return VW_KEY_F11;
    case SDLK_M: return VW_KEY_M;
    case SDLK_T: return VW_KEY_T;
    case SDLK_S: return VW_KEY_S;
    default:
        return VW_KEY_NONE;
    }
}

int vw_platform_open(const vw_window_options *options, char *err, size_t err_cap)
{
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_SetMainReady();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        (void)snprintf(err, err_cap, "SDL_Init: %s", SDL_GetError());
        return -1;
    }
    if (options->gles) {
        (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    } else {
        (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    }
    (void)SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    if (options->hidden) {
        flags |= SDL_WINDOW_HIDDEN;
    }
    if (options->fullscreen) {
        flags |= SDL_WINDOW_FULLSCREEN;
    }
    vw_window = SDL_CreateWindow(options->title, options->width, options->height, flags);
    if (vw_window == NULL) {
        (void)snprintf(err, err_cap, "SDL_CreateWindow: %s", SDL_GetError());
        SDL_Quit();
        return -1;
    }
    vw_context = SDL_GL_CreateContext(vw_window);
    if (vw_context == NULL) {
        (void)snprintf(err, err_cap, "SDL_GL_CreateContext: %s", SDL_GetError());
        SDL_DestroyWindow(vw_window);
        vw_window = NULL;
        SDL_Quit();
        return -1;
    }
    (void)SDL_GL_MakeCurrent(vw_window, vw_context);
    (void)SDL_GL_SetSwapInterval(options->vsync ? 1 : 0);
    return 0;
}

void vw_platform_poll(vw_input *input)
{
    SDL_Event event;
    float x;
    float y;
    SDL_MouseButtonFlags buttons;
    memset(input->pressed, 0, sizeof(input->pressed));
    input->clicked = false;
    input->released = false;
    input->double_clicked = false;
    input->middle_clicked = false;
    input->right_clicked = false;
    input->text[0] = '\0';
    input->drop_count = 0;
    input->ctrl = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
    input->shift = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
    input->alt = (SDL_GetModState() & SDL_KMOD_ALT) != 0;
    input->wheel = 0.0f;
    input->wheel_x = 0.0f;
    input->events = false;
    while (SDL_PollEvent(&event)) {
        input->events = true;
        switch (event.type) {
        case SDL_EVENT_QUIT:
            input->quit = true;
            break;
        case SDL_EVENT_KEY_DOWN:
            input->pressed[vw_map_key(event.key.key)] = true;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (event.button.button == SDL_BUTTON_LEFT) {
                input->clicked = true;
                if (event.button.clicks >= 2) input->double_clicked = true;
            } else if (event.button.button == SDL_BUTTON_MIDDLE) {
                input->middle_clicked = true;
            } else if (event.button.button == SDL_BUTTON_RIGHT) {
                input->right_clicked = true;
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.button == SDL_BUTTON_LEFT) input->released = true;
            break;
        case SDL_EVENT_MOUSE_WHEEL: {
            float wy = event.wheel.y;
            float wx = event.wheel.x;
            if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
                wy = -wy;
                wx = -wx;
            }
            input->wheel += wy;
            input->wheel_x += wx;
            break;
        }
        case SDL_EVENT_TEXT_INPUT:
            if (strlen(input->text) + strlen(event.text.text) < sizeof(input->text))
                strcat(input->text, event.text.text);
            break;
        case SDL_EVENT_DROP_FILE:
            if (input->drop_count < 8) {
                (void)snprintf(input->dropped[input->drop_count++], 4096, "%s", event.drop.data);
            }
            break;
        default:
            break;
        }
    }
    buttons = SDL_GetMouseState(&x, &y);
    input->mouse_down = (buttons & SDL_BUTTON_LMASK) != 0;
    input->middle_down = (buttons & SDL_BUTTON_MMASK) != 0;
    input->right_down = (buttons & SDL_BUTTON_RMASK) != 0;
    {
        /* Mouse positions are in window coordinates; drawing is in pixels. */
        int window_w = 1;
        int window_h = 1;
        (void)SDL_GetWindowSize(vw_window, &window_w, &window_h);
        (void)SDL_GetWindowSizeInPixels(vw_window, &input->width, &input->height);
        input->mouse_x = x * (float)input->width / (float)(window_w > 0 ? window_w : 1);
        input->mouse_y = y * (float)input->height / (float)(window_h > 0 ? window_h : 1);
        input->pixel_ratio = (float)input->width / (float)(window_w > 0 ? window_w : 1);
    }
}

void vw_platform_swap(void)
{
    (void)SDL_GL_SwapWindow(vw_window);
}

uint64_t vw_platform_ms(void)
{
    return SDL_GetTicks();
}

void vw_platform_delay(uint32_t ms)
{
    SDL_Delay(ms);
}

void vw_platform_wait(uint32_t ms)
{
    (void)SDL_WaitEventTimeout(NULL, (Sint32)ms);
}

void *vw_platform_gl_proc(const char *name)
{
    /* SDL3 returns a function pointer type; ISO C has no cast from it to
     * void *, so copy the bytes (POSIX guarantees they round-trip). */
    SDL_FunctionPointer found = SDL_GL_GetProcAddress(name);
    void *out = NULL;
    if (found != NULL && sizeof(found) == sizeof(out)) {
        memcpy(&out, &found, sizeof(out));
    }
    return out;
}

const char *vw_platform_name(void)
{
    return "SDL3";
}

/* The alert tone: a short two-note chime pushed into an audio stream that
 * is opened on first use. Fails quietly on a host without audio. */
int vw_platform_beep(void)
{
    static const float notes[2] = {660.0f, 880.0f};
    float buffer[4410];
    int note;
    if (!vw_audio_tried) {
        SDL_AudioSpec spec;
        vw_audio_tried = true;
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return -1;
        spec.freq = 44100;
        spec.format = SDL_AUDIO_F32;
        spec.channels = 1;
        vw_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (vw_audio != NULL) (void)SDL_ResumeAudioStreamDevice(vw_audio);
    }
    if (vw_audio == NULL) return -1;
    for (note = 0; note < 2; ++note) {
        int i;
        for (i = 0; i < 4410; ++i) {
            float t = (float)i / 44100.0f;
            float env = i < 441 ? (float)i / 441.0f : (i > 3969 ? (float)(4410 - i) / 441.0f : 1.0f);
            buffer[i] = 0.18f * env * SDL_sinf(6.2831853f * notes[note] * t);
        }
        (void)SDL_PutAudioStreamData(vw_audio, buffer, (int)sizeof(buffer));
    }
    return 0;
}

void vw_platform_close(void)
{
    if (vw_audio != NULL) {
        SDL_DestroyAudioStream(vw_audio);
        vw_audio = NULL;
    }
    if (vw_context != NULL) {
        (void)SDL_GL_DestroyContext(vw_context);
        vw_context = NULL;
    }
    if (vw_window != NULL) {
        SDL_DestroyWindow(vw_window);
        vw_window = NULL;
    }
    SDL_Quit();
}

int vw_platform_copy(const char *text)
{
    return SDL_SetClipboardText(text) ? 0 : -1;
}
char *vw_platform_paste(void)
{
    char *s = SDL_GetClipboardText();
    char *copy = s != NULL ? strdup(s) : NULL;
    SDL_free(s);
    return copy;
}
void vw_platform_text_input(bool active)
{
    if (active) SDL_StartTextInput(vw_window);
    else SDL_StopTextInput(vw_window);
}

void vw_platform_set_fullscreen(bool on)
{
    if (vw_window != NULL) (void)SDL_SetWindowFullscreen(vw_window, on);
}

bool vw_platform_fullscreen(void)
{
    return vw_window != NULL && (SDL_GetWindowFlags(vw_window) & SDL_WINDOW_FULLSCREEN) != 0;
}
