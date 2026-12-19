enum {
    VoiceHome = 0x20, VoiceDialog = 0x39, VoiceAlert = 0x70,
    VoiceBack = 0x90,
    VoiceMicPtt = 0x340, VoiceStep = 0x312, VoicePowerKey = 0x300, VoiceMoxKey = 0x302,
    VoiceMode = 0x2d, VoiceMarker = 15, VoicePlayingBit = 0x80, VoiceTxBit = 0x80,
    VoiceFrequency = 117, VoiceFrequencySize = 16,
    ButtonPageTag = 0xb7, ButtonPageMarker = 0x98, ButtonPageIndex = 0x99,
    VoiceFooterTop = 420, VoiceFooterWidth = 800, VoiceFooterHeight = 60,
    ButtonPitch = 133, ButtonCount = 6, ButtonLabelOnly = 441,
    ButtonLabelTop = 429, ButtonValueTop = 453, ButtonWhite = 0xffff, ButtonOrangeMask = 0xfc00,
    VoiceTouchPage = 0x1fc0, VoiceTouchFirstSlot, VoiceTouchLastSlot = VoiceTouchFirstSlot + 4,
    VoiceTicksPerSecond = 6000000, VoiceHoldTime = MeterHoldCycles,
    VoiceStartTimeout = 2 * VoiceTicksPerSecond, VoiceRxTimeout = 5 * VoiceTicksPerSecond,
    VoiceKeyHold = VoiceTicksPerSecond / 12, VoiceSettingsTag = 0x57, VoiceMaxDelay = 60,
    VoiceMaxRepeats = 99, VoiceInfinite = VoiceMaxRepeats + 1,
    VoiceTransmitTag = 0x56,
    VoiceDelayStatus = 142, VoiceCountStatus = 143,
    SettingsFirstTab = 0x1120, VoiceSettingsTab = 0x1125, SettingsBack = 0x112d,
    SettingsNoTouch = 0x1ff, SettingsFocus = 0x9b, SettingsCategory = 0x9c,
    SettingsCategoryFocus = 0, SettingsItemFocus = 2,
    MenuPanel = 0x4a69, MenuField = 0x0821,
};

enum { VoiceIdle, VoiceStarting, VoicePlaying, VoiceReturning, VoiceWaiting, VoiceChecking };

static const Pixel *const footer_gradient = (const void *)0x2016e28c;
static unsigned voice_page;
static unsigned voice_page_pending;
static uint32_t voice_page_touched;
static unsigned voice_contact;
static uint32_t voice_contact_started;
static unsigned voice_contact_stop;
static unsigned voice_consumed_touch;
static unsigned voice_repeat;
static unsigned voice_repeats_left;
static volatile unsigned voice_phase;
static unsigned voice_slot;
static unsigned voice_completed;
static unsigned voice_transmitted;
static unsigned voice_dirty;
static unsigned voice_painted;
static uint32_t voice_phase_started;
static uint8_t voice_frequency[VoiceFrequencySize];
static unsigned voice_key_down;
static uint32_t voice_key_pressed;
static unsigned voice_consumed_keys;
static unsigned voice_delay = 10;
static unsigned voice_count;
static unsigned voice_settings_pending;
static unsigned voice_settings_destination;
static unsigned voice_delay_draft;
static unsigned voice_count_draft;

extern void stock_voice_touch_event(unsigned pressed, unsigned key, int x);
extern void stock_voice_physical_key(unsigned key, unsigned state);
extern void stock_voice_footer(const volatile uint8_t *frame, const volatile uint8_t *old, unsigned refresh);

static int voice_mode_for(const volatile uint8_t *frame)
{
    unsigned mode = frame[VoiceMode];
    return mode <= 1 || (mode >= 4 && mode <= 7);
}

static int voice_mode(void)
{
    return voice_mode_for(status);
}

unsigned voice_page_suffix(void)
{
    /* SQ9PD writes the slash and page total together as a little-endian halfword. */
    return '/' | ((voice_mode() ? '4' : '3') << 8);
}

static void voice_key_event(unsigned code, unsigned pressed)
{
    const uint8_t frame[] = {0xe0, pressed, code >> 8, code & 255, 0};
    stock_panel_send(frame, sizeof(frame));
}

