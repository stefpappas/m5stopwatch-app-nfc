/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "view/view.h"
#include "../common/rfid2/rfid2.h"
#include <apps/common/key_manager/key_manager.h>
#include <hal/hal.h>
#include <mooncake.h>
#include <memory>
#include <string>

/**
 * NFC / RFID card reader for the M5Stack Unit RFID2 (WS1850S) on Grove PORT.A.
 * Bring an NTAG / MIFARE Ultralight card near the unit: the app reads the UID,
 * the chip version (GET_VERSION), the whole memory and any NDEF message, and
 * shows everything on four pages (card, info, NDEF data, memory dump).
 * Swipe left/right (or press A/B) to change page, swipe up/down to scroll.
 */
class AppNfc : public mooncake::AppAbility {
public:
    AppNfc();

    void onCreate() override;
    void onOpen() override;
    void onRunning() override;
    void onClose() override;

private:
    void on_new_card(const uint8_t* uid, int len);
    void read_card();
    int dump_memory(int known_pages);
    bool reselect_card();
    void build_info();
    void parse_ndef();
    void build_chip_lines();
    void build_map_lines();
    void build_ndef_raw_lines();
    void extra_line(view::NfcExtraLine* arr, int& count, const char* text, uint8_t style = 0);

    void ndef_message(int off, int len, int depth);
    void ndef_record(uint8_t tnf, int type_off, int type_len, int payload_off, int plen,
                     int depth);

    void add_info(const char* label, const char* value, uint8_t style = 0);
    void add_line(const char* text, uint8_t style = 0);
    void append_text(const uint8_t* data, int len, uint8_t style);
    void add_hex(const uint8_t* data, int len);

    void change_page(int dir);
    void scroll_page(int dir);
    void save_note();
    std::string build_note_text();
    void bump() { _scene.stamp = _scene.stamp + 1; }

    std::unique_ptr<input::KeyManager> _key_manager;
    std::unique_ptr<view::NfcView> _view;
    std::unique_ptr<Rfid2> _rfid;
    view::NfcScene _scene;

    uint8_t _last_uid[10] = {};
    int _last_len         = 0;
    bool _card_present    = false;
    int _miss_count       = 0;
    bool _sensor_ok       = false;
    uint32_t _last_poll   = 0;
    uint32_t _last_ui     = 0;

    uint8_t _ver[8]       = {};
    bool _has_ver         = false;
    bool _has_cnt         = false;
    uint32_t _cnt_value   = 0;
    bool _has_sig         = false;
    bool _sig_bad         = false;
    uint8_t _sig[32]      = {};
    int _pages_total      = 0;
    int _user_bytes       = 0;
    bool _cc_valid        = false;
    int _cc_ndef_bytes    = 0;

    bool _ndef_found     = false;
    int _ndef_tlv_len    = 0;
    int _ndef_records    = 0;
    int _ndef_used_bytes = 0;

    Hal::ButtonConfig _btn_cfg_backup{};
    bool _btn_cfg_saved = false;

    bool _wifi_on          = false;
};
