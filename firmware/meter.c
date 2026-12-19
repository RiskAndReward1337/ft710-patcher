#include <stdint.h>
#include "meter_temperature.h"

__asm__(".pushsection .text.entry, \"ax\"\n"
        ".global meter_entry\n"
        "meter_entry:\n"
        "b meter_draw\n"
        "b meter_settings_draw\n"
        "b meter_touch\n"
        "b meter_panel_send\n"
        "b meter_encoder\n"
        "b meter_stock_bitmap\n"
#ifdef FT710_VOICE_KEYER
        "b voice_keyer_playback_end\n"
        "b voice_keyer_touch_event\n"
        "b voice_keyer_physical_key\n"
        "b voice_page_suffix\n"
        "b voice_footer_frame\n"
        "mov ip, #1\n"
        "b voice_wait_entry\n"
        "mov ip, #0\n"
        "b voice_wait_entry\n"
        ".global stock_voice_touch_event\n"
        "stock_voice_touch_event:\n"
        "ldr ip, 3f\n"
        "ldr pc, 4f\n"
        "3: .word 0x20120fd0\n"
        "4: .word 0x20120ea0\n"
        ".global stock_voice_physical_key\n"
        "stock_voice_physical_key:\n"
        "push {r4, r5, r6, r7, lr}\n"
        "ldr pc, 5f\n"
        "5: .word 0x20113298\n"
        ".global stock_voice_footer\n"
        "stock_voice_footer:\n"
        "push {r4, r5, r6, r7, r8, r9, r10, r11, lr}\n"
        "ldr pc, 6f\n"
        "6: .word 0x2036d9e8\n"
#endif
        ".global stock_panel_send\n"
        "stock_panel_send:\n"
        "push {r4, r5, r6, r7, r8, r9, r10, lr}\n"
        "ldr pc, 1f\n"
        "1: .word 0x201150fc\n"
        ".global stock_encoder\n"
        "stock_encoder:\n"
        "push {r4, r5, r6, r7, r8, r9, r10, lr}\n"
        "ldr pc, 2f\n"
        "2: .word 0x20115784\n"
        ".popsection");

enum {
    Width = 280, Height = 80, Top = 10, Stride = 800, LabelX = 5, ValueX = 221,
    BarX = 55, BarStep = 5, Segments = 33, MaxPowerWatts = 115,
    WideSignalValueX = 224,
    Background = 0x0000, Track = 0x2987, Text = 0xE77E, Muted = 0x8C72,
    Cyan = 0x4EBA, Blue = 0x4B9D, Green = 0x87B0, Amber = 0xF5E6, Red = 0xF2AA,
};

typedef uint16_t Pixel;
typedef unsigned (*TouchCode)(unsigned, unsigned);
typedef Pixel *(*GetLayer)(unsigned);
typedef unsigned (*LayerIsMapped)(const Pixel *);
typedef unsigned (*MapRow)(unsigned);

static volatile uint8_t *const status = (void *)0x208F0B2A;
/* SQ9PD 3.2 stores SWR in hundredths, followed by VDD, IDD and valid. */
static volatile const struct {
    uint16_t peak_swr;
    uint8_t voltage, current, valid;
} *const mod_meters = (const void *)0x202FCB0C;
enum { LiveSwr = 140, PowerMeter = 141 };
static uint8_t previous_swr = 0xff;
static volatile Pixel *rows[Height];
typedef struct {
    Pixel *framebuffer;
    volatile Pixel **mapped_rows;
    unsigned width, height, mapped;
} Surface;
static const Surface meter_surface = {0, rows, Width, Height, 0};

enum { Signal, Temperature, Swr, Af, Rf, Current, Voltage, Off };
enum { SwrLast, SwrRf, SwrBlank };
enum { SignalColor, AfColor, RfColor, CurrentColor, VoltageColor, ColorCount };
static const struct { const char *name; Pixel value; } palette[] = {
    {"CYAN", Cyan}, {"GREEN", Green}, {"AMBER", Amber}, {"BLUE", 0x4DDF},
    {"VIOLET", 0xBC7F}, {"RED", Red}, {"WHITE", Text}, {"PINK", 0xFC58},
};
static uint8_t meter_layout[] = {Signal, Temperature, Swr, Af, SwrLast, 0};
static uint8_t draft[sizeof(meter_layout)];
static uint16_t meter_colors;
static uint16_t draft_colors;
static unsigned menu_open;
static unsigned colors_page;
static unsigned menu_focus;
static unsigned consume_func_release;
static unsigned pending_layout;
static unsigned pending_colors;
static unsigned telemetry_ready;
static unsigned needle_mode;
static unsigned meter_scale_refresh;
static unsigned meter_contact;
static uint32_t meter_pressed_at;

