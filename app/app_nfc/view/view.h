/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "nfc_scene.h"
#include <array>
#include <cstdint>
#include <mooncake_ui/render/compositor.h>
#include <mooncake_ui/render/software_rasterizer.h>
#include <vector>

namespace view {

enum NfcAction : int {
    kNfcNone   = -1,
    kNfcTap    = 1,
    kNfcSwipe  = 2,  // horizontal swipe: swipe_dir() = +1 next page, -1 previous page
    kNfcScroll = 3,  // vertical swipe: scroll_delta() in pixels (negative = swipe up)
};

class NfcView {
public:
    NfcView();
    int update(const NfcScene& scene);

    int scroll_delta() const { return _scroll_delta; }
    int swipe_dir() const { return _swipe_dir; }
    int tap_x() const { return _down_x; }
    int tap_y() const { return _down_y; }

private:
    static constexpr int16_t StripRows = 16;

    void render(const NfcScene& scene);

    bool _touch_down = false;
    int _down_x      = 0;
    int _down_y      = 0;
    int _last_x      = 0;
    int _last_y      = 0;
    int _pending_action = kNfcNone;
    int _scroll_delta   = 0;
    int _swipe_dir      = 0;

    bool _drawn_valid  = false;
    uint32_t _drawn_stamp = 0;

    const mcui::render::DisplayCaps _caps;
    std::vector<uint16_t> _strip;
    std::array<mcui::render::DrawCmd, NfcSceneCommands> _commands{};
    std::array<mcui::render::DrawCmd, NfcSceneCommands> _previous{};
    mcui::render::DisplayList _list;
    mcui::render::SoftwareRasterizer _rasterizer;
    mcui::render::Compositor _compositor;
};

}  // namespace view
