/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <cstdio>
#include <cstring>
#include <mooncake_ui/render/canvas.h>

namespace mcui_text {

// MCUI bitmaps fonts copy at most 23 bytes into a command inline, so long text must be wrapped
// into lines of <= 23 characters and drawn as several commands.
inline int wrap_lines(const char* text, const mcui::render::BitmapFont& font, int max_width,
                      int max_chars, char lines[][24], int max_lines)
{
    int count = 0;
    if (text == nullptr) {
        return 0;
    }
    const int maxlen   = max_chars > 23 ? 23 : max_chars;
    const char* cursor = text;
    while (*cursor != 0 && count < max_lines) {
        while (*cursor == ' ' || *cursor == '\n' || *cursor == '\r') {
            ++cursor;
        }
        if (*cursor == 0) {
            break;
        }
        char line[24];
        line[0]       = 0;
        int len       = 0;
        bool new_line = false;
        while (*cursor != 0 && *cursor != '\n' && !new_line) {
            const char* word_start = cursor;
            int word_len           = 0;
            while (word_start[word_len] != 0 && word_start[word_len] != ' ' &&
                   word_start[word_len] != '\n' && word_start[word_len] != '\r') {
                ++word_len;
            }
            if (word_len == 0) {
                break;
            }

            const int base = len + (len > 0 ? 1 : 0);
            int take       = word_len;
            if (base + take > maxlen) {
                if (len == 0) {
                    take = maxlen;
                } else {
                    break;
                }
            }

            char cand[24];
            while (true) {
                int pos = 0;
                for (int i = 0; i < len; ++i) cand[pos++] = line[i];
                if (len > 0) cand[pos++] = ' ';
                for (int i = 0; i < take; ++i) cand[pos++] = word_start[i];
                cand[pos] = 0;
                if (font.MeasureText(cand, pos).width <= max_width || (len == 0 && take == 1)) {
                    std::memcpy(line, cand, pos + 1);
                    len = pos;
                    break;
                }
                if (take <= 1) {
                    take = 0;
                    break;
                }
                --take;
            }
            if (take <= 0) {
                break;
            }

            cursor = word_start + take;
            if (take < word_len) {
                new_line = true;
            } else {
                while (*cursor == ' ') {
                    ++cursor;
                }
            }
        }
        if (len > 0) {
            std::snprintf(lines[count], 24, "%s", line);
            ++count;
        }
    }
    return count;
}

inline int text_width(const mcui::render::BitmapFont& font, const char* str)
{
    return font.MeasureText(str, std::strlen(str)).width;
}

inline void draw_centered(mcui::render::Canvas& canvas, uint32_t id, int center_x, int top_y,
                          const char* str, const mcui::render::BitmapFont& font,
                          mcui::render::Color color)
{
    canvas.Text(id, {int16_t(center_x - text_width(font, str) / 2), int16_t(top_y)}, str, font,
                color);
}

// Draws wrapped lines from top_y downwards; returns how many lines were drawn.
inline int draw_wrapped_centered(mcui::render::Canvas& canvas, uint32_t id_base, int center_x,
                                 int top_y, int line_height, int max_width, int max_lines,
                                 const char* text, const mcui::render::BitmapFont& font,
                                 mcui::render::Color color)
{
    char lines[12][24];
    const int n = wrap_lines(text, font, max_width, 23, lines, max_lines < 12 ? max_lines : 12);
    for (int i = 0; i < n; ++i) {
        draw_centered(canvas, id_base + i, center_x, top_y + i * line_height, lines[i], font, color);
    }
    return n;
}

inline int draw_wrapped_left(mcui::render::Canvas& canvas, uint32_t id_base, int left_x, int top_y,
                             int line_height, int max_width, int max_lines, const char* text,
                             const mcui::render::BitmapFont& font, mcui::render::Color color)
{
    char lines[12][24];
    const int n = wrap_lines(text, font, max_width, 23, lines, max_lines < 12 ? max_lines : 12);
    for (int i = 0; i < n; ++i) {
        canvas.Text(id_base + i, {int16_t(left_x), int16_t(top_y + i * line_height)}, lines[i], font,
                    color);
    }
    return n;
}

}  // namespace mcui_text
