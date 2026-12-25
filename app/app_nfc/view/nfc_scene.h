/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <UiMontserrat24.h>
#include <UiMontserrat28.h>
#include <UiMontserrat36.h>
#include <mooncake_ui/render/canvas.h>

namespace view {

inline constexpr int NfcSceneCommands = 120;

inline constexpr int NfcPageCard = 0;
inline constexpr int NfcPageInfo = 1;
inline constexpr int NfcPageNdef = 2;
inline constexpr int NfcPageDump = 3;
inline constexpr int NfcPageChip = 4;
inline constexpr int NfcPageMap  = 5;
inline constexpr int NfcPageRaw  = 6;
inline constexpr int NfcPageCount = 7;

inline constexpr int NfcInfoRows  = 7;
inline constexpr int NfcNdefRows  = 7;
inline constexpr int NfcDumpRows  = 6;
inline constexpr int NfcExtraRows = 7;

inline constexpr int NfcMaxInfoRows  = 34;
inline constexpr int NfcMaxExtraLines = 44;
inline constexpr int NfcMaxNdefLines = 48;
inline constexpr int NfcMaxPages     = 232;  // NTAG216 has 231 pages

// Row style: 0 text, 1 dim, 2 accent, 3 good, 4 warn, 5 bad.
struct NfcInfoRow {
    char label[12] = {};
    char value[24] = {};
    uint8_t style  = 0;
};

struct NfcTextLine {
    char text[24] = {};
    uint8_t style = 0;
};

using NfcExtraLine = NfcTextLine;

struct NfcScene {
    uint32_t stamp = 0;

    bool sensor_ok = true;
    bool has_card  = false;
    bool present   = false;

    uint8_t page   = NfcPageCard;
    int info_scroll = 0;
    int ndef_scroll = 0;
    int dump_scroll = 0;

    // Card page summary.
    char number[32] = "---";  // decimal card number
    char hex[36]    = "";     // spaced hex UID
    char chip[24]   = "";     // "NXP NTAG215"
    char cap[32]    = "";     // "504 B user / 540 B total"
    char foot[32]   = "swipe for more pages";
    uint8_t foot_style = 1;   // 1 dim, 2 accent

    // Info page (label + value rows).
    int info_count = 0;
    NfcInfoRow info[NfcMaxInfoRows] = {};

    // NDEF page (wrapped text lines).
    int ndef_count = 0;
    NfcTextLine ndef[NfcMaxNdefLines] = {};

    // Chip / Memory map / NDEF raw pages (text lines).
    int chip_count = 0;
    int chip_scroll = 0;
    NfcExtraLine chipl[NfcMaxExtraLines] = {};
    int map_count = 0;
    int map_scroll = 0;
    NfcExtraLine mmap[NfcMaxExtraLines] = {};
    int raw_count = 0;
    int raw_scroll = 0;
    NfcExtraLine rawn[NfcMaxExtraLines] = {};

