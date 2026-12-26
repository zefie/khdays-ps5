/* A test of what the port needs from the PS5, before the game itself is run there. It uses the port's own code:
 * the memory map (memory_posix.c), the threads' switch (context_x86_64.S), the start (ps5.c) and the SDL drivers.
 *
 * First the memory and the switch, then a picture drawn by the CPU, the pad and a tone. The graphics card is left
 * alone unless Triangle is pressed: then Vulkan is loaded and colours are shown for a few seconds.
 *
 *   Cross: a tone while held   Triangle: the graphics card's test   Options: end (or 2 minutes without a press)
 *
 * Every step is written to log.txt before it is taken, so the last line names the one that failed.
 * On Linux (build_ps5.py --linux) the same program runs the parts that are not the console's. */
#include "../../host/app/context.h"
#include "../../host/posix/ps5.h"
#include "../../host/posix/registers.h"
#include "../../runtime/core/runtime.h"
#include "../../runtime/core/window.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <vulkan/vulkan.h> /* SDL's own copy (port/CMakeLists.txt) */
#include <SDL3/SDL_vulkan.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#define WIDTH 1920
#define HEIGHT 1080
#define IDLE_MS 120000
#define SWITCHES 10000
#define GPU_FRAMES 300

/* What memory_posix.c asks of the rest of the port. */
unsigned char *khdays_window;
int khdays_game_heap_ds_memory(void)
{
    return 0;
}
void khdays_snd7_native_set_ds_base(uintptr_t base)
{
    (void)base;
}

static int failures;

static void say(const char *format, ...)
{
    va_list list;
    va_start(list, format);
    vfprintf(stderr, format, list);
    va_end(list);
    fputc('\n', stderr);
    fflush(stderr);
    fsync(fileno(stderr)); /* on the drive before the next step */
}

void khdays_log(const char *format, ...)
{
    (void)format; /* memory_posix.c says the same on stderr */
}

#if defined(KHDAYS_PS5_TITLE)
#define OWN_FILE "sce_sys/param.json"
#else
#define OWN_FILE "homebrew.js"
#endif

static void failed(const char *format, ...)
{
    char text[400];
    va_list list;
    va_start(list, format);
    vsnprintf(text, sizeof(text), format, list);
    va_end(list);
    ++failures;
    say("FAILED: %s", text);
#if defined(__PROSPERO__)
    khdays_ps5_notify(text);
#endif
}

#if defined(__PROSPERO__)
int sceKernelConfiguredFlexibleMemorySize(size_t *size);
int sceKernelAvailableFlexibleMemorySize(size_t *size);
static void memory_left(const char *when)
{
    size_t all = 0, left = 0;
    sceKernelConfiguredFlexibleMemorySize(&all);
    sceKernelAvailableFlexibleMemorySize(&left);
    say("memory %s: %u of %u MB free", when, (unsigned)(left >> 20), (unsigned)(all >> 20));
}
#else
static void memory_left(const char *when)
{
    (void)when;
}
#endif

#if defined(__PROSPERO__)

typedef struct VirtualQuery {
    uintptr_t start, end;
    int64_t offset;
    int protection, type;
    unsigned flags; /* flexible, direct, stack, pooled, committed: bits 0 to 4 */
    char name[32];
    char more[64]; /* room, should the console's be longer */
} VirtualQuery;
int sceKernelVirtualQuery(const void *address, int flags, VirtualQuery *info, size_t size);

/* What is mapped where the graphics library wants its memory (0xfe0000000, 256 MB). */
static void list_maps(const char *when)
{
    uintptr_t at = 0xe00000000u;
    say("mapped from 0xe00000000 to 0x1100000000, %s:", when);
    for (int n = 0; at < 0x1100000000u && n < 100; ++n) {
        VirtualQuery q;
        memset(&q, 0, sizeof(q));
        if (sceKernelVirtualQuery((const void *)at, 1 /* or the next one up */, &q, 72) != 0 || q.end <= at) {
            break;
        }
        q.name[31] = '\0';
        if (q.start < 0x1100000000u) {
            say("  %lx-%lx protection %x type %d flags %x offset %lx \"%s\"", (unsigned long)q.start,
                (unsigned long)q.end, (unsigned)q.protection, q.type, q.flags, (unsigned long)q.offset, q.name);
        }
        at = q.end;
    }
}