static inline volatile Pixel *row_at(const Surface *surface, unsigned y)
{
    if (surface->mapped_rows)
        return surface->mapped_rows[y];
    unsigned physical_y = surface->mapped ? ((MapRow)0x2036e390)(y) : y;
    return surface->framebuffer + physical_y * Stride;
}

typedef struct { uint16_t offset, length; } GlyphRun;
typedef struct {
    uint16_t width, height;
    uint32_t run_count;
    const GlyphRun *runs;
    const Pixel *pixels;
} Glyph;

/* The same antialiased glyphs used by the SQ9PD top bar. */
static const uint8_t *const glyph_index = (const void *)0x2080173c;
static const Glyph *const *const glyphs = (const void *)0x208038c0;

static Pixel blend(Pixel background, Pixel foreground, unsigned alpha)
{
    unsigned back = 63 - alpha;
    unsigned red = ((foreground >> 11) * alpha + (background >> 11) * back + 31) / 63;
    unsigned green = (((foreground >> 5) & 63) * alpha + ((background >> 5) & 63) * back + 31) / 63;
    unsigned blue = ((foreground & 31) * alpha + (background & 31) * back + 31) / 63;
    return (Pixel)((red << 11) | (green << 5) | blue);
}

static void paint_rect(const Surface *surface, unsigned x, unsigned y, unsigned w, unsigned h, Pixel color)
{
    for (unsigned j = y; j < y + h; ++j) {
        volatile Pixel *dest = row_at(surface, j) + x;
        for (unsigned i = 0; i < w; ++i)
            dest[i] = color;
    }
}

static void outline(const Surface *surface, unsigned x, unsigned y, unsigned w, unsigned h)
{
    paint_rect(surface, x, y, w, 1, Amber);
    paint_rect(surface, x, y + h - 1, w, 1, Amber);
    paint_rect(surface, x, y, 1, h, Amber);
    paint_rect(surface, x + w - 1, y, 1, h, Amber);
}

static void paint_text(const Surface *surface, unsigned x, unsigned y, const char *s, unsigned scale, Pixel color)
{
    while (*s && x < surface->width) {
        unsigned c = (unsigned char)*s++;
        if (c == 0xb0 && x + 4 < surface->width && y + 5 < surface->height) {
            paint_rect(surface, x + 1, y + 1, 3, 1, color);
            paint_rect(surface, x + 1, y + 5, 3, 1, color);
            paint_rect(surface, x, y + 2, 1, 3, color);
            paint_rect(surface, x + 4, y + 2, 1, 3, color);
            x += 6;
            continue;
        }
        if (c < ' ' || c > '~')
            continue;
        const Glyph *glyph = glyphs[glyph_index[c]];
        if (!glyph || !glyph->width)
            return;
        unsigned step = scale == 1 ? 2 : 1;
        const Pixel *source = glyph->pixels;
        for (unsigned run = 0; run < glyph->run_count; ++run) {
            unsigned offset = glyph->runs[run].offset;
            unsigned length = glyph->runs[run].length;
            for (unsigned i = 0; i < length; ++i, ++offset, ++source) {
                unsigned gx = offset % glyph->width;
                unsigned gy = offset / glyph->width;
                unsigned dx = x + gx / step;
                unsigned dy = y + gy / step;
                if (gx % step || gy % step || dx >= surface->width || dy >= surface->height)
                    continue;
                volatile Pixel *pixel = row_at(surface, dy) + dx;
                *pixel = blend(*pixel, color, (*source >> 5) & 63);
            }
        }
        x += glyph->width / step;
    }
}

static void rect(unsigned x, unsigned y, unsigned w, unsigned h, Pixel color)
{
    paint_rect(&meter_surface, x, y, w, h, color);
}

