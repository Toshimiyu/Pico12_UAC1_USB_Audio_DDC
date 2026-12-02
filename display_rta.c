/*
 * Copyright (c) 2026 Toshimiyu
 * Released under the MIT license
 */
#include "display_rta.h"
#include "spectrum.h"

#include <stdio.h>
#include <string.h>
#include "hardware/spi.h"
#include "pico/stdlib.h"

#define LCD_DC 16u
#define LCD_CS 17u
#define LCD_SCK 18u
#define LCD_MOSI 19u
#define LCD_BL 20u
#define LCD_WIDTH 320u
#define FONT_WIDTH 8u
#define FREQ_CHAR_WIDTH 6u
#define FREQ_CHAR_HEIGHT 7u

#define BLACK 0x0000u
#define NAVY 0x03B0u
#define DIVIDER 0x0112u
#define ORANGE 0xFA00u
#define AMBER 0xFD20u
#define RED 0xF800u
#define FRAME 0x4200u
#define WHITE 0xFFFFu

#define METER_WIDTH 286u
// Match the source meter's 74%/96% thresholds on two-pixel boundaries.
#define METER_WARN_X ((METER_WIDTH * 74u / 100u) & ~1u)
#define METER_CLIP_X ((METER_WIDTH * 96u / 100u) & ~1u)
#define BAR_Y 65u
#define BAR_WIDTH 10u
#define BAR_HEIGHT 100u
#define BAR_CELL 13u
#define DRAW_INTERVAL_US 40000u
#define STALE_US 120000u
#define PEAK_HOLD_US 300000u
#define BAR_PEAK_FALL_PER_FRAME 5u
#define DRAW_ITEMS (2u + 2u * SPECTRUM_BAND_COUNT)