#endif

static volatile int faults, last_signal;
static volatile uintptr_t last_pc;

static void on_fault(int number, siginfo_t *info, void *context)
{
    last_signal = number;
    last_pc = KHDAYS_REGISTER_PC((const ucontext_t *)context);
    ++faults;
    if (khdays_heaps_commit(info->si_addr)) {
        return;
    }
    say("CRASH: signal %d, address %p, at %p", number, info->si_addr, (void *)last_pc);
#if defined(__PROSPERO__)
    say("  offset in the program +0x%lx", (unsigned long)(last_pc - (uintptr_t)khdays_ps5_image()));
    khdays_ps5_notify("the test crashed; see log.txt");
#endif
    _exit(3);
}

static int test_memory(void)
{
    struct sigaction action;
    volatile unsigned char *ram, *mirror, *heap;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = on_fault;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSEGV, &action, NULL);
    sigaction(SIGBUS, &action, NULL);
    memory_left("at the start");
    say("the memory map...");
    if (!khdays_memory_map()) {
        failed("the memory map (the line above says which part)");
        return 0;
    }
    say("the memory map: made at %p", (void *)khdays_window);
    memory_left("after the map");
    ram = (volatile unsigned char *)KHDAYS_W(0x02001234u);
    mirror = (volatile unsigned char *)KHDAYS_W(0x02401234u);
    *ram = 0x5a;
    if (*mirror != 0x5a) {
        failed("main RAM's mirror does not show what is written to main RAM");
        return 0;
    }
    say("main RAM and its mirror: right");
    say("the heaps' first touch...");
    for (unsigned a = KHDAYS_HEAPS_BASE; a < KHDAYS_HEAPS_BASE + 0x1000000u; a += 0x10000u) { /* 16 MB */
        heap = (volatile unsigned char *)KHDAYS_W(a + 0x123u);
        if (*heap != 0) {
            failed("the heap at %08x is not zero at first", a);
            return 0;
        }
        *heap = (unsigned char)(a >> 16);
    }
    for (unsigned a = KHDAYS_HEAPS_BASE; a < KHDAYS_HEAPS_BASE + 0x1000000u; a += 0x10000u) {
        if (*(volatile unsigned char *)KHDAYS_W(a + 0x123u) != (unsigned char)(a >> 16)) {
            failed("the heap at %08x lost what was written", a);
            return 0;
        }
    }
    say("the heaps' first touch: right (%d faults taken, signal %d, last at %p)", faults, last_signal, (void *)last_pc);
    if (faults > 0 && last_pc == 0) {
        failed("the registers were not found in the signal's frame: crash reports will lack addresses");
    }
    memory_left("with 16 MB of the heaps in use");
    khdays_heaps_reset();
    if (*(volatile unsigned char *)KHDAYS_W(KHDAYS_HEAPS_BASE + 0x123u) != 0) {
        failed("the heaps are not empty after a reset");
        return 0;
    }
    memory_left("after the heaps' reset");
    return 1;
}

static KhdaysContext *test_main, *test_other;
static int switches;

static void other(void *unused)
{
    (void)unused;
    for (;;) {
        ++switches;
        khdays_context_switch(test_main);
    }
}

static int test_switch(void)
{
    say("the threads' switch...");
    test_main = khdays_context_init();
    test_other = khdays_context_create(other, NULL);
    if (test_main == NULL || test_other == NULL) {
        failed("no context");
        return 0;
    }
    for (int i = 0; i < SWITCHES; ++i) {
        khdays_context_switch(test_other);
    }
    if (switches != SWITCHES) {
        failed("the threads' switch: %d of %d", switches, SWITCHES);
        return 0;
    }
    say("the threads' switch: right (%d)", switches);
    return 1;
}