static void voice_release_key(void)
{
    if (voice_key_down) {
        unsigned key = voice_key_down;
        voice_key_down = 0;
        voice_key_event(key, 0);
    }
}

static void voice_send_key(unsigned code)
{
    voice_release_key();
    voice_key_down = code;
    voice_key_pressed = meter_clock();
    voice_key_event(code, 1);
}

static int voice_tx(void)
{
    return (status[7] & VoiceTxBit) != 0;
}

static int voice_busy(void)
{
    return (status[VoiceMarker] & 0xc0) != 0;
}

static void voice_set_phase(unsigned phase, uint32_t now)
{
    voice_phase_started = now;
    voice_phase = phase;
    voice_dirty = 1;
}

static void voice_stop(void)
{
    unsigned phase = voice_phase;
    voice_repeat = 0;
    voice_contact = 0;
    voice_set_phase(VoiceIdle, 0);
    if (phase == VoiceStarting || phase == VoicePlaying)
        voice_send_key(VoiceBack);
}

static int voice_same_frequency(void)
{
    for (unsigned i = 0; i < VoiceFrequencySize; ++i) {
        if (status[VoiceFrequency + i] != voice_frequency[i])
            return 0;
    }
    return 1;
}

#include "voice_guard.inc"

static void voice_start(unsigned slot, uint32_t now)
{
    int replay = voice_phase == VoiceWaiting;
    voice_set_phase(VoiceChecking, now);
    if (!voice_file_valid(slot)) {
        voice_warn(slot, 1);
        voice_stop();
        return;
    }
    if (voice_phase != VoiceChecking || voice_tx() || voice_busy() ||
        status[0] != VoiceHome || !voice_mode() || (replay && !voice_same_frequency())) {
        voice_stop();
        return;
    }
    voice_warning = 0;
    voice_drained = 0;
    voice_failed = 0;
    now = meter_clock();
    voice_slot = slot;
    voice_completed = 0;
    voice_transmitted = 0;
    for (unsigned i = 0; i < VoiceFrequencySize; ++i)
        voice_frequency[i] = status[VoiceFrequency + i];
    voice_launch_at = voice_us();
    voice_launch_pending = 1;
    voice_set_phase(VoiceStarting, now);
    const uint8_t frame[] = {0xe2, VoiceTransmitTag, slot + 1, 0x59, 0x52, 0xa5};
    stock_panel_send(frame, sizeof(frame));
}

static void voice_update(uint32_t now)
{
    if (voice_phase == VoiceIdle)
        return;

    if (status[0] == VoiceAlert || status[0] == VoiceDialog) {
        voice_repeat = 0;
        voice_set_phase(VoiceIdle, now);
        return;
    }

    if (status[0] != VoiceHome) {
        if (voice_phase == VoiceWaiting)
            voice_phase_started = now;
        return;
    }

    if (voice_repeat && (!voice_mode() || !voice_same_frequency())) {
        voice_repeat = 0;
        voice_dirty = 1;
    }
    if ((voice_phase == VoiceStarting || voice_phase == VoicePlaying) &&
        voice_tx() && (status[VoiceMarker] & VoicePlayingBit))
        voice_transmitted = 1;

    switch (voice_phase) {
    case VoiceStarting:
        if (status[VoiceMarker] & VoicePlayingBit)
            voice_set_phase(VoicePlaying, now);
        else if (now - voice_phase_started >= VoiceStartTimeout)
            voice_stop();
        break;
    case VoicePlaying:
        if (!(status[VoiceMarker] & VoicePlayingBit)) {
            voice_repeat = voice_repeat && voice_completed && voice_transmitted && voice_repeats_left;
            if (!voice_repeat)
                voice_set_phase(VoiceIdle, now);
            else
                voice_set_phase(voice_tx() ? VoiceReturning : VoiceWaiting, now);
        }
        break;
    case VoiceReturning:
        if (!voice_repeat || voice_busy() || now - voice_phase_started >= VoiceRxTimeout)
            voice_stop();
        else if (!voice_tx())
            voice_set_phase(VoiceWaiting, now);
        break;
    case VoiceWaiting:
        if (!voice_repeat || voice_tx() || voice_busy())
            voice_stop();
        else if (now - voice_phase_started >= voice_delay * VoiceTicksPerSecond) {
            if (voice_repeats_left != VoiceInfinite)
                --voice_repeats_left;
            voice_start(voice_slot, now);
        }
        break;
    }
}