static const uint8_t font8x8[95][8] = {
{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
{0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // '!'
{0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, // '"'
{0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00}, // '#'
{0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, // '$'
{0x00,0x63,0x66,0x0C,0x18,0x33,0x63,0x00}, // '%'
{0x1C,0x36,0x1C,0x3B,0x6E,0x66,0x3B,0x00}, // '&'
{0x06,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, // '''
{0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, // '('
{0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, // ')'
{0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // '*'
{0x00,0x0C,0x0C,0x3E,0x0C,0x0C,0x00,0x00}, // '+'
{0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x18}, // ','
{0x00,0x00,0x00,0x3E,0x00,0x00,0x00,0x00}, // '-'
{0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, // '.'
{0x00,0x03,0x06,0x0C,0x18,0x30,0x60,0x00}, // '/'
{0x3C,0x66,0x6E,0x76,0x66,0x66,0x3C,0x00}, // '0'
{0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, // '1'
{0x3C,0x66,0x06,0x0C,0x18,0x30,0x7E,0x00}, // '2'
{0x3C,0x66,0x06,0x1C,0x06,0x66,0x3C,0x00}, // '3'
{0x06,0x0E,0x1E,0x36,0x66,0x7F,0x06,0x00}, // '4'
{0x7E,0x60,0x7C,0x06,0x06,0x66,0x3C,0x00}, // '5'
{0x3C,0x66,0x60,0x7C,0x66,0x66,0x3C,0x00}, // '6'
{0x7E,0x66,0x0C,0x18,0x18,0x18,0x18,0x00}, // '7'
{0x3C,0x66,0x66,0x3C,0x66,0x66,0x3C,0x00}, // '8'
{0x3C,0x66,0x66,0x3E,0x06,0x66,0x3C,0x00}, // '9'
{0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00}, // ':'
{0x00,0x18,0x18,0x00,0x18,0x18,0x30,0x00}, // ';'
{0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, // '<'
{0x00,0x00,0x3E,0x00,0x3E,0x00,0x00,0x00}, // '='
{0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00}, // '>'
{0x3C,0x66,0x06,0x0C,0x18,0x00,0x18,0x00}, // '?'
{0x3C,0x66,0x6E,0x6E,0x60,0x62,0x3C,0x00}, // '@'
{0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x00}, // 'A'
{0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00}, // 'B'
{0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00}, // 'C'
{0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00}, // 'D'
{0x7E,0x60,0x60,0x78,0x60,0x60,0x7E,0x00}, // 'E'
{0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x00}, // 'F'
{0x3C,0x66,0x60,0x6E,0x66,0x66,0x3C,0x00}, // 'G'
{0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}, // 'H'
{0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, // 'I'
{0x1E,0x0C,0x0C,0x0C,0x0C,0x6C,0x38,0x00}, // 'J'
{0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00}, // 'K'
{0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00}, // 'L'
{0x63,0x77,0x7F,0x6B,0x63,0x63,0x63,0x00}, // 'M'
{0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00}, // 'N'
{0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, // 'O'
{0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}, // 'P'
{0x3C,0x66,0x66,0x66,0x66,0x3C,0x0E,0x00}, // 'Q'
{0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00}, // 'R'
{0x3C,0x66,0x60,0x3C,0x06,0x66,0x3C,0x00}, // 'S'
{0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, // 'T'
{0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, // 'U'
{0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00}, // 'V'
{0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, // 'W'
{0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00}, // 'X'
{0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00}, // 'Y'
{0x7E,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00}, // 'Z'
{0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, // '['
{0x00,0x60,0x30,0x18,0x0C,0x06,0x03,0x00}, // ''
{0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, // ']'
{0x18,0x3C,0x66,0x00,0x00,0x00,0x00,0x00}, // '^'
{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // '_'
{0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, // '`'
{0x00,0x00,0x3C,0x06,0x3E,0x66,0x3E,0x00}, // 'a'
{0x60,0x60,0x7C,0x66,0x66,0x66,0x7C,0x00}, // 'b'
{0x00,0x00,0x3C,0x66,0x60,0x66,0x3C,0x00}, // 'c'
{0x06,0x06,0x3E,0x66,0x66,0x66,0x3E,0x00}, // 'd'
{0x00,0x00,0x3C,0x66,0x7E,0x60,0x3C,0x00}, // 'e'
{0x1C,0x30,0x7C,0x30,0x30,0x30,0x30,0x00}, // 'f'
{0x00,0x00,0x3E,0x66,0x66,0x3E,0x06,0x3C}, // 'g'
{0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x00}, // 'h'
{0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, // 'i'
{0x0C,0x00,0x1C,0x0C,0x0C,0x0C,0x0C,0x38}, // 'j'
{0x60,0x60,0x66,0x6C,0x78,0x6C,0x66,0x00}, // 'k'
{0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, // 'l'
{0x00,0x00,0x66,0x7F,0x7F,0x6B,0x63,0x00}, // 'm'
{0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x00}, // 'n'
{0x00,0x00,0x3C,0x66,0x66,0x66,0x3C,0x00}, // 'o'
{0x00,0x00,0x7C,0x66,0x66,0x7C,0x60,0x60}, // 'p'
{0x00,0x00,0x3E,0x66,0x66,0x3E,0x06,0x06}, // 'q'
{0x00,0x00,0x7C,0x66,0x60,0x60,0x60,0x00}, // 'r'
{0x00,0x00,0x3E,0x60,0x3C,0x06,0x7C,0x00}, // 's'
{0x18,0x18,0x7E,0x18,0x18,0x18,0x0E,0x00}, // 't'
{0x00,0x00,0x66,0x66,0x66,0x66,0x3E,0x00}, // 'u'
{0x00,0x00,0x66,0x66,0x66,0x3C,0x18,0x00}, // 'v'
{0x00,0x00,0x63,0x6B,0x7F,0x77,0x63,0x00}, // 'w'
{0x00,0x00,0x66,0x3C,0x18,0x3C,0x66,0x00}, // 'x'
{0x00,0x00,0x66,0x66,0x66,0x3E,0x06,0x3C}, // 'y'
{0x00,0x00,0x7E,0x0C,0x18,0x30,0x7E,0x00}, // 'z'
{0x0E,0x18,0x18,0x30,0x18,0x18,0x0E,0x00}, // '{'
{0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // '|'
{0x70,0x18,0x18,0x0C,0x18,0x18,0x70,0x00}, // '}'
{0x3B,0x6E,0x00,0x00,0x00,0x00,0x00,0x00}  // ''
};   

static const uint16_t channel_x[] = {10, 167};
static const uint16_t meter_y[] = {30, 39};
typedef struct {
    uint32_t peak_until;
    uint8_t height;
    uint8_t peak;
} bar_state_t;

static bar_state_t bars[2][SPECTRUM_BAND_COUNT];
static uint16_t meter_width[2];
static uint16_t marker_width[2];
static uint32_t marker_until[2];
static spectrum_frame_t latest;
static spectrum_frame_t drawing;
static uint32_t last_band_capture_us;
static bool drawing_new_band_capture;
static uint32_t next_draw;
static unsigned draw_item = DRAW_ITEMS;
static uint32_t shown_rate;
static uint8_t shown_bits;

static void lcd_write(bool data, const uint8_t *bytes, size_t size) {
    gpio_put(LCD_DC, data);
    gpio_put(LCD_CS, false);
    spi_write_blocking(spi0, bytes, size);
    gpio_put(LCD_CS, true);
}

static void lcd_command(uint8_t command) {
    lcd_write(false, &command, 1);
}

static void lcd_window(unsigned x, unsigned y, unsigned width, unsigned height) {
    unsigned end_x = x + width - 1;
    unsigned end_y = y + height - 1;
    const uint8_t columns[] = {x >> 8, x, end_x >> 8, end_x};
    const uint8_t rows[] = {y >> 8, y, end_y >> 8, end_y};
    lcd_command(0x2a);
    lcd_write(true, columns, sizeof columns);
    lcd_command(0x2b);
    lcd_write(true, rows, sizeof rows);
    lcd_command(0x2c);
}

static void lcd_fill(unsigned x, unsigned y, unsigned width, unsigned height, uint16_t color) {
    if (!width || !height) return;
    uint8_t chunk[256];
    unsigned bytes = width * height * 2;
    unsigned chunk_size = bytes < sizeof chunk ? bytes : sizeof chunk;
    for (unsigned i = 0; i < chunk_size; i += 2) {
        chunk[i] = color >> 8;
        chunk[i + 1] = (uint8_t)color;
    }
    lcd_window(x, y, width, height);
    gpio_put(LCD_DC, true);
    gpio_put(LCD_CS, false);
    for (unsigned left = bytes; left;) {
        unsigned count = left < chunk_size ? left : chunk_size;
        spi_write_blocking(spi0, chunk, count);
        left -= count;
    }
    gpio_put(LCD_CS, true);
}

static void lcd_frame(unsigned x, unsigned y, unsigned width, unsigned height) {
    lcd_fill(x, y, width, 1, FRAME);
    lcd_fill(x, y + height - 1, width, 1, FRAME);
    lcd_fill(x, y + 1, 1, height - 2, FRAME);
    lcd_fill(x + width - 1, y + 1, 1, height - 2, FRAME);
}

static void lcd_text(unsigned x, unsigned y, const char *text, uint16_t color,
                     unsigned scale_x, unsigned scale_y) {
    unsigned width = FONT_WIDTH * scale_x;
    unsigned height = 8u * scale_y;
    uint8_t pixels[16 * 16 * 2];
    for (; *text; ++text, x += width) {
        const uint8_t *glyph = font8x8[(unsigned char)*text - ' '];
        unsigned out = 0;
        for (unsigned row = 0; row < height; ++row) {
            for (unsigned col = 0; col < width; ++col) {
                uint16_t pixel = (glyph[row / scale_y] & (0x80u >> (col / scale_x))) ? color : BLACK;
                pixels[out++] = pixel >> 8;
                pixels[out++] = (uint8_t)pixel;
            }
        }
        lcd_window(x, y, width, height);
        lcd_write(true, pixels, out);
    }
}

static void lcd_frequency_label(unsigned center, unsigned y, const char *label) {
    // Five-pixel glyphs plus one blank column, in order 0–9 and k.
    static const uint8_t glyphs[][FREQ_CHAR_HEIGHT] = {
        {14, 17, 17, 17, 17, 17, 14},
        {4, 12, 4, 4, 4, 4, 14},
        {14, 17, 1, 2, 4, 8, 31},
        {30, 1, 1, 14, 1, 1, 30},
        {2, 6, 10, 18, 31, 2, 2},
        {31, 16, 16, 30, 1, 1, 30},
        {6, 8, 16, 30, 17, 17, 14},
        {31, 1, 2, 4, 8, 8, 8},
        {14, 17, 17, 14, 17, 17, 14},
        {14, 17, 17, 15, 1, 2, 12},
        {16, 16, 18, 20, 24, 20, 18}
    };
    unsigned x = center - (unsigned)strlen(label) * FREQ_CHAR_WIDTH / 2u;
    uint8_t pixels[FREQ_CHAR_WIDTH * FREQ_CHAR_HEIGHT * 2u];
    for (; *label; ++label, x += FREQ_CHAR_WIDTH) {
        const uint8_t *glyph = glyphs[*label == 'k' ? 10 : *label - '0'];
        unsigned out = 0;
        for (unsigned row = 0; row < FREQ_CHAR_HEIGHT; ++row) {
            unsigned bits = (unsigned)glyph[row] << 1;
            for (unsigned col = 0; col < FREQ_CHAR_WIDTH; ++col) {
                uint16_t pixel = (bits & (0x20u >> col)) ? AMBER : BLACK;
                pixels[out++] = pixel >> 8;
                pixels[out++] = (uint8_t)pixel;
            }
        }
        lcd_window(x, y, FREQ_CHAR_WIDTH, FREQ_CHAR_HEIGHT);
        lcd_write(true, pixels, out);
    }
}

void display_rta_init(void) {
    spectrum_init();
    spi_init(spi0, 40000000);
    gpio_set_function(LCD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(LCD_MOSI, GPIO_FUNC_SPI);
    const unsigned outputs[] = {LCD_CS, LCD_DC, LCD_BL, 6, 7, 8};
    for (unsigned i = 0; i < sizeof outputs / sizeof outputs[0]; ++i) {
        gpio_init(outputs[i]);
        gpio_put(outputs[i], outputs[i] != LCD_BL);
        gpio_set_dir(outputs[i], GPIO_OUT);
    }

    sleep_ms(100);
    lcd_command(0x01);
    sleep_ms(150);
    lcd_command(0x11);
    sleep_ms(150);
    lcd_command(0x21);
    lcd_command(0x3a);
    const uint8_t format = 0x55;
    lcd_write(true, &format, 1);
    lcd_command(0x36);
    const uint8_t rotation = 0x60;
    lcd_write(true, &rotation, 1);

    lcd_fill(0, 0, LCD_WIDTH, 240, BLACK);
    lcd_text(8, 6, "Pico12 UAC1 USB DDC", NAVY, 2, 2);
    lcd_fill(10, 26, 300, 1, DIVIDER);
    lcd_fill(10, 48, 300, 1, DIVIDER);
    lcd_fill(159, 50, 2, 145, DIVIDER);
    lcd_fill(10, 198, 300, 1, DIVIDER);
    lcd_fill(10, 218, 300, 1, DIVIDER);
    lcd_text(10, 226, "Firmware v1.0", AMBER, 1, 1);
    static const char credit[] = "Created by Toshikiyu";
    lcd_text(LCD_WIDTH - 10u - (sizeof credit - 1u) * FONT_WIDTH, 226, credit, AMBER, 1, 1);
    lcd_text(10, 30, "L", AMBER, 1, 1);
    lcd_text(10, 39, "R", AMBER, 1, 1);
    lcd_text(20, 52, "L-Channel", AMBER, 1, 1);
    lcd_text(180, 52, "R-Channel", AMBER, 1, 1);

    for (unsigned channel = 0; channel < 2; ++channel) {
        lcd_frame(22, meter_y[channel], METER_WIDTH + 2, 6);
        for (unsigned band = 0; band < SPECTRUM_BAND_COUNT; ++band) {
            unsigned x = channel_x[channel] + band * BAR_CELL;
            lcd_frame(x, BAR_Y, BAR_WIDTH, BAR_HEIGHT);
            lcd_frequency_label(x + BAR_WIDTH / 2, BAR_Y + BAR_HEIGHT + 3 + 11 * (band % 2),
                                spectrum_band_label(band));
        }
    }
    lcd_command(0x29);
    gpio_put(LCD_BL, true);
}

static uint16_t meter_color(unsigned x) {
    if (x >= METER_CLIP_X) return RED;
    if (x >= METER_WARN_X) return AMBER;
    return ORANGE;
}

static void draw_meter(unsigned channel, uint32_t now) {
    unsigned y = meter_y[channel] + 1;
    unsigned old_width = meter_width[channel];
    unsigned width = drawing.peaks[channel] * METER_WIDTH / SPECTRUM_FULL_SCALE;
    unsigned old_marker = marker_width[channel];
    unsigned marker = old_marker;
    if (width && width >= marker) {
        marker = width;
        marker_until[channel] = now + PEAK_HOLD_US;
    } else if (marker && (int32_t)(now - marker_until[channel]) >= 0) {
        marker = marker > width + 5 ? marker - 5 : width;
    }

    if (old_width > width) lcd_fill(23 + width, y, old_width - width, 4, BLACK);
    while (old_width < width) {
        unsigned end = width;
        if (old_width < METER_WARN_X && end > METER_WARN_X) end = METER_WARN_X;
        if (old_width < METER_CLIP_X && end > METER_CLIP_X) end = METER_CLIP_X;
        lcd_fill(23 + old_width, y, end - old_width, 4, meter_color(old_width));
        old_width = end;
    }
    if (old_marker && old_marker != marker) {
        lcd_fill(22 + old_marker, y, 1, 4, old_marker <= width ? meter_color(old_marker - 1) : BLACK);
    }
    if (marker && (marker != old_marker || width != meter_width[channel])) {
        lcd_fill(22 + marker, y, 1, 4, WHITE);
    }
    meter_width[channel] = (uint16_t)width;
    marker_width[channel] = (uint16_t)marker;
}

static unsigned band_height(unsigned level) {
    return (level * (BAR_HEIGHT - 2) + SPECTRUM_FULL_SCALE / 2u) / SPECTRUM_FULL_SCALE;
}

static void draw_band(unsigned channel, unsigned band, uint32_t now) {
    bar_state_t *state = &bars[channel][band];
    unsigned previous = state->height;
    unsigned height = band_height(drawing.bands[channel][band]);
    unsigned old_peak = state->peak;
    unsigned peak = old_peak;
    if (drawing_new_band_capture && height && height >= peak) {
        peak = height;
        state->peak_until = drawing.captured_us + PEAK_HOLD_US;
    } else if (peak > height && (int32_t)(now - state->peak_until) >= 0) {
        peak = peak > height + BAR_PEAK_FALL_PER_FRAME ? peak - BAR_PEAK_FALL_PER_FRAME : height;
    }
    if (previous == height && old_peak == peak) return;

    unsigned x = channel_x[channel] + band * BAR_CELL + 1;
    unsigned bottom = BAR_Y + BAR_HEIGHT - 1;
    if (height > previous) lcd_fill(x, bottom - height, BAR_WIDTH - 2, height - previous, ORANGE);
    else if (previous > height) lcd_fill(x, bottom - previous, BAR_WIDTH - 2, previous - height, BLACK);

    // The bar delta already restored the old peak's row if it crossed it.
    bool old_row_redrawn = (old_peak <= previous) != (old_peak <= height);
    if (old_peak && old_peak != peak && !old_row_redrawn) {
        lcd_fill(x, bottom - old_peak, BAR_WIDTH - 2, 1, old_peak <= height ? ORANGE : BLACK);
    }
    if (peak && (peak != old_peak || old_row_redrawn)) {
        lcd_fill(x, bottom - peak, BAR_WIDTH - 2, 1, WHITE);
    }
    state->height = (uint8_t)height;
    state->peak = (uint8_t)peak;
}

bool display_rta_service(void) {
    if (spectrum_service(&latest)) return true;
    uint32_t now = time_us_32();
    if (draw_item == DRAW_ITEMS) {
        if ((int32_t)(now - next_draw) < 0 && next_draw) return false;
        next_draw = now + DRAW_INTERVAL_US;
        drawing = latest;
        drawing_new_band_capture = false;
        if (!latest.rate || now - latest.captured_us >= STALE_US) {
            drawing = (spectrum_frame_t){ .rate = latest.rate, .bits = latest.bits };
        } else if (drawing.captured_us != last_band_capture_us) {
            drawing_new_band_capture = true;
            last_band_capture_us = drawing.captured_us;
        }
        draw_item = 0;
    }

    if (draw_item < 2) {
        draw_meter(draw_item, now);
    } else {
        unsigned index = draw_item - 2;
        draw_band(index / SPECTRUM_BAND_COUNT, index % SPECTRUM_BAND_COUNT, now);
    }
    if (++draw_item == DRAW_ITEMS && drawing.rate &&
        (shown_rate != drawing.rate || shown_bits != drawing.bits)) {
        char text[24];
        snprintf(text, sizeof text, "%uBit %lu.%lu kHz", (unsigned)drawing.bits,
                 (unsigned long)(drawing.rate / 1000), (unsigned long)(drawing.rate / 100 % 10));
        unsigned width = (unsigned)strlen(text) * FONT_WIDTH * 2u;
        lcd_text((LCD_WIDTH - width) / 2u, 204, text, NAVY, 2, 1);
        shown_rate = drawing.rate;
        shown_bits = drawing.bits;
    }
    return true;
}
