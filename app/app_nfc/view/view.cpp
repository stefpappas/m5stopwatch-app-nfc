/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "view.h"
#include <hal/hal.h>

namespace {

constexpr auto BackgroundColor = mcui::render::Color::FromHex(0x05070c);

inline int iabs(int v)
{
    return v < 0 ? -v : v;
}

}  // namespace

namespace view {

NfcView::NfcView()
    : _caps(GetHAL().getMooncakeDisplay().Caps()),
      _strip(_caps.width * StripRows),
      _list(_commands.data(), _commands.size()),
      _compositor(GetHAL().getMooncakeDisplay(), _rasterizer,
                  {.mode              = mcui::render::RenderMode::kPartialStrip,
                   .primary_surface   = {_strip.data(), _caps.width, StripRows, _caps.width, _caps.format},
                   .prev_cmd_storage  = _previous.data(),
                   .prev_cmd_capacity = _previous.size(),
                   .clear_color       = BackgroundColor})
{
}

int NfcView::update(const NfcScene& scene)
{
    if (GetHAL().refreshMooncakeFrameIfNeeded(_compositor)) {
        _touch_down  = false;
        _drawn_valid = false;
    }

    const mcui::render::Rect screen{0, 0, _caps.width, _caps.height};
    const auto tp          = GetHAL().getTouchPoint();
    const bool down        = tp.num > 0;
    if (down && !_touch_down) {
        _touch_down = true;
        _down_x     = _last_x = tp.x;
        _down_y     = _last_y = tp.y;
    } else if (down && _touch_down) {
        _last_x = tp.x;
        _last_y = tp.y;
    } else if (!down && _touch_down) {
        _touch_down    = false;
        const int dx   = _last_x - _down_x;
        const int dy   = _last_y - _down_y;
        _scroll_delta  = 0;
        _swipe_dir     = 0;
        if (iabs(dx) >= 40 && iabs(dx) > iabs(dy)) {
            _pending_action = kNfcSwipe;
            _swipe_dir      = dx < 0 ? 1 : -1;
        } else if (iabs(dy) > 14 && iabs(dy) > iabs(dx)) {
            _pending_action = kNfcScroll;
            _scroll_delta   = dy;
        } else {
            _pending_action = kNfcTap;
        }
    }
    (void)screen;

    if (!_drawn_valid || _drawn_stamp != scene.stamp) {
        render(scene);
        _drawn_stamp = scene.stamp;
        _drawn_valid = true;
    }

    const int action = _pending_action;
    _pending_action  = kNfcNone;
    return action;
}

void NfcView::render(const NfcScene& scene)
{
    const mcui::render::Rect screen{0, 0, _caps.width, _caps.height};
    _list.Clear();
    mcui::render::Canvas canvas(_list, screen);
    draw_nfc_scene(canvas, screen, scene);
    _compositor.RenderFrame(_list);
}

}  // namespace view