static void text(unsigned x, unsigned y, const char *s, unsigned scale, Pixel color)
{
    paint_text(&meter_surface, x, y, s, scale, color);
}

static void label(unsigned y, const char *name, Pixel color)
{
    const Glyph *first = glyphs[glyph_index[(unsigned char)name[0]]];
    unsigned padding = LabelX;
    if (first && first->width) {
        for (unsigned i = 0; i < first->run_count; ++i) {
            unsigned left = first->runs[i].offset % first->width;
            if (left + first->runs[i].length > first->width)
                left = 0;
            if (left < padding)
                padding = left;
        }
    }
    unsigned x = LabelX - padding;
    if (name[0] == 'I' && first && first->width > 3) {
        /* Keep the narrow native I aligned and close up its trailing space. */
        text(x, y, "I", 2, color);
        x += first->width - 3;
        ++name;
    }
    text(x, y, name, 2, color);
}

static unsigned color_index(unsigned packed, unsigned reading)
{
    return (packed >> (3 * reading)) & 7;
}

static Pixel bar_color(unsigned reading)
{
    return palette[color_index(meter_colors, reading)].value;
}

static void bar_segments(unsigned y, unsigned lit, Pixel color, int swr_zones)
{
    for (unsigned i = 0; i < Segments; ++i) {
        Pixel zone = color;
        if (swr_zones && i >= 11)
            zone = i < 22 ? Amber : Red;
        rect(BarX + i * BarStep, y, 4, 7, i < lit ? zone : Track);
    }
}

static void bar(unsigned y, unsigned value, Pixel color, int swr_zones)
{
    bar_segments(y, (value * Segments + 127) / 255, color, swr_zones);
}

static void number(char *value, unsigned n, char unit)
{
    if (n >= 100) {
        *value++ = (char)('0' + n / 100);
        n %= 100;
        *value++ = (char)('0' + n / 10);
    } else if (n >= 10) {
        *value++ = (char)('0' + n / 10);
    }
    *value++ = (char)('0' + n % 10);
    if (unit)
        *value++ = unit;
    *value = 0;
}

static void tenths(char *value, unsigned n, char unit)
{
    if (n >= 100)
        *value++ = (char)('0' + n / 100);
    *value++ = (char)('0' + n / 10 % 10);
    *value++ = '.';
    *value++ = (char)('0' + n % 10);
    if (unit)
        *value++ = unit;
    *value = 0;
}

/* Digital S labels are quantized near the stock scale marks. */
static void signal(char *value, unsigned level)
{
    static const uint8_t s_marks[] = {16, 28, 40, 53, 67, 82, 97, 111, 122};
    static const uint8_t db_marks[] = {134, 151, 169, 189, 208, 235};
    unsigned s = 0;
    while (s < sizeof(s_marks) && level >= s_marks[s])
        ++s;
    *value++ = 'S';
    *value++ = (char)('0' + s);
    unsigned db = 0;
    while (db < sizeof(db_marks) && level >= db_marks[db])
        ++db;
    if (db) {
        *value++ = '+';
        *value++ = (char)('0' + db);
        *value++ = '0';
    }
    *value = 0;
}

static void axes(unsigned y)
{
    static const uint8_t place[] = {8, 43, 72, 102, 125, 154, 197, 244};
    static const char label[][3] = {"1", "3", "5", "7", "9", "20", "40", "60"};
    for (unsigned i = 0; i < sizeof(place); ++i)
        text(BarX + (place[i] * (Segments * BarStep) >> 8) - (i > 4 ? 5 : 2),
             y + 10, label[i], 1, i > 4 ? Amber : Muted);
}

/* Invert the stock power-meter positions around the marked scale points. */
static unsigned power_watts(unsigned level)
{
    if (level >= 196) return (100 * (level - 78) + 59) / 118;
    if (level >= 138) return (100 * (level - 80) + 58) / 116;
    if (level >= 125) return (100 * (level - 73) + 65) / 130;
    if (level >= 109) return (100 * (level - 61) + 80) / 160;
    if (level >=  89) return (level - 48) / 2;
    if (level >=  64) return (2 * (level - 39) + 2) / 5;
    if (level >=  46) return (10 * (level - 28) + 18) / 36;
    return (10 * level + 46) / 92;
}

