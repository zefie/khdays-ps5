/* memory.c on POSIX: the DS's ARM9 address space in the game's memory window (window.h), each region at
 * the window's start plus its DS address, rounded out to 64 KB; the rest inaccessible, the null range
 * among it. Main RAM and its mirrors are views of one memory file; the heaps are left to the kernel,
 * which gives a page its memory when it is first touched. The map: docs/PLATFORM.md, "Memory". */
#include "enemy_overlays.h"
#include "game_heap.h"
#include "io.h"
#include "runtime.h"
#include "session_log.h"
#include "window.h"
#include "../../host/app/context.h"
#include "../../sound/snd7_native.h"
#include "khdays_data_area.h" /* the window's areas above the DS's ranges (build/port/gen-*) */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(__FreeBSD__) /* the PS5 */
#define MAP_FIXED_NOREPLACE (MAP_FIXED | MAP_EXCL)
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0 /* a private mapping takes no memory before it is touched, whatever is asked */
#endif
#elif !defined(MAP_FIXED_NOREPLACE)
#define MAP_FIXED_NOREPLACE 0x100000
#endif

#ifndef MAP_NOSYNC
#define MAP_NOSYNC 0 /* FreeBSD's: a view's writes are not written out to its file in the background */
#endif

#define MAIN_RAM_SIZE 0x400000u
#define DTCM_BASE 0x027e0000u
#define GRANULE 0x10000u
#define ARM7_WRAM_BASE 0x037f8000u
#define ARM7_WRAM_END 0x03810000u

/* The stacks area: 256 MB, each stack after an inaccessible granule. */
#define STACKS_BASE 0x0c000000u
#define STACKS_SIZE 0x10000000u
#define WINDOW_SIZE ((size_t)KHDAYS_HEAPS_END)

_Static_assert(STACKS_BASE + STACKS_SIZE <= KHDAYS_HEAPS_BASE, "the stacks area runs into the game's heaps");

/* Addresses held inaccessible, taking no memory: at `address` (`fixed`: in place of what is there, else a wish),
 * or anywhere for NULL. MAP_FAILED when refused. The PS5 counts even an untouched PROT_NONE mapping against the
 * process's 448 MB, so there the range is reserved with the console's own call. */
static void *hold(void *address, size_t size, int fixed)
{
#if defined(__PROSPERO__)
    int sceKernelReserveVirtualRange(void **address, size_t size, int flags, size_t alignment);
    void *got = address;
    const int error = sceKernelReserveVirtualRange(&got, size, fixed ? MAP_FIXED : 0, GRANULE);
    if (error != 0) {
        errno = error & 0xffff; /* 0x8002xxxx: the errno in the low half */
        return MAP_FAILED;
    }
    return got;
#else
    return mmap(address, size, PROT_NONE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | (fixed ? MAP_FIXED : address ? MAP_FIXED_NOREPLACE : 0),
                -1, 0);
#endif
}

/* The host address of a DS address (window.h's W). */
static unsigned char *at(unsigned address)
{
    return khdays_window + address;
}

static int fail(const char *what, unsigned address)
{
    fprintf(stderr, "memory map: %s at 0x%08x (host %p) failed (%s)\n", what, address, (void *)at(address),
            strerror(errno));
    khdays_log("memory map: %s at 0x%08x (host %p) failed (%s)", what, address, (void *)at(address),
               strerror(errno));
    return 0;
}

static int plain(const char *what, unsigned address, unsigned size)
{
    const unsigned base = address & ~(GRANULE - 1);
    const unsigned end = (address + size + GRANULE - 1) & ~(GRANULE - 1);
    if (mmap(at(base), end - base, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) !=
        at(base)) {
        return fail(what, base);
    }
    return 1;
}

static int view(int file, const char *what, unsigned address, unsigned offset, unsigned size)
{
    if (mmap(at(address), size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED | MAP_NOSYNC, file, (off_t)offset) !=
        at(address)) {
        return fail(what, address);
    }
    return 1;
}

/* Holds the DS's own addresses outside the window, inaccessible, so that an access there stops the
 * game (io_guard.c) instead of reaching whatever the process has there. Best effort. */