void voice_keyer_playback_end(unsigned operation, unsigned reason)
{
    /* A manual stop takes a separate path in the stock playback code. */
    if (voice_phase == VoicePlaying || voice_phase == VoiceStarting) {
        voice_completed = !voice_failed && voice_drained;
        if (!voice_completed) {
            voice_repeat = 0;
            voice_warn(voice_slot, 2);
        }
    }
    ((void (*)(unsigned, unsigned))0x201248a4)(operation, reason);
}

static void voice_draw_footer(Pixel *canvas)
{
    typedef void (*DrawGradient)(Pixel *, unsigned, unsigned);
    typedef void (*DrawBitmap)(Pixel *, unsigned, unsigned, const void *);
    typedef void (*DrawRectangle)(Pixel *, Pixel, unsigned, unsigned, unsigned, unsigned);
    typedef void (*DrawButtonText)(Pixel *, const char *, unsigned, unsigned, unsigned);
    const DrawButtonText draw_text = (DrawButtonText)0x2036e05c;

    /* Reuse the PAGE renderer's palette, edge bitmap, separators and text routine. */
    ((DrawGradient)0x2036df78)(canvas, 3, VoiceFooterWidth - 6);
    ((DrawBitmap)0x201358d0)(canvas, VoiceFooterTop, 0, (const void *)0x2016e27c);
    for (unsigned i = 1; i < ButtonCount; ++i)
        ((DrawRectangle)0x20135658)(canvas, 0, VoiceFooterTop + 4, i * ButtonPitch, 1, 52);

    static const char *const labels[] = {"PAGE", "MSG 1", "MSG 2", "MSG 3", "MSG 4", "MSG 5"};
    for (unsigned i = 0; i < ButtonCount; ++i) {
        int selected = i && voice_slot == i - 1 && voice_phase != VoiceIdle;
        const char *value = !i ? "4/4" : 0;
        if (selected)
            value = voice_phase == VoiceWaiting ? "RX" : voice_repeat ? "LOOP" : "PLAY";
        else if (voice_warning && i == voice_bad_slot + 1)
            value = voice_warning == 1 ? "NO MSG" : "STOP";
        unsigned x = i * ButtonPitch;
        draw_text(canvas, labels[i], x, value ? ButtonLabelTop : ButtonLabelOnly, ButtonWhite);
        if (value)
            draw_text(canvas, value, x, ButtonValueTop, ButtonOrangeMask);
    }
}

static void voice_update_settings(void)
{
    unsigned delay = status[VoiceDelayStatus];
    unsigned count = status[VoiceCountStatus];
    if ((delay & 0xc0) != 0x40 || !(count & 0x80))
        return;
    delay &= 0x3f;
    count &= 0x7f;
    if (delay < 1 || delay > VoiceMaxDelay || count > VoiceMaxRepeats)
        return;
    if (voice_settings_pending && voice_settings_pending != ((count << 8) | delay))
        return;
    voice_settings_pending = 0;
    voice_delay = delay;
    voice_count = count;
}

static int voice_accept_page(const volatile uint8_t *frame, uint32_t now)
{
    int home = frame[0] == VoiceHome;
    int has_pages = home && voice_mode_for(frame) && frame[ButtonPageMarker] == ButtonPageTag;
    if (voice_page_pending) {
        if (!has_pages || now - voice_page_touched > 2 * VoiceTicksPerSecond)
            voice_page_pending = 0;
        else if (frame[ButtonPageIndex] == 0) {
            voice_page_pending = 0;
            voice_page = 1;
            voice_dirty = 1;
        }
    }
    if (home && !has_pages)
        voice_page = 0;
    return has_pages && voice_page;
}

static void voice_paint_footer(int visible)
{
    if (!visible && !voice_painted)
        return;

    unsigned layer = *(volatile unsigned *)0x208085b8;
    Pixel *canvas = ((GetLayer)0x201326fc)(layer);
    if (!canvas)
        return;
    Surface surface = {canvas, 0, VoiceFooterWidth, 480, ((LayerIsMapped)0x2036e2b0)(canvas)};
    int drawn = row_at(&surface, VoiceFooterTop + 4)[4] == footer_gradient[4];
    if (!visible) {
        /* The foreground layer keys black to transparency. */
        if (voice_painted && drawn)
            paint_rect(&surface, 0, VoiceFooterTop, VoiceFooterWidth, VoiceFooterHeight, 0);
        voice_painted = 0;
        voice_dirty = 1;
        return;
    }
    if (!voice_dirty && drawn)
        return;

    voice_draw_footer(canvas);
    voice_painted = 1;
    voice_dirty = 0;
}