static SDL_AtomicInt tone;

static void SDLCALL sound(void *unused, SDL_AudioStream *stream, int more, int total)
{
    static unsigned at;
    Sint16 samples[512];
    (void)unused;
    (void)total;
    while (more > 0) {
        for (int i = 0; i < 256; ++i, ++at) {
            const Sint16 v = SDL_GetAtomicInt(&tone) ? (Sint16)((at / 55) & 1 ? 2500 : -2500) : 0;
            samples[2 * i] = samples[2 * i + 1] = v;
        }
        SDL_PutAudioStreamData(stream, samples, sizeof(samples));
        more -= (int)sizeof(samples);
    }
}

static void draw(SDL_Surface *s, int frame, int fps, const char *input, const char *const *lines, int count)
{
    static const Uint8 bars[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
                                     {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0}};
    static SDL_Renderer *text;
    static SDL_Surface *text_of;
    char line[160];
    for (int i = 0; i < 8; ++i) {
        const SDL_Rect r = {i * s->w / 8, 0, s->w / 8, s->h / 3};
        SDL_FillSurfaceRect(s, &r, SDL_MapSurfaceRGB(s, bars[i][0], bars[i][1], bars[i][2]));
    }
    {
        const SDL_Rect rest = {0, s->h / 3, s->w, s->h - s->h / 3};
        const SDL_Rect box = {frame * 8 % (s->w - 80), s->h - 140, 80, 80};
        SDL_FillSurfaceRect(s, &rest, SDL_MapSurfaceRGB(s, 16, 32, 64));
        SDL_FillSurfaceRect(s, &box, SDL_MapSurfaceRGB(s, 255, 192, 0));
    }
    if (text == NULL || text_of != s) {
        if (text != NULL) {
            SDL_DestroyRenderer(text);
        }
        text = SDL_CreateSoftwareRenderer(s);
        text_of = s;
        if (text == NULL) {
            return;
        }
    }
    SDL_SetRenderScale(text, 3, 3);
    SDL_SetRenderDrawColor(text, 255, 255, 255, 255);
    snprintf(line, sizeof(line), "358/2 Days port: console test   %d fps", fps);
    SDL_RenderDebugText(text, 40, 130, line);
    for (int i = 0; i < count; ++i) {
        SDL_RenderDebugText(text, 40, (float)(150 + 12 * i), lines[i]);
    }
    snprintf(line, sizeof(line), "input: %s", input);
    SDL_RenderDebugText(text, 40, 220, line);
    SDL_RenderDebugText(text, 40, 240, "Cross: tone    Triangle: GRAPHICS CARD test    Options: end");
    SDL_RenderPresent(text);
}

/* The closing or the card's test stuck: after STUCK_MS without a step a second thread interrupts the first, which writes where it is
 * and the code addresses on its stack. Offsets in libvulkan.so.1 are from its own start: its symbol table names them. */
#define STUCK_MS 10000
#define REPORTS 3
static SDL_AtomicInt gpu_step, gpu_over;
static pthread_t gpu_thread;
static const uintptr_t *gpu_stack_top; /* test_gpu's frame: the stack is mapped up to there */
static uintptr_t vulkan_symbol; /* vkGetInstanceProcAddr's address: the driver's start is this less its offset */