static void draw_temperature(unsigned y, int ready, int numeric)
{
    label(y, "TEMP", Muted);
    int celsius = ready ? thermistor_celsius[status[147]] : 127;
    if (celsius == 127) {
        bar(y + 3, 0, Muted, 0);
        text(ValueX, y, "--", 2, Muted);
        return;
    }

    /* Use the same Celsius reading for the bar, color and text. */
    enum { WarmCelsius = 40, HotCelsius = 60, FullScaleCelsius = 80 };
    int scale = celsius < 0 ? 0 : celsius > FullScaleCelsius ? FullScaleCelsius : celsius;
    Pixel color = celsius >= HotCelsius ? Red : celsius >= WarmCelsius ? Amber : Green;
    bar(y + 3, (unsigned)scale * 255 / FullScaleCelsius, color, 0);
    if (!numeric) {
        text(ValueX, y, celsius >= HotCelsius ? "HOT" : celsius >= WarmCelsius ? "WARM" : "COOL", 2, color);
        return;
    }
    char val[8];
    char *digits = val;
    if (celsius < 0) {
        *digits++ = '-';
        celsius = -celsius;
    }
    number(digits, (unsigned)celsius, '\xb0');
    while (*digits)
        ++digits;
    *digits++ = 'C';
    *digits = 0;
    text(ValueX, y, val, 2, color);
}

static void draw_swr(unsigned y, int transmitting, uint8_t live_swr, int receive_mode)
{
    uint8_t swr = transmitting ? live_swr : receive_mode == SwrLast ? previous_swr : 0;
    int valid = swr >= 10 && swr <= 100;
    unsigned scaled = valid ? (swr >= 40 ? 255 : (swr - 10) * 255 / 30) : 0;
    label(y, "SWR", Muted);
    bar(y + 3, scaled, transmitting ? Green : Muted, transmitting);
    if (valid) {
        char val[8];
        tenths(val, swr, 0);
        text(ValueX, y, val, 2, transmitting ? Text : Muted);
        if (!transmitting && swr < 100)
            text(255, y + 5, "LAST", 1, Muted);
    } else {
        text(ValueX, y, "--", 2, Muted);
    }
}

static void draw_gain(unsigned y, int ready, unsigned reading, unsigned gain)
{
    unsigned assignment = status[148];
    unsigned mode = status[45];
    int squelch = ready && (assignment == 1 || (assignment == 2 && (mode == 6 || mode == 7)));
    label(y, reading == AfColor ? "VOL" : squelch ? "SQL" : "RF", Muted);
    bar(y + 3, ready ? gain : 0, bar_color(reading), 0);
    if (ready) {
        char val[8];
        number(val, (gain * 100 + 127) / 255, '%');
        text(ValueX, y, val, 2, Text);
    } else {
        text(ValueX, y, "--", 2, Muted);
    }
}

static void draw_electrical(unsigned y, unsigned row)
{
    int is_current = row == Current;
    unsigned value = is_current ? mod_meters->current : mod_meters->voltage;
    unsigned scaled = is_current ? value : value < 90 ? 0 : value > 160 ? 255 : (value - 90) * 255 / 70;
    label(y, is_current ? "IDD" : "VDD", Muted);
    bar(y + 3, mod_meters->valid ? scaled : 0, bar_color(is_current ? CurrentColor : VoltageColor), 0);
    if (mod_meters->valid && (is_current || value)) {
        char val[8];
        tenths(val, value, is_current ? 'A' : 'V');
        text(ValueX, y, val, 2, Text);
    } else {
        text(ValueX, y, "--", 2, Muted);
    }
}

/* Five full-width glyphs occupy all 60 pixels between the bar and VFO.
   Area-filter 12 columns to 10, retaining the complete native glyphs. */
static void wide_signal(unsigned y, const char *value)
{
    static Pixel scratch[18][60];
    volatile Pixel *lines[18];
    for (unsigned i = 0; i < 18; ++i)
        lines[i] = scratch[i];
    Surface surface = {0, lines, 60, 18, 0};
    paint_rect(&surface, 0, 0, 60, 18, 0);
    paint_text(&surface, 0, 0, value, 2, 0xffff);
    for (unsigned i = 0; i < 18; ++i) {
        for (unsigned col = 0; col < 50; ++col) {
            unsigned k = col + col / 5, weight = col % 5 + 1;
            unsigned a = (scratch[i][k] >> 5) & 63;
            unsigned b = (scratch[i][k + 1] >> 5) & 63;
            unsigned alpha = ((6 - weight) * a + weight * b + 3) / 6;
            rows[y + i][WideSignalValueX + col] = blend(Background, Text, alpha);
        }
    }
}