void voice_footer_frame(const volatile uint8_t *frame, const volatile uint8_t *old, unsigned refresh)
{
    /* Paint PAGE 4 in the same task that would otherwise paint the 3-to-1 wrap. */
    int visible = voice_accept_page(frame, meter_clock());
    voice_paint_footer(visible);
    if (!visible)
        stock_voice_footer(frame, old, refresh);
}

/* Consume a hold before sending a request. The matching up event must
   neither stop a just-started loop nor start another one after a PTT stop. */
static void voice_activate(unsigned key, uint32_t now, unsigned loop)
{
    unsigned slot = key - VoiceTouchFirstSlot;
    if (voice_contact_stop) {
        if (voice_phase != VoiceIdle && slot == voice_slot)
            voice_stop();
        return;
    }
    if (voice_phase == VoiceIdle && !voice_tx() && !voice_busy()) {
        voice_repeat = loop;
        voice_repeats_left = voice_count ? voice_count : VoiceInfinite;
        voice_start(slot, now);
    }
}

static void voice_keyer_tick(void)
{
    uint32_t now = meter_clock();
    if (voice_launch_pending && voice_us() - voice_launch_at >= 2000000)
        voice_launch_pending = 0;
    if (voice_warning && voice_us() - voice_warning_at >= 2000000) {
        voice_warning = 0;
        voice_dirty = 1;
    }
    if (voice_key_down && now - voice_key_pressed >= VoiceKeyHold)
        voice_release_key();
    if (status[0] == VoiceHome)
        voice_update_settings();
    else
        voice_contact = 0;
    int visible = voice_accept_page(status, now);
    voice_update(now);
    if (!visible) {
        voice_contact = 0;
    } else if (voice_contact >= VoiceTouchFirstSlot && voice_contact <= VoiceTouchLastSlot) {
        if (!voice_contact_stop && (voice_tx() || voice_busy())) {
            voice_contact = 0;
        } else if (now - voice_contact_started >= VoiceHoldTime) {
            unsigned key = voice_contact;
            voice_contact = 0;
            voice_consumed_touch = key;
            voice_activate(key, now, 1);
        }
    }
    voice_paint_footer(visible);
}

static unsigned voice_keyer_touch(unsigned x, unsigned y, unsigned stock_key)
{
    if (y < VoiceFooterTop || x >= VoiceFooterWidth || !voice_mode())
        return stock_key;
    unsigned button = x / ButtonPitch;
    if (button >= ButtonCount)
        button = ButtonCount - 1;
    if (voice_page)
        return VoiceTouchPage + button;
    if (!button && status[ButtonPageMarker] == ButtonPageTag && status[ButtonPageIndex] == 2) {
        voice_page_pending = 1;
        voice_page_touched = meter_clock();
    }
    return stock_key;
}

void voice_keyer_touch_event(unsigned pressed, unsigned key, int x)
{
    if (key < VoiceTouchPage || key > VoiceTouchLastSlot) {
        stock_voice_touch_event(pressed, key, x);
        return;
    }
    uint32_t now = meter_clock();
    if (voice_consumed_touch == key) {
        if (!pressed)
            voice_consumed_touch = 0;
        return;
    }
    if (pressed) {
        if (pressed != 1 || voice_contact == key)
            return;
        voice_contact = 0;
        if (!voice_page || !voice_mode() || status[0] != VoiceHome)
            return;
        voice_contact_stop = voice_phase != VoiceIdle;
        if (key != VoiceTouchPage && !voice_contact_stop && (voice_tx() || voice_busy()))
            return;
        voice_contact_started = now;
        voice_contact = key;
        return;
    }
    if (voice_contact != key)
        return;
    voice_contact = 0;
    if (!voice_page || !voice_mode() || status[0] != VoiceHome)
        return;
    if (key == VoiceTouchPage) {
        voice_page = 0;
        voice_paint_footer(0);
        stock_voice_footer(status, status, 1);
        return;
    }
    voice_activate(key, now, now - voice_contact_started >= VoiceHoldTime);
}