static void keep_free(unsigned start, unsigned end)
{
    for (unsigned a = start; a < end; a += GRANULE) {
        void *got = hold((void *)(size_t)a, GRANULE, 0);
        if (got != MAP_FAILED && got != (void *)(size_t)a) {
            munmap(got, GRANULE); /* taken already, and placed elsewhere */
        }
    }
}

/* The registers' own memory (io_regs.c, IO16/IO32, the C's plain registers), in the window at
 * KHDAYS_IO_VIEW. Their DS addresses stay inaccessible (io_guard.c). */
u8 *khdays_io_host;
u8 *khdays_io2_host;

/* The GBA slot, empty: it reads FFFFh, as on the DSi (GBATEK). ROM and SRAM get one read-only granule
 * each. */
static int empty_gba_slot(void)
{
    static const unsigned slots[2] = {0x08000000u, 0x0a000000u};
    for (int i = 0; i < 2; ++i) {
        if (!plain("GBA slot", slots[i], GRANULE)) {
            return 0;
        }
        memset(at(slots[i]), 0xff, GRANULE);
        mprotect(at(slots[i]), GRANULE, PROT_READ);
    }
    return 1;
}

/* The contexts' stacks (host/app/context.h), from the stacks area; a stack given back is used again
 * for one of its size. */
static unsigned stacks_next = STACKS_BASE;
static struct {
    unsigned address;
    size_t size;
} *returned;
static size_t returned_count, returned_room;

static void *window_stack(size_t size)
{
    const unsigned rounded = (unsigned)((size + GRANULE - 1) & ~(size_t)(GRANULE - 1));
    unsigned address;
    for (size_t i = 0; i < returned_count; ++i) {
        if (returned[i].size == rounded) {
            address = returned[i].address;
            returned[i] = returned[--returned_count];
            return at(address);
        }
    }
    if ((size_t)stacks_next + GRANULE + rounded > (size_t)STACKS_BASE + STACKS_SIZE) {
        fprintf(stderr, "memory map: the window's stacks area (0x%x bytes from 0x%08x) is full\n", STACKS_SIZE,
                STACKS_BASE);
        return NULL;
    }
    address = stacks_next + GRANULE; /* the granule under it stays inaccessible */
    if (!plain("a context's stack", address, rounded)) {
        return NULL;
    }
    stacks_next = address + rounded;
    return at(address);
}

static void window_stack_release(void *stack, size_t size)
{
    if (returned_count == returned_room) {
        const size_t room = returned_room ? returned_room * 2 : 16;
        void *grown = realloc(returned, room * sizeof(*returned));
        if (grown == NULL) {
            return; /* kept, never used again */
        }
        returned = grown;
        returned_room = room;
    }
    returned[returned_count].address = (unsigned)((unsigned char *)stack - khdays_window);
    returned[returned_count].size = (size + GRANULE - 1) & ~(size_t)(GRANULE - 1);
    ++returned_count;
}

/* The game's heaps, 1.5 GB of addresses. Linux gives a page its memory on first touch, so there they are
 * mapped at once. The PS5 takes private memory from a small pool of the process's: there (and with
 * KHDAYS_HEAPS_ON_DEMAND=1, to test it) they are held inaccessible and the fault handlers give a granule its
 * memory when it is first touched, as memory.c does on Windows. The kernel does not do so for a buffer it
 * is given: a file is not to be read straight into the heaps. */
#define HEAPS_GRANULES ((KHDAYS_HEAPS_END - KHDAYS_HEAPS_BASE) / GRANULE)
enum { UNTOUCHED, BEING_GIVEN, GIVEN };
static unsigned char heaps_state[HEAPS_GRANULES]; /* atomic */
static unsigned heaps_given;                      /* atomic: granules */
static int heaps_on_demand;

unsigned long long khdays_heaps_committed(void)
{
    /* mapped at once, the kernel does not say per range without a walk of /proc: the report shows 0 */
    return (unsigned long long)__atomic_load_n(&heaps_given, __ATOMIC_RELAXED) * GRANULE;
}