static void on_stuck(int number, siginfo_t *info, void *context)
{
    const uintptr_t pc = KHDAYS_REGISTER_PC((const ucontext_t *)context);
    const uintptr_t *stack = (const uintptr_t *)__builtin_frame_address(0);
    (void)number;
    (void)info;
    say("STUCK: at %p; vkGetInstanceProcAddr is at %p", (void *)pc, (void *)vulkan_symbol);
#if defined(__PROSPERO__)
    if (khdays_ps5_is_code((const void *)pc)) {
        say("  at program +0x%lx", (unsigned long)(pc - (uintptr_t)khdays_ps5_image()));
    }
    for (const uintptr_t *word = stack; word < gpu_stack_top; ++word) {
        if (khdays_ps5_is_code((const void *)*word)) {
            say("  program +0x%lx", (unsigned long)(*word - (uintptr_t)khdays_ps5_image()));
        }
    }
#endif
    for (int shown = 0; stack < gpu_stack_top && shown < 60; ++stack) {
        if (vulkan_symbol != 0 && *stack + 0x100000 > vulkan_symbol && *stack < vulkan_symbol + 0x730000) {
            say("  vulkan %+ld", (long)(*stack - vulkan_symbol));
            ++shown;
        }
    }
}

static void *watch(void *unused)
{
    int step = SDL_GetAtomicInt(&gpu_step), reports = 0;
    Uint64 since = SDL_GetTicks();
    (void)unused;
    while (!SDL_GetAtomicInt(&gpu_over) && reports < REPORTS) {
        SDL_Delay(100);
        if (SDL_GetAtomicInt(&gpu_step) != step) {
            step = SDL_GetAtomicInt(&gpu_step);
            since = SDL_GetTicks();
        } else if (SDL_GetTicks() - since >= STUCK_MS) {
            say("STUCK: no step for %d s, after step %d", STUCK_MS / 1000, step);
            if (pthread_kill(gpu_thread, SIGUSR1) != 0) {
                say("STUCK: the thread cannot be interrupted");
            }
            ++reports;
            since = SDL_GetTicks();
        }
    }
    return NULL;
}

/* The way the game draws: SDL's GPU device on Vulkan. */
static void run_gpu(void)
{
    SDL_Window *window;
    SDL_GPUDevice *device;
    SDL_PropertiesID props = SDL_CreateProperties();
    Uint64 started;
    int shown = 0;
    say("gpu: loading Vulkan and making the device...");
    SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    /* the features the game does without too (gpu_present.c) */
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    device = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    if (device == NULL) {
        failed("gpu: no device: %s", SDL_GetError());
#if defined(__PROSPERO__)
        list_maps("after the device was refused"); /* AGC's own block belongs at 0xfe0000000 */
#endif
        return;
    }
    say("gpu: %s, making the window...",
        SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device), SDL_PROP_GPU_DEVICE_NAME_STRING, "an unnamed card"));
    SDL_AddAtomicInt(&gpu_step, 1);
    window = SDL_CreateWindow("test", WIDTH, HEIGHT, SDL_WINDOW_FULLSCREEN);
    if (window == NULL || !SDL_ClaimWindowForGPUDevice(device, window)) {
        failed("gpu: no window: %s", SDL_GetError());
        SDL_DestroyGPUDevice(device);
        return;
    }
    say("gpu: the first picture...");
    started = SDL_GetTicks();
    for (int i = 0; i < GPU_FRAMES; ++i) {
        SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
        SDL_GPUTexture *picture = NULL;
        Uint32 w = 0, h = 0;
        SDL_AddAtomicInt(&gpu_step, 1);
        if (i < 3) {
            say("gpu: picture %d: waiting for the display's...", i);
        }
        SDL_PumpEvents();
        if (commands == NULL || !SDL_WaitAndAcquireGPUSwapchainTexture(commands, window, &picture, &w, &h)) {
            failed("gpu: picture %d: %s", i, SDL_GetError());
            break;
        }
        if (picture != NULL) {
            SDL_GPUColorTargetInfo target;
            SDL_zero(target);
            target.texture = picture;
            target.load_op = SDL_GPU_LOADOP_CLEAR;
            target.store_op = SDL_GPU_STOREOP_STORE;
            target.clear_color.r = i < 100 ? 0.8f : 0.0f;
            target.clear_color.g = i >= 100 && i < 200 ? 0.8f : 0.0f;
            target.clear_color.b = i >= 200 ? 0.8f : 0.0f;
            target.clear_color.a = 1.0f;
            SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, &target, 1, NULL));
            ++shown;
        }
        if (i < 3) {
            say("gpu: picture %d: submitting...", i);
        }
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            failed("gpu: submitting picture %d: %s", i, SDL_GetError());
            break;
        }
        if (i == 0) {
            say("gpu: the first picture is out, %u x %u", w, h);
        }
    }
    {
        const Uint64 took = SDL_GetTicks() - started;
        say("gpu: %d pictures in %u ms (%u a second)", shown, (unsigned)took,
            took > 0 ? (unsigned)((Uint64)shown * 1000 / took) : 0u);
    }
    SDL_AddAtomicInt(&gpu_step, 1);
    say("gpu: closing...");
    SDL_WaitForGPUIdle(device);
    SDL_ReleaseWindowFromGPUDevice(device, window);
    SDL_DestroyWindow(window);
    SDL_DestroyGPUDevice(device);
    say("gpu: closed");
}