static void draw_signal(unsigned y, int transmitting)
{
    char value[8];
    if (!transmitting) {
        unsigned level = status[95];
        signal(value, level);
        label(y, "S", Text);
        bar(y + 3, level, bar_color(SignalColor), 0);
        if (value[2])
            wide_signal(y, value);
        else
            text(ValueX, y, value, 2, Text);
        axes(y);
        return;
    }

    /* This is always the stock PO gauge, regardless of needle selection. */
    unsigned watts = power_watts(status[PowerMeter]);
    if (watts > MaxPowerWatts)
        watts = MaxPowerWatts;
    unsigned lit = (watts * Segments + MaxPowerWatts / 2) / MaxPowerWatts;
    if (watts < MaxPowerWatts && lit == Segments)
        --lit;
    label(y, "PO", Muted);
    bar_segments(y + 3, lit, bar_color(SignalColor), 0);
    number(value, watts, 'W');
    text(ValueX, y, value, 2, Text);
}

static unsigned pack_layout(const uint8_t *layout)
{
    unsigned value = 0x8000 | ((unsigned)layout[5] << 14) | ((unsigned)layout[4] << 12);
    for (unsigned i = 0; i < 4; ++i)
        value |= (unsigned)layout[i] << (3 * i);
    return value;
}

static void receive_settings(void)
{
    unsigned color_high = status[144];
    if (color_high & 0x80) {
        unsigned colors = ((color_high & 0x7f) << 8) | status[145];
        if (!pending_colors || pending_colors == colors + 1) {
            pending_colors = 0;
            meter_colors = colors;
        }
    }
    unsigned value = ((unsigned)status[146] << 8) | status[151];
    if (!(value & 0x8000) || (value & 0x3000) == 0x3000)
        return;
    telemetry_ready = 1;
    if (pending_layout && value != pending_layout)
        return;
    pending_layout = 0;
    for (unsigned i = 0; i < 4; ++i)
        meter_layout[i] = (value >> (3 * i)) & 7;
    meter_layout[4] = (value >> 12) & 3;
    meter_layout[5] = (value >> 14) & 1;
}

static uint32_t meter_clock(void)
{
    uint32_t cycles;
    __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(cycles));
    return cycles;
}

#ifdef FT710_VOICE_KEYER
static void voice_keyer_tick(void);
static unsigned voice_keyer_touch(unsigned x, unsigned y, unsigned stock_key);
static int voice_settings_category(const volatile uint8_t *frame);
static unsigned voice_settings_touch(unsigned x, unsigned y, TouchCode stock_touch);
static int voice_settings_apply_navigation(const volatile uint8_t *frame, const volatile uint8_t *old);
static unsigned voice_delay_editing;
static void voice_settings_draw(const volatile uint8_t *frame);
#endif

enum { MeterIdle, MeterPressed, MeterHeld, MeterHoldCycles = 3000000 };

static void meter_hold(void)
{
    if (meter_contact == MeterPressed && (uint32_t)(meter_clock() - meter_pressed_at) >= MeterHoldCycles) {
        meter_contact = MeterHeld;
        if (status[0] == 0x20 || status[0] == 0x30) {
            needle_mode ^= 1;
            meter_scale_refresh = 1;
        }
    }
}

__attribute__((section(".text.entry.bitmap")))
void meter_stock_bitmap(Pixel *frame, unsigned y, unsigned x, const void *bitmap)
{
    typedef void (*DrawBitmap)(Pixel *, unsigned, unsigned, const void *);
    if (needle_mode)
        ((DrawBitmap)0x201358d0)(frame, y, x, bitmap);
}

