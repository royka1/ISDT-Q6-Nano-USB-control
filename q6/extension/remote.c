// Remote control for Q6nanoB v1.2.0.11 and Q6nano v1.1.0.12 only.
// build.py passes the addresses of either image from targets.py as AT_ (data) and FN_ (code).
// Every setting, start and stop goes through the charger's own routines. This
// file writes no ADC, PWM, calibration or protection value.
#include <stdint.h>
#include <stddef.h>

#define U8(a) (*(volatile uint8_t *)(a))
#define U16(a) (*(volatile uint16_t *)(a))
#define U32(a) (*(volatile uint32_t *)(a))
#define CALL(a) ((unsigned (*)())((a) | 1))

#define ticks U32(AT_ticks)
#define settings AT_settings
#define screen AT_screen       // page, subpage, ..., changed (+4)
#define displayed AT_displayed // page and subpage that are really on the display
#define menu AT_menu
#define panel AT_panel
#define no_lead (U8(panel + 121) == 1) // no cells found on the balance port
#define smart U8(panel + 127)          // BattGo battery
#define found_cells U8(panel + 134)    // counted by the charger, 0 if unknown
#define running U8(panel + 123)
#define wanted U8(panel + 124) // request byte the display task acts on: 1 start, 2 asking, 5 DC on, 6 stop
#define answer U8(panel + 125) // reply to the start question: 1 cancel, 2 confirm
#define task AT_task       // mA, mV, mode +8, chemistry +9, cells +11
#define dc AT_dc         // mV +2, mA +4, switch +16

enum { DC_PAGE = 0x50c, TASK_PAGE = 0x00c, QUESTION = 0x011 };
enum { STATUS, SET, CONFIRM, OFF, METER, PROGRAMS = 0x40 };
enum { NONE, WAITING, DONE, INVALID, BUSY, SCREEN, CHANGED, TIMEOUT };

typedef struct {
    uint8_t mode, chemistry, cells, on;
    uint16_t current, target;
} Plan;
typedef struct {
    uint32_t since, moved;
    Plan plan;
    uint16_t current, target; // where a live DC change is heading
    uint8_t seq, action, result, opening, moving;
} Mailbox;
#define box (*(volatile Mailbox *)AT_mailbox)
_Static_assert(sizeof(Mailbox) <= 64 && sizeof(Plan) == 8, "layout");

static void lock(void) { CALL(FN_lock)(); }
static void unlock(void) { CALL(FN_unlock)(); }

// Per-cell limits in 10 mV: charge, discharge, storage for each chemistry.
// These repeat the PC app's table, so a faulty app cannot exceed them.
static const uint16_t limits[3][6][2] = {
    {{425, 435}, {410, 420}, {400, 410}, {355, 365}, {200, 240}, {0, 0}},
    {{340, 360}, {330, 350}, {320, 340}, {290, 310}, {190, 190}, {110, 120}},
    {{365, 405}, {360, 400}, {350, 390}, {310, 350}, {0, 0}, {0, 0}},
};
static int valid(const Plan *p) {
    unsigned mv = p->target, ma = p->current;
    if (ma % 100 || p->on > 1)
        return 0;
    if (p->mode == 3)
        return !p->chemistry && !p->cells && mv % 100 == 0 && mv >= 2000 && mv <= 30000 && ma >= 200 && ma <= 5000;
    if (p->mode > 2 || p->chemistry > 5 || !p->cells || p->cells > 6 || mv % 10)
        return 0;
    const uint16_t *r = limits[p->mode][p->chemistry];
    return r[0] && mv / 10 >= r[0] && mv / 10 <= r[1] && ma >= 100 && ma <= (p->mode == 1 ? 1000 : 8000);
}

// True when this menu page is finished and on the display.
static int showing(unsigned page, unsigned callback) {
    return U16(screen) == page && !U8(screen + 4) && U16(displayed) == page && U32(AT_menu_open) == menu &&
           U32(AT_menu_state) && U32(menu + 144) == callback;
}
#define dc_open() showing(DC_PAGE, FN_dc_page)
#define task_open() showing(TASK_PAGE, FN_task_page)

// Pages the PC may leave: version, value list, home, error, and the ordinary
// menus. Not start-up, lasting faults (3), self-test, calibration or factory pages.
static int may_leave(void) {
    unsigned page = U8(screen), sub = U8(screen + 1);
    if (page == 5 || page == 12)
        return sub <= 2 || sub == 5;
    return page == 4 || page == 11 || page == 18;
}
static void open_menu(unsigned sub, unsigned row) {
    CALL(FN_close_windows)(); // Close all windows, as the stock error screen does
    CALL(FN_open_menu)(sub, row);
}
static void save(void) { CALL(FN_save)(); }

