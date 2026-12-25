/* SDL3 gamepads on the PS5: libScePad, one pad for each user signed in. After the SDL2 backend of
 * ps5-payload-dev/SDL (zlib licence, as SDL). An altered source, not part of SDL as released. */
#include "SDL_internal.h"

#ifdef SDL_JOYSTICK_PS5

#include "../SDL_sysjoystick.h"
#include "../SDL_joystick_c.h"

#define PS5_PAD_PORT_TYPE_STANDARD       0
#define PS5_PAD_PORT_TYPE_REMOTE_CONTROL 16

#define PS5_USER_ID_SYSTEM 0xff

#define PS5_PAD_ERROR_ALREADY_OPENED 0x80920004u

#define PS5_PAD_BUTTON_L3        0x0002
#define PS5_PAD_BUTTON_R3        0x0004
#define PS5_PAD_BUTTON_OPTIONS   0x0008
#define PS5_PAD_BUTTON_UP        0x0010
#define PS5_PAD_BUTTON_RIGHT     0x0020
#define PS5_PAD_BUTTON_DOWN      0x0040
#define PS5_PAD_BUTTON_LEFT      0x0080
#define PS5_PAD_BUTTON_L2        0x0100
#define PS5_PAD_BUTTON_R2        0x0200
#define PS5_PAD_BUTTON_L1        0x0400
#define PS5_PAD_BUTTON_R1        0x0800
#define PS5_PAD_BUTTON_TRIANGLE  0x1000
#define PS5_PAD_BUTTON_CIRCLE    0x2000
#define PS5_PAD_BUTTON_CROSS     0x4000
#define PS5_PAD_BUTTON_SQUARE    0x8000
#define PS5_PAD_BUTTON_TOUCH_PAD 0x100000

typedef struct PS5_PadTouch
{
    Uint16 x;
    Uint16 y;
    Uint8 finger;
    Uint8 pad[3];
} PS5_PadTouch;

typedef struct PS5_PadTouchData
{
    Uint8 fingers;
    Uint8 pad1[3];
    Uint32 pad2;
    PS5_PadTouch touch[2];
} PS5_PadTouchData;

typedef struct PS5_PadColor
{
    Uint8 r;
    Uint8 g;
    Uint8 b;
    Uint8 a;
} PS5_PadColor;

typedef struct PS5_PadVibration {
    Uint8 large_motor;
    Uint8 small_motor;
} PS5_PadVibration;

typedef struct PS5_PadData
{
    Uint32 buttons;
    struct
    {
        Uint8 x;
        Uint8 y;
    } leftStick;
    struct
    {
        Uint8 x;
        Uint8 y;
    } rightStick;
    struct
    {
        Uint8 l2;
        Uint8 r2;
    } analogButtons;
    Uint16 padding;
    struct
    {
        float x;
        float y;
        float z;
        float w;
    } quat;
    struct
    {
        float x;
        float y;
        float z;
    } vel;
    struct
    {
        float x;
        float y;
        float z;
    } acell;
    PS5_PadTouchData touch;
    Uint8 connected;
    Uint64 timestamp;
    Uint8 ext[16];
    Uint8 count;
    Uint8 unknown[15];
} PS5_PadData;

int scePadInit(void);
int scePadOpen(int user, int type, int index, void *parameter);
int scePadReadState(int handle, PS5_PadData *data);
int scePadSetLightBar(int handle, const PS5_PadColor *color);
int scePadSetVibrationMode(int handle, int mode);
int scePadSetVibration(int handle, const PS5_PadVibration *vibration);
int scePadClose(int handle);
int sceUserServiceInitialize(void *parameters);
int sceUserServiceGetLoginUserIdList(int users[4]);

#define MAX_USERS 4
#define USER_NONE (-1)
#define USER_SERVICE_ALREADY 0x80960003u
#define DETECT_EVERY_MS 1000
#define VENDOR_SONY 0x054c
#define PRODUCT_DUALSENSE 0x0ce6
#define PAD_NAME "DualSense Wireless Controller"

/* SDL's buttons by number; the mapping below names them. */
static const Uint32 buttons[] = {
    PS5_PAD_BUTTON_CROSS,   PS5_PAD_BUTTON_CIRCLE, PS5_PAD_BUTTON_SQUARE, PS5_PAD_BUTTON_TRIANGLE,
    PS5_PAD_BUTTON_TOUCH_PAD, /* "back": programs are not given the Create button */
    PS5_PAD_BUTTON_OPTIONS, PS5_PAD_BUTTON_L3,     PS5_PAD_BUTTON_R3,     PS5_PAD_BUTTON_L1,
    PS5_PAD_BUTTON_R1,      PS5_PAD_BUTTON_UP,     PS5_PAD_BUTTON_DOWN,   PS5_PAD_BUTTON_LEFT,
    PS5_PAD_BUTTON_RIGHT
};

typedef struct Pad
{
    int user;
    int handle; /* below 0: not open */
    SDL_JoystickID id; /* 0: none */
} Pad;

static Pad pads[MAX_USERS];
static Uint64 next_detect;