__attribute__((section(".text.entry.meter")))
void meter_draw(void)
{
#ifdef FT710_VOICE_KEYER
    voice_keyer_tick();
#endif
    meter_hold();
    unsigned screen = status[0];
    int has_telemetry = (screen == 0x20 || screen == 0x30) &&
                        (status[144] & 0x80) && (status[146] & 0x80);
    if (has_telemetry)
        receive_settings();
    int transmitting = (status[7] & 0x80) != 0;
    uint8_t live_swr = has_telemetry ? status[LiveSwr] : 0;
    if (transmitting && live_swr >= 10 && live_swr <= 100)
        previous_swr = live_swr;

    if (meter_scale_refresh && (screen == 0x20 || screen == 0x30)) {
        typedef void (*DrawStockScale)(const volatile uint8_t *, const volatile uint8_t *, int);
        /* The stock scale sits under the live meter. Refresh clears its bounds
           even when meter_stock_bitmap skips the stock artwork in custom mode. */
        ((DrawStockScale)0x20134d24)(status, status, 1);
        meter_scale_refresh = 0;
    }
    if (needle_mode) {
        ((void (*)(void))0x20134abc)();
        return;
    }
    if (screen != 0x20 && screen != 0x30 && screen != 0x37)
        return;
    int data_ready = has_telemetry && telemetry_ready;
    unsigned layer = *(volatile unsigned *)0x208085B8;
    Pixel *framebuffer = ((GetLayer)0x201326FC)(layer);
    if (!framebuffer)
        return;
    unsigned mapped = ((LayerIsMapped)0x2036E2B0)(framebuffer);
    for (unsigned y = 0; y < Height; ++y) {
        unsigned physical_y = mapped ? ((MapRow)0x2036E390)(y + Top) : y + Top;
        rows[y] = framebuffer + physical_y * Stride;
    }

    rect(0, 0, Width, Height, Background);
    int swr_mode = meter_layout[4];

    for (unsigned index = 0; index < 4; ++index) {
        unsigned row = meter_layout[index];
        unsigned y = index * 20 + 2;
        switch (row) {
        case Signal: draw_signal(y, transmitting); break;
        case Temperature: draw_temperature(y, data_ready, meter_layout[5]); break;
        case Swr:
            if (!transmitting && swr_mode == SwrRf)
                draw_gain(y, data_ready, RfColor, status[150]);
            else
                draw_swr(y, transmitting, live_swr, swr_mode);
            break;
        case Af: draw_gain(y, data_ready, AfColor, status[149]); break;
        case Rf: draw_gain(y, data_ready, RfColor, status[150]); break;
        case Current: case Voltage: draw_electrical(y, row); break;
        default: break;
        }
    }
}

enum { PanelX = 280, PanelY = 28, PanelWidth = 418, PanelHeight = 394,
       EntryX = 292, EntryY = 350, EntryWidth = 391, EntryHeight = 50,
       ChoiceTop = 65, ChoiceHeight = 48, ButtonTop = 365, ButtonWidth = 123, ButtonGap = 11,
       PanelColor = 0x4228, ButtonColor = 0x0841 };

typedef void (*DrawSettings)(const volatile uint8_t *, const volatile uint8_t *, int);
typedef void (*SendFrame)(const uint8_t *, unsigned);
static const DrawSettings stock_settings_draw = (DrawSettings)0x20128f4c;

static int meter_category(const volatile uint8_t *frame)
{
    return frame[0] == 0x40 && frame[0x98] == 0 && (frame[0x9c] >> 4) == 6 &&
           frame[0x9d] == 'D' && frame[0x9e] == 'I' && frame[0x9f] == 'S';
}

static unsigned choice_count(void)
{
    return colors_page ? ColorCount : sizeof(draft);
}