static pthread_t watcher;
static int watched;

/* From here on each step is said, and a stuck one reported. `top`: the caller's frame. */
static void watch_start(const void *top)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = on_stuck;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    sigaction(SIGUSR1, &action, NULL);
    gpu_thread = pthread_self();
    gpu_stack_top = (const uintptr_t *)top;
    watched = pthread_create(&watcher, NULL, watch, NULL) == 0;
}

static void watch_end(void)
{
    SDL_SetAtomicInt(&gpu_over, 1);
    if (watched) {
        pthread_join(watcher, NULL);
    }
}

static void step(const char *text)
{
    SDL_AddAtomicInt(&gpu_step, 1);
    say("%s", text);
}

#if defined(KHDAYS_PS5_TITLE)
extern int khdays_ps5_agc_result; /* ps5_title.c */
#endif

/* Vulkan asked step by step for what SDL's GPU device needs of it: SDL itself only says "unsupported". */
static void probe_vulkan(void)
{
    static const char *const names[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    const PFN_vkGetInstanceProcAddr get = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    const PFN_vkCreateInstance create = (PFN_vkCreateInstance)get(NULL, "vkCreateInstance");
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice cards[4];
    uint32_t count = SDL_arraysize(cards);
    VkResult result;
#if defined(__PROSPERO__)
    info.enabledExtensionCount = SDL_arraysize(names);
    info.ppEnabledExtensionNames = names;
#else
    (void)names;
#endif
    result = create != NULL ? create(&info, NULL, &instance) : VK_ERROR_INITIALIZATION_FAILED;
    if (result != VK_SUCCESS) {
        failed("vulkan: no instance: %d", (int)result);
        return;
    }
#define ASK(name) const PFN_vk##name name = (PFN_vk##name)get(instance, "vk" #name)
    ASK(EnumeratePhysicalDevices);
    ASK(GetPhysicalDeviceProperties);
    ASK(GetPhysicalDeviceFeatures);
    ASK(GetPhysicalDeviceQueueFamilyProperties);
    ASK(EnumerateDeviceExtensionProperties);
    ASK(DestroyInstance);
#undef ASK
    result = EnumeratePhysicalDevices(instance, &count, cards);
    say("vulkan: %u cards, result %d", (unsigned)count, (int)result);
    if ((result != VK_SUCCESS && result != VK_INCOMPLETE) || count == 0) {
#if defined(KHDAYS_PS5_TITLE)
        failed("vulkan: no card (result %d); sceAgcInit: 0x%08x", (int)result, (unsigned)khdays_ps5_agc_result);
#else
        failed("vulkan: no card (result %d)", (int)result);
#endif
    }
    for (uint32_t i = 0; (result == VK_SUCCESS || result == VK_INCOMPLETE) && i < count; ++i) {
        VkPhysicalDeviceProperties card;
        VkPhysicalDeviceFeatures has;
        VkQueueFamilyProperties families[8];
        uint32_t family_count = SDL_arraysize(families), extension_count = 0;
        VkExtensionProperties *extensions;
        int swapchain = 0, draws = 0;
        GetPhysicalDeviceProperties(cards[i], &card);
        GetPhysicalDeviceFeatures(cards[i], &has);
        GetPhysicalDeviceQueueFamilyProperties(cards[i], &family_count, families);
        for (uint32_t q = 0; q < family_count; ++q) {
            draws |= (families[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
        }
        EnumerateDeviceExtensionProperties(cards[i], NULL, &extension_count, NULL);
        extensions = SDL_calloc(extension_count + 1, sizeof(*extensions));
        if (extensions != NULL) {
            EnumerateDeviceExtensionProperties(cards[i], NULL, &extension_count, extensions);
            for (uint32_t e = 0; e < extension_count; ++e) {
                swapchain |= strcmp(extensions[e].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
            }
            SDL_free(extensions);
        }
        say("vulkan: %s, %u.%u.%u", card.deviceName, VK_VERSION_MAJOR(card.apiVersion),
            VK_VERSION_MINOR(card.apiVersion), VK_VERSION_PATCH(card.apiVersion));
        if (!has.independentBlend || !has.sampleRateShading || !has.imageCubeArray || !has.samplerAnisotropy ||
            !swapchain || !draws) {
            failed("vulkan: %s lacks: %s%s%s%s%s%s", card.deviceName, has.independentBlend ? "" : "independentBlend ",
                   has.sampleRateShading ? "" : "sampleRateShading ", has.imageCubeArray ? "" : "imageCubeArray ",
                   has.samplerAnisotropy ? "" : "samplerAnisotropy ", swapchain ? "" : "VK_KHR_swapchain ",
                   draws ? "" : "a graphics queue");
        } else {
            say("vulkan: has the features SDL needs");
        }
    }
    DestroyInstance(instance, NULL);
}

static void test_gpu(void)
{
    /* loaded here first, so that its address is known before the device is made */
    step("gpu: loading the driver...");
    if (SDL_Vulkan_LoadLibrary(NULL)) {
        vulkan_symbol = (uintptr_t)SDL_Vulkan_GetVkGetInstanceProcAddr();
        say("gpu: the driver is loaded, vkGetInstanceProcAddr at %p", (void *)vulkan_symbol);
    } else {
        failed("gpu: no driver: %s", SDL_GetError());
        return;
    }
    step("gpu: asking Vulkan...");
    probe_vulkan();
    SDL_SetLogPriorities(SDL_LOG_PRIORITY_VERBOSE); /* SDL's reasons, into the log */
    step("gpu: SDL's device...");
    run_gpu();
    step("gpu: letting go of the driver...");
    SDL_Vulkan_UnloadLibrary();
}

int main(int argc, char **argv)
{
    SDL_Window *window;
    SDL_AudioStream *stream = NULL;
    const char *lines[3];
    char input[80] = "none";
    Uint64 last_press, second;
    int frame = 0, frames = 0, fps = 0, run = 1, gpu = 0;
#if defined(__PROSPERO__)
    khdays_ps5_start(argc, argv);
#else
    gpu = argc > 1 && strcmp(argv[1], "--gpu") == 0;
#endif
    say("the console test starts");
#if defined(__PROSPERO__)
    { /* the game opens its data by relative paths */
        FILE *f = fopen(OWN_FILE, "rb");
        if (f == NULL) {
            failed("a file by its relative path: %s", strerror(errno));
        } else {
            say("a file by its relative path: right");
            fclose(f);
        }
#if !defined(KHDAYS_PS5_TITLE) /* a title is ended for a system call of its own */
        { /* past ps5_paths.c: whether the console itself takes one, which is websrv's to arrange */
            const int file = (int)syscall(SYS_open, OWN_FILE, O_RDONLY, 0);
            say("the console's own relative paths: %s", file >= 0 ? "right" : strerror(errno));
            if (file >= 0) {
                close(file);
            }
        }
#endif
    }
#endif
    lines[0] = test_memory() ? "memory: right" : "memory: FAILED, see log.txt";
    lines[1] = khdays_window != NULL && test_switch() ? "threads: right" : "threads: FAILED, see log.txt";
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0"); /* the CPU alone: no renderer tried, so no Vulkan */
    say("SDL's video...");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        failed("video: %s", SDL_GetError());
        return 1;
    }
    window = SDL_CreateWindow("test", WIDTH, HEIGHT, SDL_WINDOW_FULLSCREEN);
    if (window == NULL || SDL_GetWindowSurface(window) == NULL) {
        failed("the CPU's picture: %s", SDL_GetError());
        return 1;
    }
    say("the CPU's picture: %d x %d, driver %s", SDL_GetWindowSurface(window)->w, SDL_GetWindowSurface(window)->h,
        SDL_GetCurrentVideoDriver());
    say("the pads...");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        failed("pads: %s", SDL_GetError());
    }
    say("the sound...");
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        const SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, 48000};
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, sound, NULL);
    }
    if (stream == NULL || !SDL_ResumeAudioStreamDevice(stream)) {
        failed("sound: %s", SDL_GetError());
    }
    lines[2] = stream != NULL ? "sound: open" : "sound: FAILED, see log.txt";
    say("showing pictures");
    last_press = second = SDL_GetTicks();
    while (run) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                run = 0;
            } else if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
                say("pad: %s", SDL_OpenGamepad(event.gdevice.which) != NULL ? "open" : SDL_GetError());
            } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
                const SDL_GamepadButton b = (SDL_GamepadButton)event.gbutton.button;
                last_press = SDL_GetTicks();
                if (event.gbutton.down) {
                    snprintf(input, sizeof(input), "%s", SDL_GetGamepadStringForButton(b));
                    say("input: %s", input);
                }
                if (b == SDL_GAMEPAD_BUTTON_SOUTH) {
                    SDL_SetAtomicInt(&tone, event.gbutton.down);
                } else if (event.gbutton.down && b == SDL_GAMEPAD_BUTTON_NORTH) {
                    gpu = 1;
                    run = 0;
                } else if (event.gbutton.down && b == SDL_GAMEPAD_BUTTON_START) {
                    run = 0;
                }
            }
        }
        draw(SDL_GetWindowSurface(window), frame++, fps, input, lines, 3);
        if (!SDL_UpdateWindowSurface(window)) {
            failed("showing a picture: %s", SDL_GetError());
            break;
        }
        ++frames;
        if (SDL_GetTicks() - second >= 1000) {
            fps = frames;
            frames = 0;
            second = SDL_GetTicks();
            if (frame < 400) {
                say("%d fps", fps);
            }
        }
        if (SDL_GetTicks() - last_press > IDLE_MS || (getenv("KHDAYS_TEST_FRAMES") != NULL &&
                                                      frame >= atoi(getenv("KHDAYS_TEST_FRAMES")))) {
            say("ending: no press");
            run = 0;
        }
    }
    say("closing after %d pictures", frame);
    watch_start(__builtin_frame_address(0));
    step("closing the sound...");
    if (stream != NULL) {
        SDL_DestroyAudioStream(stream);
    }
    step("closing the window...");
    SDL_DestroyWindow(window);
    step("closed");
    if (gpu) {
        test_gpu();
    }
    step("closing SDL...");
    watch_end(); /* it reads SDL's clock */
    SDL_Quit();
    say("the end, %d failure%s", failures, failures == 1 ? "" : "s");
#if defined(__PROSPERO__)
    khdays_ps5_notify(failures == 0 ? "test ended, nothing failed" : "test ended with failures; see log.txt");
#endif
    return failures != 0;
}