static Pad *pad_at(int device_index)
{
    for (int i = 0; i < MAX_USERS; ++i) {
        if (pads[i].id != 0 && device_index-- == 0) {
            return &pads[i];
        }
    }
    return NULL;
}

static Pad *pad_of(SDL_Joystick *joystick)
{
    for (int i = 0; i < MAX_USERS; ++i) {
        if (pads[i].id != 0 && pads[i].id == joystick->instance_id) {
            return &pads[i];
        }
    }
    return NULL;
}

static bool listed(const int *users, int user)
{
    for (int i = 0; i < MAX_USERS; ++i) {
        if (users[i] == user) {
            return true;
        }
    }
    return false;
}

static void detect_now(void)
{
    int users[MAX_USERS] = { USER_NONE, USER_NONE, USER_NONE, USER_NONE };
    if (sceUserServiceGetLoginUserIdList(users) != 0) {
        return;
    }
    /* those signed out, by user: the list's order may change */
    for (int i = 0; i < MAX_USERS; ++i) {
        if (pads[i].id != 0 && !listed(users, pads[i].user)) {
            const SDL_JoystickID id = pads[i].id;
            if (pads[i].handle >= 0) {
                scePadClose(pads[i].handle);
            }
            pads[i].handle = -1;
            pads[i].user = USER_NONE;
            pads[i].id = 0;
            SDL_PrivateJoystickRemoved(id);
        }
    }
    for (int i = 0; i < MAX_USERS; ++i) {
        Pad *room = NULL;
        bool known = users[i] == USER_NONE;
        for (int k = 0; k < MAX_USERS && !known; ++k) {
            known = pads[k].id != 0 && pads[k].user == users[i];
            if (room == NULL && pads[k].id == 0) {
                room = &pads[k];
            }
        }
        if (!known && room != NULL) {
            room->user = users[i];
            room->handle = -1;
            room->id = SDL_GetNextObjectID();
            SDL_PrivateJoystickAdded(room->id);
        }
    }
}

static bool PS5_JoystickInit(void)
{
    int error;
    for (int i = 0; i < MAX_USERS; ++i) {
        pads[i].user = USER_NONE;
        pads[i].handle = -1;
        pads[i].id = 0;
    }
    error = sceUserServiceInitialize(NULL);
    if (error != 0 && (Uint32)error != USER_SERVICE_ALREADY) {
        return SDL_SetError("sceUserServiceInitialize: 0x%08x", (unsigned)error);
    }
    error = scePadInit();
    if (error != 0) {
        return SDL_SetError("scePadInit: 0x%08x", (unsigned)error);
    }
    detect_now();
    return true;
}

static int PS5_JoystickGetCount(void)
{
    int count = 0;
    for (int i = 0; i < MAX_USERS; ++i) {
        count += pads[i].id != 0;
    }
    return count;
}

static void PS5_JoystickDetect(void)
{
    const Uint64 now = SDL_GetTicks();
    if (now >= next_detect) {
        next_detect = now + DETECT_EVERY_MS;
        detect_now();
    }
}

static bool PS5_JoystickIsDevicePresent(Uint16 vendor, Uint16 product, Uint16 version, const char *name)
{
    return false;
}

static const char *PS5_JoystickGetDeviceName(int device_index)
{
    return PAD_NAME;
}

static const char *PS5_JoystickGetDevicePath(int device_index)
{
    return NULL;
}

static int PS5_JoystickGetDeviceSteamVirtualGamepadSlot(int device_index)
{
    return -1;
}

static int PS5_JoystickGetDevicePlayerIndex(int device_index)
{
    return -1;
}

static void PS5_JoystickSetDevicePlayerIndex(int device_index, int player_index)
{
}

static SDL_GUID PS5_JoystickGetDeviceGUID(int device_index)
{
    return SDL_CreateJoystickGUID(SDL_HARDWARE_BUS_BLUETOOTH, VENDOR_SONY, PRODUCT_DUALSENSE, 0, NULL, PAD_NAME, 0, 0);
}

static SDL_JoystickID PS5_JoystickGetDeviceInstanceID(int device_index)
{
    const Pad *pad = pad_at(device_index);
    return pad ? pad->id : 0;
}

static bool PS5_JoystickOpen(SDL_Joystick *joystick, int device_index)
{
    Pad *pad = pad_at(device_index);
    if (!pad) {
        return SDL_SetError("no pad %d", device_index);
    }
    pad->handle = scePadOpen(pad->user, PS5_PAD_PORT_TYPE_STANDARD, 0, NULL);
    if (pad->handle < 0) {
        return SDL_SetError("scePadOpen: 0x%08x", (unsigned)pad->handle);
    }
    scePadSetVibrationMode(pad->handle, 2); /* the two motors of old; without it only the rumble is lost */
    joystick->nbuttons = SDL_arraysize(buttons);
    joystick->naxes = 6;
    joystick->nhats = 0;
    SDL_SetBooleanProperty(SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RGB_LED_BOOLEAN, true);
    SDL_SetBooleanProperty(SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, true);
    return true;
}