static void draw_menu(void)
{
    static const char *const names[] = {"ROW 1", "ROW 2", "ROW 3", "ROW 4", "SWR IN RECEIVE", "TEMPERATURE"};
    static const char current_name[] = "CURRENT (IDD)";
    static const char *const color_names[] = {"S / PO", "AF GAIN (VOL)", "RF GAIN", current_name, "SUPPLY VOLTAGE"};
    static const char *const rows_available[] = {"S / PO", "PA TEMPERATURE", "SWR", "AF GAIN (VOL)",
                                                  "RF GAIN", current_name, "SUPPLY VOLTAGE", "EMPTY"};
    static const char *const receive[] = {"HOLD LAST", "RF GAIN", "DASHES"};
    static const char *const temperature[] = {"COOL / WARM / HOT", "CELSIUS"};
    Pixel *canvas = ((GetLayer)0x201326fc)(*(volatile unsigned *)0x208085bc);
    if (!canvas)
        return;
    Surface surface = {canvas, 0, 800, 480, ((LayerIsMapped)0x2036e2b0)(canvas)};
    if (!menu_open) {
        paint_rect(&surface, EntryX, EntryY, EntryWidth, EntryHeight, ButtonColor);
        paint_rect(&surface, EntryX, EntryY, EntryWidth, 1, Muted);
        paint_text(&surface, EntryX + 12, EntryY + 16, "CUSTOM METER", 2, Text);
        paint_text(&surface, EntryX + 338, EntryY + 16, ">", 2, Amber);
        return;
    }

    paint_rect(&surface, PanelX, PanelY, PanelWidth, PanelHeight, PanelColor);
    paint_text(&surface, EntryX + 12, PanelY + 10, colors_page ? "METER COLORS" : "CUSTOM METER", 2, Text);
    unsigned choices = choice_count();
    for (unsigned i = 0; i < choices; ++i) {
        unsigned y = ChoiceTop + i * ChoiceHeight;
        unsigned color = color_index(draft_colors, i);
        const char *value = colors_page ? palette[color].name :
                            i < 4 ? rows_available[draft[i]] : i == 4 ? receive[draft[i]] : temperature[draft[i]];
        paint_text(&surface, EntryX + 12, y, colors_page ? color_names[i] : names[i], 2, Text);
        paint_rect(&surface, EntryX, y + 18, EntryWidth, 25, ButtonColor);
        paint_text(&surface, EntryX + 11, y + 22, "<", 2, Amber);
        paint_text(&surface, EntryX + 73, y + 22, value, 2, Amber);
        paint_text(&surface, EntryX + 364, y + 22, ">", 2, Amber);
        if (colors_page)
            paint_rect(&surface, EntryX + 310, y + 27, 33, 7, palette[color].value);
        if (menu_focus == i)
            outline(&surface, EntryX, y + 18, EntryWidth, 25);
    }
    const char *const actions[] = {"CANCEL", colors_page ? "LAYOUT" : "COLORS", "SAVE"};
    for (unsigned i = 0; i < 3; ++i) {
        unsigned x = EntryX + i * (ButtonWidth + ButtonGap);
        paint_rect(&surface, x, ButtonTop, ButtonWidth, 40, ButtonColor);
        paint_text(&surface, x + (i == 2 ? 37 : 25), ButtonTop + 12, actions[i], 2, i == 0 ? Text : Amber);
        if (menu_focus == choices + i)
            outline(&surface, x, ButtonTop, ButtonWidth, 40);
    }
}

__attribute__((section(".text.entry.settings")))
void meter_settings_draw(const volatile uint8_t *frame, const volatile uint8_t *old, int refresh)
{
#ifdef FT710_VOICE_KEYER
    if (voice_settings_apply_navigation(frame, old))
        refresh = 1;
    if (voice_delay_editing) {
        voice_settings_draw(frame);
        return;
    }
#endif
    stock_settings_draw(frame, old, refresh);
#ifdef FT710_VOICE_KEYER
    voice_settings_draw(frame);
#endif
    if (meter_category(frame))
        draw_menu();
    else
        menu_open = 0;
}

static void finish_edit(int save)
{
    if (save) {
        unsigned value = pack_layout(draft);
        if (value != pack_layout(meter_layout) || draft_colors != meter_colors) {
            const uint8_t frame[] = {0xe2, 0, value & 255, value >> 8, draft_colors & 255, draft_colors >> 8};
            ((SendFrame)0x20115494)(frame, sizeof(frame));
            pending_layout = value;
            pending_colors = draft_colors + 1;
        }
        for (unsigned i = 0; i < sizeof(draft); ++i)
            meter_layout[i] = draft[i];
        meter_colors = draft_colors;
    }
    menu_open = 0;
    stock_settings_draw(status, status, 1);
    draw_menu();
}

static void step_choice(unsigned i, int backwards)
{
    if (colors_page) {
        unsigned shift = 3 * i;
        unsigned next = (color_index(draft_colors, i) + (backwards ? 7 : 1)) & 7;
        draft_colors = (draft_colors & ~(7u << shift)) | (next << shift);
        return;
    }
    unsigned count = i < 4 ? 8 : i == 4 ? 3 : 2;
    draft[i] = (draft[i] + (backwards ? count - 1 : 1)) % count;
}