// Repaint Voltage, Current and Output, as the menu does after a key press.
static void redraw_dc(void) {
    for (unsigned row = 0; row < 3; ++row) {
        CALL(FN_draw_row)(row); // background
        CALL(FN_draw_text)(row); // text
    }
    CALL(FN_refresh)(U32(AT_menu_state), 0x401);
}

// Except for BattGo batteries the menu always shows and uses the first of three
// recent charge currents (0.1 A units). Put the new one first, as its editor does.
static void remember_current(unsigned value) {
    volatile uint16_t *recent = &U16(settings + 56);
    if (recent[0] == value)
        return;
    if (recent[1] != value)
        recent[2] = recent[1];
    recent[1] = recent[0];
    recent[0] = value;
}

static unsigned set_dc(const Plan *p, int opening) {
    if (running && (U8(task + 8) != 3 || !dc_open()))
        return BUSY;
    if (running) { // Output is on. Move to the new values, see follow().
        box.target = p->target;
        box.current = p->current;
        box.moving = 1;
        return DONE;
    }
    if (dc_open()) {
        U16(dc + 2) = p->target;
        U16(dc + 4) = p->current;
        U8(dc + 16) = p->on;
        U16(settings + 30) = p->target;
        U16(settings + 32) = p->current;
        save();
        unsigned refused = CALL(FN_apply_dc)(0, p->on, dc);
        redraw_dc();
        return refused ? INVALID : DONE;
    }
    if (opening)
        return WAITING;
    if (!may_leave())
        return SCREEN;
    open_menu(5, 13);
    return WAITING;
}

static int same(const Plan *p) {
    return U8(task + 8) == p->mode && U8(task + 9) == p->chemistry && U8(task + 11) == p->cells &&
           U32(task) == p->current && U32(task + 4) == p->target;
}
static unsigned set_battery(const Plan *p, int opening) {
    if (running)
        return BUSY;
    if (opening) {
        if (!task_open())
            return WAITING;
        // Building the menu can change values, such as the detected cell count.
        if (!same(p) || (found_cells && found_cells != p->cells))
            return CHANGED;
        if (p->on) { // The same two steps as the menu's own Start row
            CALL(FN_start_task)(0);
            wanted = 1;
        }
        return DONE;
    }
    if (!may_leave())
        return SCREEN;
    lock();
    U8(task + 8) = p->mode;
    U8(task + 9) = p->chemistry;
    U8(task + 11) = p->cells;
    unlock();
    CALL(FN_set_cells)(0, p->chemistry, p->cells);
    CALL(FN_set_current)(0, p->mode, p->current);
    if (p->mode != 1)
        remember_current(p->current / 100);
    CALL(FN_set_target)(0, p->mode, p->target);
    save();
    open_menu(0, 15);
    return WAITING;
}

static unsigned perform(unsigned action, const Plan *p, int opening) {
    if (action == OFF) {
        box.moving = 0;
        if (wanted == 2) { // Only a start question is open, nothing runs yet
            answer = 1;
            return DONE;
        }
        if (dc_open()) {
            U8(dc + 16) = 0;
            CALL(FN_apply_dc)(0, 0, dc);
            redraw_dc();
        }
        wanted = 6;
        return DONE;
    }
    if (!valid(p))
        return INVALID;
    if (action == CONFIRM) {
        if (wanted != 2 || U16(screen) != QUESTION || U16(displayed) != QUESTION)
            return SCREEN;
        if (!same(p))
            return CHANGED;
        answer = 2;
        return DONE;
    }
    if (wanted)
        return BUSY;
    return p->mode == 3 ? set_dc(p, opening) : set_battery(p, opening);
}

// While the output is on, walk to the new values. Each step is 0.1 V and 0.1 A,
// the same as one key press on the charger with the output on. The pace of one
// step per 20 ms (5 V per second) is this patch's own choice. The power task looks
// every 100 ms, so it sees at most 0.5 V at once. A held key gives it 1 V.
static unsigned toward(unsigned now, unsigned goal) {
    return goal > now + 100 ? now + 100 : goal + 100 < now ? now - 100 : goal;
}
static void follow(void) {
    if (!box.moving)
        return;
    if (!running || !U8(dc + 16) || wanted || !dc_open()) {
        box.moving = 0;
        return;
    }
    if (ticks - box.moved < 20)
        return;
    box.moved = ticks;
    U16(dc + 2) = toward(U16(dc + 2), box.target);
    U16(dc + 4) = toward(U16(dc + 4), box.current);
    CALL(FN_apply_dc)(0, 1, dc);
    box.moving = U16(dc + 2) != box.target || U16(dc + 4) != box.current;
    if (!box.moving)
        redraw_dc();
}