int khdays_heaps_touched(KhdaysRef reference, unsigned *rest)
{
    const unsigned offset = reference - KHDAYS_HEAPS_BASE;
    if (heaps_on_demand) {
        *rest = GRANULE - offset % GRANULE;
        return __atomic_load_n(&heaps_state[offset / GRANULE], __ATOMIC_ACQUIRE) == GIVEN;
    }
    /* a page the game never touched reads as zeros and is given no memory by being read: every page
     * can be read, one page at a time */
    *rest = 4096u - offset % 4096u;
    return 1;
}

/* In a signal handler: system calls and atomics alone. */
int khdays_heaps_commit(const void *address)
{
    const unsigned char *host = (const unsigned char *)address;
    unsigned char state = UNTOUCHED;
    unsigned n;
    if (!heaps_on_demand || khdays_window == NULL || host < at(KHDAYS_HEAPS_BASE) || host >= at(KHDAYS_HEAPS_END)) {
        return 0;
    }
    n = (unsigned)(host - at(KHDAYS_HEAPS_BASE)) / GRANULE;
    if (!__atomic_compare_exchange_n(&heaps_state[n], &state, BEING_GIVEN, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        /* another thread's: once it is there the access is taken again */
        while (__atomic_load_n(&heaps_state[n], __ATOMIC_ACQUIRE) == BEING_GIVEN) {
            usleep(10);
        }
        return 1;
    }
    /* mapped, not mprotected: the PS5's held range has no memory to open */
    if (mmap(at(KHDAYS_HEAPS_BASE + n * GRANULE), GRANULE, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
        static const char text[] = "memory: the system refused the game's heaps more memory\n";
        (void)!write(fileno(stderr), text, sizeof(text) - 1);
        __atomic_store_n(&heaps_state[n], UNTOUCHED, __ATOMIC_RELEASE);
        return 0; /* goes on as a crash, with its report */
    }
    __atomic_fetch_add(&heaps_given, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&heaps_state[n], GIVEN, __ATOMIC_RELEASE);
    return 1;
}

static int reserve_heaps(void)
{
#if defined(__FreeBSD__)
    heaps_on_demand = 1;
#else
    const char *asked = getenv("KHDAYS_HEAPS_ON_DEMAND");
    heaps_on_demand = asked != NULL && strcmp(asked, "1") == 0;
#endif
    memset(heaps_state, UNTOUCHED, sizeof(heaps_state));
    heaps_given = 0;
    if ((heaps_on_demand ? hold(at(KHDAYS_HEAPS_BASE), KHDAYS_HEAPS_END - KHDAYS_HEAPS_BASE, 1)
                         : mmap(at(KHDAYS_HEAPS_BASE), KHDAYS_HEAPS_END - KHDAYS_HEAPS_BASE, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0)) !=
        at(KHDAYS_HEAPS_BASE)) {
        return fail("the game's heaps", KHDAYS_HEAPS_BASE);
    }
    return 1;
}

void khdays_heaps_reset(void)
{
    /* given back: the next touch reads zeros, as a decommitted range recommitted does on Windows. Mapped
     * anew: madvise's MADV_DONTNEED empties a page on Linux alone, on FreeBSD (the PS5) it keeps it. */
    if (!reserve_heaps()) {
        abort(); /* the range is gone: nothing can run on */
    }
}

/* The window: the DS's own addresses held first, then the window reserved inaccessible as one range. */
static int reserve_window(void)
{
    void *window;
    keep_free(0x01ff0000, 0x0b010000);
    window = hold(NULL, WINDOW_SIZE, 0);
    if (window == MAP_FAILED) {
        fprintf(stderr, "memory map: no room for the game's memory (0x%zx bytes, %s)\n", WINDOW_SIZE,
                strerror(errno));
        return 0;
    }
    khdays_window = (unsigned char *)window;
    khdays_snd7_native_set_ds_base((uintptr_t)khdays_window);
    khdays_context_stack_source(window_stack, window_stack_release);
    return 1;
}

/* Main RAM's memory, shared by its views: a memory file. */
static int main_ram_file(void)
{
#if defined(__FreeBSD__)
#if defined(KHDAYS_PS5_TITLE)
    int ps5_memfd_create(const char *name, unsigned flags); /* the title's platform library */
    int file = ps5_memfd_create("khdays-main-ram", 0);
#else
    int file = shm_open(SHM_ANON, O_RDWR, 0600);
#endif
    if (file < 0) {
        /* refused: a file of the port's own folder, without a name once open */
        fprintf(stderr, "memory map: no anonymous memory file (%s), main RAM from a file\n", strerror(errno));
        file = open("main-ram.tmp", O_RDWR | O_CREAT | O_TRUNC, 0600);
        if (file >= 0) {
            unlink("main-ram.tmp");
        }
    }
#elif defined(SYS_memfd_create)
    const int file = (int)syscall(SYS_memfd_create, "khdays-main-ram", 0);
#else
    const int file = -1;
#endif
    if (file < 0) {
        fprintf(stderr, "memory map: no memory file for main RAM (%s)\n", strerror(errno));
        return -1;
    }
    if (ftruncate(file, MAIN_RAM_SIZE) != 0) {
        fprintf(stderr, "memory map: main RAM's memory file cannot be sized (%s)\n", strerror(errno));
        close(file);
        return -1;
    }
    return file;
}

int khdays_memory_map(void)
{
    int ram;
    if (!reserve_window()) {
        return 0;
    }
    ram = main_ram_file();
    if (ram < 0) {
        return 0;
    }
    /* Main RAM and its mirrors; the second leaves the DTCM's granule out. The two upper mirrors hold the
     * headers' heaps instead, unless the heaps are made as on the DS. */
    if (!view(ram, "main RAM", 0x02000000, 0, MAIN_RAM_SIZE) ||
        !view(ram, "main RAM mirror", 0x02400000, 0, DTCM_BASE - 0x02400000) ||
        !view(ram, "main RAM mirror (shared area)", DTCM_BASE + GRANULE, DTCM_BASE + GRANULE - 0x02400000,
              0x02800000 - (DTCM_BASE + GRANULE))) {
        return 0;
    }
    if (khdays_game_heap_ds_memory()) {
        if (!view(ram, "main RAM mirror", 0x02800000, 0, MAIN_RAM_SIZE) ||
            !view(ram, "main RAM mirror", 0x02c00000, 0, MAIN_RAM_SIZE)) {
            return 0;
        }
    } else if (!plain("the headers' heaps", KHDAYS_HEADERS_BASE, 0x03000000u - KHDAYS_HEADERS_BASE)) {
        return 0;
    }
    /* The I/O registers' and the IPC/card ports' DS ranges stay inaccessible: the port reaches them. */
    if (!(plain("ITCM", 0x01ff8000, 0x8000) && plain("DTCM", DTCM_BASE, 0x4000) &&
          plain("shared WRAM", 0x03000000, 0x8000) &&
          plain("ARM7 WRAM", ARM7_WRAM_BASE, ARM7_WRAM_END - ARM7_WRAM_BASE) && plain("palettes", 0x05000000, 0x800) &&
          plain("VRAM", 0x06000000, 0x008a4000) && plain("OAM", 0x07000000, 0x800) && empty_gba_slot())) {
        return 0;
    }
    /* The rewritten game's areas above the DS's ranges (port/tools/references/build.py): the register
     * model's memory and the data area. */
    if (!(plain("the register model's memory", KHDAYS_IO_VIEW, KHDAYS_IO_SIZE + KHDAYS_IO2_SIZE) &&
          (KHDAYS_DATA_AREA_END == KHDAYS_DATA_AREA ||
           plain("the data area", KHDAYS_DATA_AREA, KHDAYS_DATA_AREA_END - KHDAYS_DATA_AREA)))) {
        return 0;
    }
    /* the enemies' overlays, each at its own place, and ov107's slot tables for every class (enemy_overlays.h) */
    if (!plain("the enemies' overlays", KHDAYS_ENEMY_OVERLAYS,
               (KHDAYS_ENEMY_OVERLAY_LAST - KHDAYS_ENEMY_OVERLAY_FIRST + 1) * KHDAYS_ENEMY_OVERLAY_SPAN) ||
        !plain("the enemies' slots", KHDAYS_ENEMY_HANDLERS, KHDAYS_ENEMY_SLOTS_END - KHDAYS_ENEMY_HANDLERS)) {
        return 0;
    }
    if (!reserve_heaps()) {
        return 0;
    }
    khdays_io_host = at(KHDAYS_IO_VIEW);
    khdays_io2_host = at(KHDAYS_IO2_VIEW);
    return 1;
}