static void select_action(unsigned action)
{
    if (action == 1) {
        colors_page ^= 1;
        menu_focus = 0;
        draw_menu();
    } else {
        finish_edit(action == 2);
    }
}

__attribute__((section(".text.entry.touch")))
unsigned meter_touch(unsigned x, unsigned y)
{
    const TouchCode stock_touch = (TouchCode)0x2015c048;
#ifdef FT710_VOICE_KEYER
    if (status[0] == 0x20)
        return voice_keyer_touch(x, y, stock_touch(x, y));
    if (voice_settings_category(status))
        return voice_settings_touch(x, y, stock_touch);
#endif
    if (!meter_category(status)) {
        menu_open = 0;
        return stock_touch(x, y);
    }
    if (!menu_open) {
        if (x < EntryX || x >= EntryX + EntryWidth || y < EntryY || y >= EntryY + EntryHeight)
            return stock_touch(x, y);
        for (unsigned i = 0; i < sizeof(draft); ++i)
            draft[i] = meter_layout[i];
        draft_colors = meter_colors;
        colors_page = 0;
        menu_focus = 0;
        menu_open = 1;
        draw_menu();
        return 0xff;
    }

    if (x < PanelX && y < 422) {
        finish_edit(0);
        return stock_touch(x, y);
    }
    if (y >= 422 && x < 698) {
        finish_edit(0);
        return 0xff;
    }
    if (x >= PanelX && x < PanelX + PanelWidth) {
        if (y >= ButtonTop && y < ButtonTop + 40 && x >= EntryX && x < EntryX + EntryWidth) {
            unsigned position = x - EntryX;
            if (position % (ButtonWidth + ButtonGap) < ButtonWidth)
                select_action(position / (ButtonWidth + ButtonGap));
        } else if (y >= ChoiceTop && y < ChoiceTop + choice_count() * ChoiceHeight) {
            menu_focus = (y - ChoiceTop) / ChoiceHeight;
            step_choice(menu_focus, x < EntryX + 47);
            draw_menu();
        }
    }
    return 0xff;
}

extern void stock_panel_send(const uint8_t *frame, unsigned size);

__attribute__((section(".text.entry.panel")))
void meter_panel_send(const uint8_t *frame, unsigned size)
{
    int active = menu_open && meter_category(status);
    if (size == 5 && frame[0] == 0xe0 && frame[2] == 0 && frame[3] == 0x10) {
        if (frame[1] == 1 && (status[0] == 0x20 || status[0] == 0x30)) {
            meter_pressed_at = meter_clock();
            meter_contact = MeterPressed;
            return;
        }
        if (meter_contact != MeterIdle) {
            if (frame[1] == 0) {
                meter_hold();
                unsigned short_tap = meter_contact == MeterPressed;
                meter_contact = MeterIdle;
                if (short_tap) {
                    const uint8_t press[] = {0xe0, 1, 0, 0x10, 0};
                    stock_panel_send(press, sizeof(press));
                    stock_panel_send(frame, size);
                }
            }
            return;
        }
    }
    if (size == 5 && frame[0] == 0xe0 && frame[2] == 3 && frame[3] == 0xf &&
        (active || consume_func_release)) {
        if (active && frame[1] == 1) {
            consume_func_release = 1;
            unsigned choices = choice_count();
            if (menu_focus < choices) {
                step_choice(menu_focus, 0);
                draw_menu();
            } else {
                select_action(menu_focus - choices);
            }
        }
        if (frame[1] == 0)
            consume_func_release = 0;
        return;
    }
    stock_panel_send(frame, size);
}

extern void stock_encoder(const uint8_t *event);

__attribute__((section(".text.entry.encoder")))
void meter_encoder(const uint8_t *event)
{
    if (menu_open && meter_category(status) && event[0] == 2) {
        int count = choice_count() + 3;
        int focus = ((int)menu_focus + (int8_t)event[1]) % count;
        menu_focus = focus < 0 ? focus + count : focus;
        draw_menu();
        return;
    }
    stock_encoder(event);
}

#ifdef FT710_VOICE_KEYER
#include "voice_keyer.inc"
#endif