// Runs once per pass of the display task, where the charger reads its own keys.
// The charger handles `wanted` a few instructions later in the same pass.
unsigned read_key(uint8_t *count) {
    unsigned key = CALL(FN_read_key)(count);
    Plan p;
    lock();
    unsigned seq = box.seq, action = box.action, result = box.result, opening = box.opening;
    uint32_t since = box.since;
    for (unsigned i = 0; i < sizeof p; ++i)
        ((uint8_t *)&p)[i] = ((volatile uint8_t *)&box.plan)[i];
    unlock();
    if (result == WAITING) {
        // Never act on an old request. Switching off is always allowed.
        if (action != OFF && ticks - since > 2000)
            result = TIMEOUT;
        else
            result = perform(action, &p, opening);
        lock();
        if (box.seq == seq) { // An OFF may have replaced this request
            box.result = result;
            box.opening = result == WAITING;
        }
        unlock();
    }
    follow();
    return key;
}

typedef struct {
    uint8_t from, to, length, capacity;
    uint8_t *data;
} Frame;
_Static_assert(offsetof(Frame, data) == 4, "packet layout");
static void put16(uint8_t *p, unsigned v) {
    p[0] = v;
    p[1] = v >> 8;
}

// Saved program values, read as the stock task menu reads them.
static void programs(uint8_t *p, unsigned chemistry) {
    p[5] = U8(settings + 2);
    p[6] = U8(settings + 3);
    for (unsigned mode = 0; mode < 3; ++mode) {
        put16(p + 7 + mode * 4, CALL(FN_get_target)(0, chemistry, mode));
        put16(p + 9 + mode * 4, CALL(FN_get_current)(0, mode));
    }
    put16(p + 19, U16(settings + 30));
    put16(p + 21, U16(settings + 32));
}

// Called in the USB task, which has a small stack. It only files the request.
int remote_usb(Frame *f) {
    uint8_t *p = f->data;
    if (f->length != 14 || f->capacity < 29 || p[0] != 0xb6 || p[1] != 'Q' || p[2] != '6' || p[3] != 2)
        return 0;
    unsigned action = p[4], seq = p[5];
    if (action >= PROGRAMS && action < PROGRAMS + 7) {
        programs(p, action - PROGRAMS);
        p[0] = 0xb7;
        f->length = 23;
        return 1;
    }
#ifdef AT_meter
    // The Q6nano's stock query for the current (E4) has no direction and stops a playing tone. The Q6nanoB has DE 00.
    // Its stock query for the temperature (22) also switches the charger to a factory mode.
    if (action == METER) {
        lock();
        unsigned input = U32(AT_meter), output = U32(AT_meter + 4), current = U32(AT_meter + 12);
        unsigned celsius = U8(AT_meter + 92);
        unlock();
        p[0] = 0xb7;
        put16(p + 5, input);
        put16(p + 7, output);
        put16(p + 9, current);
        put16(p + 11, current >> 16);
        p[13] = celsius;
        f->length = 14;
        return 1;
    }
#endif
    if (action > OFF)
        return 0;
    lock();
    if (action != STATUS && seq != box.seq && (action == OFF || box.result != WAITING)) {
        for (unsigned i = 0; i < sizeof(Plan); ++i)
            ((volatile uint8_t *)&box.plan)[i] = p[6 + i];
        box.seq = seq;
        box.action = action;
        box.result = WAITING;
        box.opening = 0;
        box.since = ticks;
    }
    unsigned open = dc_open();
    p[0] = 0xb7;
    p[5] = box.seq;
    p[6] = box.result;
    p[7] = U8(screen);
    p[8] = U8(screen + 1);
    p[9] = running;
    p[10] = wanted;
    p[11] = U8(task + 8);
    p[12] = U8(task + 9);
    p[13] = U8(task + 11);
    put16(p + 14, U32(task));
    put16(p + 16, U32(task + 4));
    p[18] = open && U8(dc + 16);
    put16(p + 19, open ? U16(dc + 4) : U16(settings + 32));
    put16(p + 21, open ? U16(dc + 2) : U16(settings + 30));
    p[23] = may_leave() || open;
    p[24] = U8(panel + 120);
    p[25] = no_lead;
    p[26] = smart;
    p[27] = found_cells;
    p[28] = box.moving;
    f->length = 29;
    unlock();
    return 1;
}