void voice_keyer_physical_key(unsigned key, unsigned state)
{
    unsigned mask = key == VoiceMicPtt ? 1 : key == VoiceStep ? 2 : 0;
    if (mask && state == 1) {
        voice_contact = 0;
        if (voice_phase != VoiceIdle) {
            voice_consumed_keys |= mask;
            voice_stop();
            return;
        }
    }
    if (voice_consumed_keys & mask) {
        if (state == 0) {
            voice_consumed_keys &= ~mask;
            voice_release_key();
        }
        return;
    }
    if (state == 1 && (key == VoiceMoxKey || key == VoicePowerKey))
        voice_repeat = 0;
    stock_voice_physical_key(key, state);
}

static int voice_settings_category(const volatile uint8_t *frame)
{
    return frame[0] == 0x40 && frame[0x98] == 0 &&
           frame[0x9d] == 'O' && frame[0x9e] == 'P' && frame[0x9f] == 'E';
}

static int voice_settings_at_destination(const volatile uint8_t *frame, unsigned key)
{
    unsigned focus = frame[SettingsFocus] & 0x0f;
    if (key == SettingsBack)
        return focus == SettingsCategoryFocus;
    return focus == SettingsItemFocus && (frame[SettingsCategory] >> 4) == key - SettingsFirstTab;
}

static int voice_settings_apply_navigation(const volatile uint8_t *frame, const volatile uint8_t *old)
{
    if (!voice_settings_category(frame) || !voice_settings_category(old)) {
        voice_delay_editing = 0;
        voice_settings_destination = 0;
        return 0;
    }
    if (!voice_settings_destination || !voice_settings_at_destination(frame, voice_settings_destination))
        return 0;
    voice_settings_destination = 0;
    voice_delay_editing = 0;
    /* The stock pane was covered. Repaint it from the destination frame. */
    return 1;
}

static unsigned voice_number(char *text, unsigned value)
{
    unsigned i = 0;
    if (value >= 10)
        text[i++] = '0' + value / 10;
    text[i++] = '0' + value % 10;
    text[i] = 0;
    return i;
}

static void voice_menu_text(Pixel *canvas, const char *value, unsigned x, unsigned y, int centered, int highlighted)
{
    typedef void (*MenuText)(Pixel *, const char *, unsigned, unsigned, unsigned, const void *);
    MenuText draw = (MenuText)(centered ? 0x20135ff0 : 0x20135ec0);
    draw(canvas, value, y, x, 15, (const void *)(highlighted ? 0x20800e34 : 0x20800b1c));
}

static void voice_setting_row(const Surface *surface, unsigned y, const char *label, const char *value)
{
    Pixel *canvas = surface->framebuffer;
    voice_menu_text(canvas, label, 302, y, 0, 0);
    paint_rect(surface, 292, y + 36, 390, 53, MenuField);
    voice_menu_text(canvas, "-", 324, y + 49, 1, 1);
    voice_menu_text(canvas, "+", 645, y + 49, 1, 1);
    voice_menu_text(canvas, value, 487, y + 49, 1, 1);
}

static void voice_settings_sidebar(const volatile uint8_t *frame)
{
    typedef void (*Sidebar)(const uint8_t *, const uint8_t *, unsigned);
    enum { VoiceCategory = 5, CategoryNames = 0xb1, CategoryWidth = 13 };
    uint8_t sidebar[0x119];
    for (unsigned i = 0; i < sizeof(sidebar); ++i)
        sidebar[i] = frame[i];
    unsigned name_index = CategoryNames + VoiceCategory * CategoryWidth;
    const char name[CategoryWidth + 1] = "VOICE KEYER  ";
    for (unsigned i = 0; i < CategoryWidth; ++i)
        sidebar[name_index + i] = name[i];
    if (voice_delay_editing) {
        sidebar[SettingsFocus] &= 0xf0;
        sidebar[SettingsCategory] = (VoiceCategory << 4) | (sidebar[SettingsCategory] & 0x0f);
    }
    ((Sidebar)0x20128d00)(sidebar, sidebar, 1);
}