    // Dump page (raw memory, 4 bytes per page).
    int dump_pages = 0;
    char dump_note[28] = "no memory dump";
    uint8_t mem[NfcMaxPages * 4] = {};
    uint8_t ok[NfcMaxPages]      = {};
};

inline void draw_nfc_scene(mcui::render::Canvas& canvas, const mcui::render::Rect& screen,
                           const NfcScene& sc)
{
    using namespace mcui::render;

    constexpr auto Bg     = Color::FromHex(0x05070c);
    constexpr auto Card   = Color::FromHex(0x0d1524);
    constexpr auto Edge   = Color::FromHex(0x1a2940);
    constexpr auto Text   = Color::FromHex(0xe6edf5);
    constexpr auto Dim    = Color::FromHex(0x7c8ea3);
    constexpr auto Accent = Color::FromHex(0x38bdf8);
    constexpr auto Good   = Color::FromHex(0x46c08a);
    constexpr auto Warn   = Color::FromHex(0xfbbf24);
    constexpr auto Bad    = Color::FromHex(0xfb7185);

    const int cx = screen.x + screen.width / 2;
    canvas.FillRect(1, screen, Bg);

    uint32_t cmd = 2;

    const auto ctext = [&](int center_x, int top_y, const char* s, const BitmapFont& font,
                           Color color) {
        const auto sz = font.MeasureText(s, std::strlen(s));
        canvas.Text(cmd++, {int16_t(center_x - sz.width / 2), int16_t(top_y)}, s, font, color);
    };

    const auto style_color = [&](uint8_t st) -> Color {
        switch (st) {
            case 1: return Dim;
            case 2: return Accent;
            case 3: return Good;
            case 4: return Warn;
            case 5: return Bad;
            default: return Text;
        }
    };

    const auto scrollbar = [&](int pos, int maxs) {
        const int16_t sy = int16_t(98 + (236 * pos) / std::max(1, maxs));
        canvas.RoundRect(cmd++, {420, 96, 5, 246}, 2, Color::FromHex(0x162334));
        canvas.RoundRect(cmd++, {420, sy, 5, 28}, 2, Accent);
    };

    const int page = (sc.page < NfcPageCount) ? int(sc.page) : 0;

    const char* titles[NfcPageCount] = {"NFC Card",   "Card Info", "NDEF Data", "Memory Dump",
                                        "Chip Details", "Memory Map", "NDEF Raw"};
    ctext(cx, 38, titles[page], UiMontserrat28, Text);

    // Page dots.
    {
        const int total_w = (NfcPageCount - 1) * 14 + 8;
        for (int i = 0; i < NfcPageCount; ++i) {
            const bool on = (i == page);
            canvas.RoundRect(cmd++,
                             {int16_t(cx - total_w / 2 + i * 14), 78, int16_t(on ? 8 : 6),
                              int16_t(on ? 8 : 6)},
                             int16_t(on ? 4 : 3), on ? Accent : Edge);
        }
    }

    if (page == NfcPageCard) {
        const int pill_w = 224, pill_h = 36, pill_y = 104;
        char status[28] = "tap a card";
        Color pill_bg   = Color::FromHex(0x121a22);
        Color pill_bd   = Edge;
        Color pill_tx   = Dim;
        if (!sc.sensor_ok) {
            std::snprintf(status, sizeof(status), "no RFID2 unit");
            pill_bd = Bad;
            pill_tx = Bad;
        } else if (sc.present) {
            std::snprintf(status, sizeof(status), "CARD READ");
            pill_bg = Color::FromHex(0x1b4a3a);
            pill_bd = Good;
            pill_tx = Text;
        } else if (sc.has_card) {
            std::snprintf(status, sizeof(status), "card removed");
        }
        canvas.RoundRect(cmd++, {int16_t(cx - pill_w / 2), int16_t(pill_y), int16_t(pill_w),
                                 int16_t(pill_h)},
                         pill_h / 2, pill_bg, 1, pill_bd);
        ctext(cx, pill_y + pill_h / 2 - UiMontserrat24.line_height / 2, status, UiMontserrat24,
              pill_tx);

        if (sc.has_card) {
            const auto n36 = UiMontserrat36.MeasureText(sc.number, std::strlen(sc.number));
            const auto n28 = UiMontserrat28.MeasureText(sc.number, std::strlen(sc.number));
            const BitmapFont* nfont = &UiMontserrat28;
            int ny                  = 154;
            if (n36.width <= 400) {
                nfont = &UiMontserrat36;
                ny    = 150;
            } else if (n28.width <= 420) {
                nfont = &UiMontserrat28;
                ny    = 154;
            } else {
                nfont = &UiMontserrat24;
                ny    = 158;
            }
            ctext(cx, ny, sc.number, *nfont, Text);
            ctext(cx, 194, "card number", UiMontserrat24, Dim);
            // 10-byte UIDs need two lines (a Text command holds at most 23 chars).
            bool two_hex = false;
            if (std::strlen(sc.hex) > 23) {
                char part1[24];
                char part2[24];
                const size_t total = std::strlen(sc.hex);
                size_t cut         = total > 23 ? 23 : total;
                while (cut > 0 && sc.hex[cut] != ' ') --cut;
                if (cut == 0) cut = total > 23 ? 23 : total;
                std::snprintf(part1, sizeof(part1), "%.*s", int(cut), sc.hex);
                std::snprintf(part2, sizeof(part2), "%.23s", sc.hex + cut + (cut < total ? 1 : 0));
                ctext(cx, 228, part1, UiMontserrat24, Accent);
                ctext(cx, 258, part2, UiMontserrat24, Accent);
                two_hex = true;
            } else {
                ctext(cx, 234, sc.hex, UiMontserrat24, Accent);
            }
            const int chip_y = two_hex ? 292 : 288;
            const int cap_y  = two_hex ? 326 : 322;
            if (sc.chip[0]) ctext(cx, chip_y, sc.chip, UiMontserrat28, Good);
            if (sc.cap[0]) ctext(cx, cap_y, sc.cap, UiMontserrat24, Dim);

            ctext(cx, 384, sc.foot, UiMontserrat24, style_color(sc.foot_style));
        } else {
            ctext(cx, 168, "---", UiMontserrat28, Dim);
            ctext(cx, 214, "card number", UiMontserrat24, Dim);
            if (sc.sensor_ok) {
                ctext(cx, 300, "hold a card on RFID2", UiMontserrat24, Dim);
            } else {
                ctext(cx, 300, "Grove PORT A", UiMontserrat24, Dim);
            }
            ctext(cx, 384, sc.foot, UiMontserrat24, style_color(sc.foot_style));
        }
    } else if (page == NfcPageInfo) {
        if (sc.info_count <= 0) {
            ctext(cx, 220, sc.has_card ? "no info" : "tap a card", UiMontserrat24, Dim);
        }
        const int maxs  = std::max(0, sc.info_count - NfcInfoRows);
        const int first = std::clamp(sc.info_scroll, 0, maxs);
        for (int k = 0; k < NfcInfoRows; ++k) {
            const int i = first + k;
            if (i >= sc.info_count) break;
            const int16_t y = int16_t(96 + k * 42);
            canvas.RoundRect(cmd++, {50, y, 358, 38}, 10, Card);
            const auto& row = sc.info[i];
            if (row.label[0]) {
                canvas.Text(cmd++, {64, int16_t(y + 6)}, row.label, UiMontserrat24, Dim);
            }
            if (row.value[0]) {
                const auto vs = UiMontserrat24.MeasureText(row.value, std::strlen(row.value));
                canvas.Text(cmd++, {int16_t(398 - vs.width), int16_t(y + 6)}, row.value,
                            UiMontserrat24, style_color(row.style));
            }
        }
        if (sc.info_count > NfcInfoRows) {
            scrollbar(first, maxs);
            char foot[64];
            std::snprintf(foot, sizeof(foot), "%d-%d of %d", first + 1,
                          std::min(first + NfcInfoRows, sc.info_count), sc.info_count);
            ctext(cx, 416, foot, UiMontserrat24, Dim);
        }
    } else if (page == NfcPageNdef) {
        if (sc.ndef_count <= 0) {
            ctext(cx, 220, sc.has_card ? "no NDEF data" : "tap a card", UiMontserrat24, Dim);
        }
        const int maxs  = std::max(0, sc.ndef_count - NfcNdefRows);
        const int first = std::clamp(sc.ndef_scroll, 0, maxs);
        for (int k = 0; k < NfcNdefRows; ++k) {
            const int i = first + k;
            if (i >= sc.ndef_count) break;
            const int16_t y = int16_t(96 + k * 42);
            canvas.Text(cmd++, {60, y}, sc.ndef[i].text, UiMontserrat24,
                        style_color(sc.ndef[i].style));
        }
        if (sc.ndef_count > NfcNdefRows) {
            scrollbar(first, maxs);
            char foot[64];
            std::snprintf(foot, sizeof(foot), "%d-%d of %d", first + 1,
                          std::min(first + NfcNdefRows, sc.ndef_count), sc.ndef_count);
            ctext(cx, 416, foot, UiMontserrat24, Dim);
        }
    } else if (page == NfcPageChip || page == NfcPageMap || page == NfcPageRaw) {
        const NfcExtraLine* lines = sc.chipl;
        int count                 = sc.chip_count;
        int scroll                = sc.chip_scroll;
        if (page == NfcPageMap) {
            lines  = sc.mmap;
            count  = sc.map_count;
            scroll = sc.map_scroll;
        } else if (page == NfcPageRaw) {
            lines  = sc.rawn;
            count  = sc.raw_count;
            scroll = sc.raw_scroll;
        }
        if (count <= 0) {
            ctext(cx, 220, sc.has_card ? "no data" : "tap a card", UiMontserrat24, Dim);
        }
        const int maxs  = std::max(0, count - NfcExtraRows);
        const int first = std::clamp(scroll, 0, maxs);
        for (int k = 0; k < NfcExtraRows; ++k) {
            const int i = first + k;
            if (i >= count) break;
            const int16_t y = int16_t(96 + k * 42);
            canvas.Text(cmd++, {60, y}, lines[i].text, UiMontserrat24,
                        style_color(lines[i].style));
        }
        if (count > NfcExtraRows) {
            scrollbar(first, maxs);
            char foot[64];
            std::snprintf(foot, sizeof(foot), "%d-%d of %d", first + 1,
                          std::min(first + NfcExtraRows, count), count);
            ctext(cx, 416, foot, UiMontserrat24, Dim);
        }
    } else if (page == NfcPageDump) {
        if (sc.dump_pages <= 0) {
            if (!sc.has_card) {
                ctext(cx, 220, "tap a card", UiMontserrat24, Dim);
            } else {
                ctext(cx, 200, sc.dump_note, UiMontserrat24, Dim);
                ctext(cx, 240, "memory not readable", UiMontserrat24, Dim);
            }
        } else {
            const int lines = (sc.dump_pages + 1) / 2;
            const int maxs  = std::max(0, lines - NfcDumpRows);
            const int first = std::clamp(sc.dump_scroll, 0, maxs);
            static const char kHex[] = "0123456789ABCDEF";
            for (int k = 0; k < NfcDumpRows; ++k) {
                const int li = first + k;
                if (li >= lines) break;
                const int p0    = li * 2;
                const int16_t y = int16_t(96 + k * 42);
                char pl[8];
                std::snprintf(pl, sizeof(pl), "%03u", unsigned(p0) % 1000u);
                canvas.Text(cmd++, {64, y}, pl, UiMontserrat24, Accent);

                char hx[28];
                int pos = 0;
                for (int j = 0; j < 8; ++j) {
                    if (j > 0) hx[pos++] = ' ';
                    const int pg      = p0 + j / 4;
                    const bool valid  = pg < sc.dump_pages && sc.ok[pg] != 0;
                    if (valid) {
                        const uint8_t b = sc.mem[pg * 4 + (j % 4)];
                        hx[pos++]       = kHex[b >> 4];
                        hx[pos++]       = kHex[b & 0x0F];
                    } else {
                        hx[pos++] = '-';
                        hx[pos++] = '-';
                    }
                }
                hx[pos] = '\0';
                canvas.Text(cmd++, {132, y}, hx, UiMontserrat24, Text);
            }
            if (lines > NfcDumpRows) {
                scrollbar(first, maxs);
                char foot[64];
                std::snprintf(foot, sizeof(foot), "%d-%d of %d", first + 1,
                              std::min(first + NfcDumpRows, lines), lines);
                ctext(cx, 416, foot, UiMontserrat24, Dim);
            } else {
                char foot[64];
                std::snprintf(foot, sizeof(foot), "%d pages", sc.dump_pages);
                ctext(cx, 416, foot, UiMontserrat24, Dim);
            }
        }
    }
}

}  // namespace view