static bool PS5_JoystickRumble(SDL_Joystick *joystick, Uint16 low, Uint16 high)
{
    const Pad *pad = pad_of(joystick);
    const PS5_PadVibration vibration = { (Uint8)(low >> 8), (Uint8)(high >> 8) };
    return pad && scePadSetVibration(pad->handle, &vibration) == 0 ? true : SDL_SetError("no rumble");
}

static bool PS5_JoystickRumbleTriggers(SDL_Joystick *joystick, Uint16 left, Uint16 right)
{
    return SDL_Unsupported();
}

static bool PS5_JoystickSetLED(SDL_Joystick *joystick, Uint8 red, Uint8 green, Uint8 blue)
{
    const Pad *pad = pad_of(joystick);
    const PS5_PadColor color = { red, green, blue, 255 };
    return pad && scePadSetLightBar(pad->handle, &color) == 0 ? true : SDL_SetError("no light bar");
}

static bool PS5_JoystickSendEffect(SDL_Joystick *joystick, const void *data, int size)
{
    return SDL_Unsupported();
}

static bool PS5_JoystickSetSensorsEnabled(SDL_Joystick *joystick, bool enabled)
{
    return SDL_Unsupported();
}

/* 0-255 to SDL's range */
static Sint16 axis(Uint8 value)
{
    return (Sint16)(value * 257 - 32768);
}

static void PS5_JoystickUpdate(SDL_Joystick *joystick)
{
    const Pad *pad = pad_of(joystick);
    const Uint64 now = SDL_GetTicksNS();
    PS5_PadData data;
    SDL_zero(data);
    if (!pad || pad->handle < 0 || scePadReadState(pad->handle, &data) != 0) {
        return;
    }
    if (!data.connected) { /* turned off: nothing is held */
        SDL_zero(data);
        data.leftStick.x = data.leftStick.y = data.rightStick.x = data.rightStick.y = 128;
    }
    /* SDL sends only what changed */
    SDL_SendJoystickAxis(now, joystick, 0, axis(data.leftStick.x));
    SDL_SendJoystickAxis(now, joystick, 1, axis(data.leftStick.y));
    SDL_SendJoystickAxis(now, joystick, 2, axis(data.rightStick.x));
    SDL_SendJoystickAxis(now, joystick, 3, axis(data.rightStick.y));
    SDL_SendJoystickAxis(now, joystick, 4, axis(data.analogButtons.l2));
    SDL_SendJoystickAxis(now, joystick, 5, axis(data.analogButtons.r2));
    for (int i = 0; i < (int)SDL_arraysize(buttons); ++i) {
        SDL_SendJoystickButton(now, joystick, (Uint8)i, (data.buttons & buttons[i]) != 0);
    }
}

static void PS5_JoystickClose(SDL_Joystick *joystick)
{
    Pad *pad = pad_of(joystick);
    if (pad && pad->handle >= 0) {
        scePadClose(pad->handle);
        pad->handle = -1;
    }
}

static void PS5_JoystickQuit(void)
{
}

static bool PS5_JoystickGetGamepadMapping(int device_index, SDL_GamepadMapping *out)
{
    SDL_InputMapping *const by_button[] = { &out->a, &out->b, &out->x, &out->y, &out->back, &out->start,
                                            &out->leftstick, &out->rightstick, &out->leftshoulder,
                                            &out->rightshoulder, &out->dpup, &out->dpdown, &out->dpleft,
                                            &out->dpright };
    SDL_InputMapping *const by_axis[] = { &out->leftx, &out->lefty, &out->rightx, &out->righty,
                                          &out->lefttrigger, &out->righttrigger };
    SDL_COMPILE_TIME_ASSERT(ps5_buttons, SDL_arraysize(by_button) == SDL_arraysize(buttons));
    for (Uint8 i = 0; i < SDL_arraysize(by_button); ++i) {
        by_button[i]->kind = EMappingKind_Button;
        by_button[i]->target = i;
    }
    for (Uint8 i = 0; i < SDL_arraysize(by_axis); ++i) {
        by_axis[i]->kind = EMappingKind_Axis;
        by_axis[i]->target = i;
    }
    return true;
}

SDL_JoystickDriver SDL_PS5_JoystickDriver = {
    PS5_JoystickInit,
    PS5_JoystickGetCount,
    PS5_JoystickDetect,
    PS5_JoystickIsDevicePresent,
    PS5_JoystickGetDeviceName,
    PS5_JoystickGetDevicePath,
    PS5_JoystickGetDeviceSteamVirtualGamepadSlot,
    PS5_JoystickGetDevicePlayerIndex,
    PS5_JoystickSetDevicePlayerIndex,
    PS5_JoystickGetDeviceGUID,
    PS5_JoystickGetDeviceInstanceID,
    PS5_JoystickOpen,
    PS5_JoystickRumble,
    PS5_JoystickRumbleTriggers,
    PS5_JoystickSetLED,
    PS5_JoystickSendEffect,
    PS5_JoystickSetSensorsEnabled,
    PS5_JoystickUpdate,
    PS5_JoystickClose,
    PS5_JoystickQuit,
    PS5_JoystickGetGamepadMapping,
};

#endif /* SDL_JOYSTICK_PS5 */