static void voice_settings_draw(const volatile uint8_t *frame)
{
    if (!voice_settings_category(frame)) {
        voice_delay_editing = 0;
        return;
    }
    unsigned layer = *(volatile unsigned *)0x208085bc;
    Pixel *canvas = ((GetLayer)0x201326fc)(layer);
    if (!canvas)
        return;
    voice_settings_sidebar(frame);
    if (!voice_delay_editing)
        return;
    Surface surface = {canvas, 0, 800, 480, ((LayerIsMapped)0x2036e2b0)(canvas)};
    paint_rect(&surface, 280, 28, 520, 387, MenuPanel);
    char delay[7], count[3];
    unsigned length = voice_number(delay, voice_delay_draft);
    for (unsigned i = 0; i < sizeof(" SEC"); ++i)
        delay[length + i] = " SEC"[i];
    voice_number(count, voice_count_draft);
    voice_setting_row(&surface, 44, "VOICE REPEAT DELAY", delay);
    voice_setting_row(&surface, 158, "REPEAT COUNT", voice_count_draft ? count : "INFINITE");
    voice_menu_text(canvas, "REPLAYS AFTER THE FIRST PLAY", 302, 262, 0, 0);
    paint_rect(&surface, 292, 351, 188, 50, MenuField);
    paint_rect(&surface, 495, 351, 188, 50, MenuField);
    voice_menu_text(canvas, "REVERT", 386, 362, 1, 0);
    int changed = voice_delay_draft != voice_delay || voice_count_draft != voice_count;
    voice_menu_text(canvas, changed ? "SAVE" : "SAVED", 589, 362, 1, changed);
}

static unsigned voice_settings_touch(unsigned x, unsigned y, TouchCode stock_touch)
{
    unsigned stock_key = SettingsNoTouch;
    if (!voice_delay_editing || x < PanelX || y >= VoiceFooterTop)
        stock_key = stock_touch(x, y);
    if (stock_key == VoiceSettingsTab) {
        /* E6 requests the radio's regular key beep at its configured level. */
        const uint8_t beep[] = {0xe6, 0, 0, 0};
        ((SendFrame)0x20115494)(beep, sizeof(beep));
        voice_delay_draft = voice_delay;
        voice_count_draft = voice_count;
        voice_settings_destination = 0;
        voice_delay_editing = 1;
        voice_settings_draw(status);
        return SettingsNoTouch;
    }
    if (!voice_delay_editing)
        return stock_key;
    if (stock_key >= SettingsFirstTab && stock_key < VoiceSettingsTab) {
        voice_settings_destination = stock_key;
        /* Reselecting the native pane underneath the overlay sends no new frame. */
        if (voice_settings_at_destination(status, stock_key))
            meter_settings_draw(status, status, 1);
        return stock_key;
    }
    if (stock_key == SettingsBack) {
        voice_settings_destination = stock_key;
        return stock_key;
    }
    if (x < PanelX || y >= VoiceFooterTop)
        return SettingsNoTouch;
    if (y >= 80 && y < 133 && x >= 292 && x < 682) {
        if (x < 385 && voice_delay_draft > 1)
            --voice_delay_draft;
        else if (x >= 590 && voice_delay_draft < VoiceMaxDelay)
            ++voice_delay_draft;
    } else if (y >= 194 && y < 247 && x >= 292 && x < 682) {
        if (x < 385)
            voice_count_draft = voice_count_draft ? voice_count_draft - 1 : VoiceMaxRepeats;
        else if (x >= 590)
            voice_count_draft = voice_count_draft == VoiceMaxRepeats ? 0 : voice_count_draft + 1;
    } else if (y >= 351 && y < 401 && x >= 292 && x < 683) {
        if (x < 480) {
            voice_delay_draft = voice_delay;
            voice_count_draft = voice_count;
        } else if (x >= 495 && (voice_delay_draft != voice_delay || voice_count_draft != voice_count)) {
            const uint8_t frame[] = {0xe2, VoiceSettingsTag, voice_delay_draft, 0x59, 0x52, voice_count_draft};
            ((SendFrame)0x20115494)(frame, sizeof(frame));
            voice_delay = voice_delay_draft;
            voice_count = voice_count_draft;
            voice_settings_pending = (voice_count << 8) | voice_delay;
        }
    }
    voice_settings_draw(status);
    return SettingsNoTouch;
}
