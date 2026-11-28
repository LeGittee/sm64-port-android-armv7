#if !defined(_WIN32) && !defined(_WIN64)

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>

#include <SDL2/SDL.h>

#include <ultra64.h>

#include "controller_api.h"

#define DEADZONE 4960

static bool init_ok;
static SDL_GameController *sdl_cntrl;
static SDL_JoystickID selected_instance = -1;
static int selected_score = -1;

static void controller_sdl_init(void) {
    // On Android, HIDAPI tries to claim the DualShock 4 but cannot open it over
    // Bluetooth here, so the device ends up invisible to SDL. Let Android's
    // InputDevice joystick backend handle it instead.
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4, "0");

    if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL init error: %s\n", SDL_GetError());
        return;
    }

    init_ok = true;
}

// The Fire TV remote is exposed as a game controller with no axes. If it is
// opened first, the real pad is never used. Prefer a device with axes and a
// name that is not the remote.
static int controller_score(SDL_GameController *gc) {
    SDL_Joystick *joy = SDL_GameControllerGetJoystick(gc);
    int axes = (joy != NULL) ? SDL_JoystickNumAxes(joy) : 0;
    const char *name = SDL_GameControllerName(gc);
    int score = (axes >= 2) ? 100 : 0;
    if (name != NULL && strstr(name, "Remote") == NULL) {
        score += 10;
    }
    return score;
}

// Reconnecting a Bluetooth pad gives it a new SDL instance ID. The old handle
// can still look "attached", so compare instance IDs instead of trusting that
// flag. This is why sticks stopped working until the app was restarted.
static void controller_sdl_refresh(void) {
    SDL_GameController *best = NULL;
    SDL_JoystickID best_instance = -1;
    int best_score = -1;

    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (!SDL_IsGameController(i)) {
            continue;
        }

        SDL_JoystickID instance = SDL_JoystickGetDeviceInstanceID(i);
        SDL_GameController *gc = SDL_GameControllerOpen(i);
        if (gc == NULL) {
            continue;
        }

        int score = controller_score(gc);
        if (score > best_score) {
            if (best != NULL) {
                SDL_GameControllerClose(best);
            }
            best = gc;
            best_instance = instance;
            best_score = score;
        } else {
            SDL_GameControllerClose(gc);
        }
    }

    SDL_JoystickID current_instance = -1;
    if (sdl_cntrl != NULL) {
        SDL_Joystick *joy = SDL_GameControllerGetJoystick(sdl_cntrl);
        current_instance = (joy != NULL) ? SDL_JoystickInstanceID(joy) : -1;
    }

    if (best != NULL && sdl_cntrl != NULL && best_instance == current_instance) {
        // Same physical controller: keep the existing handle.
        SDL_GameControllerClose(best);
        selected_instance = current_instance;
        selected_score = (selected_score >= 0) ? selected_score : best_score;
    } else {
        if (sdl_cntrl != NULL) {
            SDL_GameControllerClose(sdl_cntrl);
            sdl_cntrl = NULL;
        }
        sdl_cntrl = best;
        selected_instance = best_instance;
        selected_score = best_score;
    }
}

static void controller_sdl_read(OSContPad *pad) {
    if (!init_ok) {
        return;
    }

    SDL_GameControllerUpdate();

    static Uint32 last_scan;
    if (!last_scan || SDL_TICKS_PASSED(SDL_GetTicks(), last_scan + 1000)) {
        last_scan = SDL_GetTicks();
        controller_sdl_refresh();
    }

    if (sdl_cntrl == NULL || selected_score < 100) {
        // Only the Fire TV remote (no axes) is available; its buttons are
        // handled as keyboard events in gfx_sdl2.c.
        return;
    }

    if (SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_START)) pad->button |= START_BUTTON;
    if (SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) pad->button |= Z_TRIG;
    if (SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) pad->button |= R_TRIG;
    if (SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_A)) pad->button |= A_BUTTON;
    if (SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_B)) pad->button |= B_BUTTON; // Circle
    if (SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_X)) pad->button |= B_BUTTON; // Square

    int16_t leftx = SDL_GameControllerGetAxis(sdl_cntrl, SDL_CONTROLLER_AXIS_LEFTX);
    int16_t lefty = SDL_GameControllerGetAxis(sdl_cntrl, SDL_CONTROLLER_AXIS_LEFTY);
    int16_t rightx = SDL_GameControllerGetAxis(sdl_cntrl, SDL_CONTROLLER_AXIS_RIGHTX);
    int16_t righty = SDL_GameControllerGetAxis(sdl_cntrl, SDL_CONTROLLER_AXIS_RIGHTY);

    int16_t ltrig = SDL_GameControllerGetAxis(sdl_cntrl, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    int16_t rtrig = SDL_GameControllerGetAxis(sdl_cntrl, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);

#ifdef TARGET_WEB
    // Firefox has a bug: https://bugzilla.mozilla.org/show_bug.cgi?id=1606562
    // It sets down y to 32768.0f / 32767.0f, which is greater than the allowed 1.0f,
    // which SDL then converts to a int16_t by multiplying by 32767.0f, which overflows into -32768.
    // Maximum up will hence never become -32768 with the current version of SDL2,
    // so this workaround should be safe in compliant browsers.
    if (lefty == -32768) {
        lefty = 32767;
    }
    if (righty == -32768) {
        righty = 32767;
    }
#endif

    if (rightx < -0x4000) pad->button |= L_CBUTTONS;
    if (rightx > 0x4000) pad->button |= R_CBUTTONS;
    if (righty < -0x4000) pad->button |= U_CBUTTONS;
    if (righty > 0x4000) pad->button |= D_CBUTTONS;

    if (ltrig > 30 * 256) pad->button |= Z_TRIG;
    if (rtrig > 30 * 256) pad->button |= R_TRIG;

    uint32_t magnitude_sq = (uint32_t)(leftx * leftx) + (uint32_t)(lefty * lefty);
    if (magnitude_sq > (uint32_t)(DEADZONE * DEADZONE)) {
        // Game expects stick coordinates within -80..80
        // 32768 / 409 = ~80
        pad->stick_x = leftx / 409;
        pad->stick_y = -lefty / 409;
    }

    // The DS4 DPAD is a set of controller buttons, not axes: feed it into the
    // same stick fields the game reads for movement.
    bool dpad_up = SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_DPAD_UP);
    bool dpad_down = SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    bool dpad_left = SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    bool dpad_right = SDL_GameControllerGetButton(sdl_cntrl, SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    if (dpad_up != dpad_down) {
        pad->stick_y = dpad_up ? 80 : -80;
    }
    if (dpad_left != dpad_right) {
        pad->stick_x = dpad_right ? 80 : -80;
    }
}

struct ControllerAPI controller_sdl = {
    controller_sdl_init,
    controller_sdl_read
};

#endif
