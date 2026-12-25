/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "app_nfc.h"
#include <icon_nfc.h>
#include <hal/hal.h>
#include <mooncake_log.h>
#include <apps/common/audio/audio.h>
#include <apps/common/mcui_text.h>
#include "notes_ap.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

using namespace mooncake;

namespace {

constexpr const char* kHexDigit = "0123456789ABCDEF";

// NDEF URI record prefix table (NFC Forum RTD URI abbreviated prefixes).
constexpr const char* kUriPrefix[] = {
    "",              // 0x00
    "http://www.",   // 0x01
    "https://www.",  // 0x02
    "http://",       // 0x03
    "https://",      // 0x04
    "tel:",          // 0x05
    "mailto:",       // 0x06
    "ftp://",        // 0x07
    "ftp://ftp.",    // 0x08
    "ftps://",       // 0x09
    "sftp://",       // 0x0A
    "smb://",        // 0x0B
    "nfs://",        // 0x0C
    "dav://",        // 0x0D
    "news:",         // 0x0E
    "telnet://",     // 0x0F
    "imap:",         // 0x10
    "rtsp://",       // 0x11
    "urn:",          // 0x12
    "pop:",          // 0x13
    "sip:",          // 0x14
    "sips:",         // 0x15
    "tftp:",         // 0x16
    "btspp://",      // 0x17
    "btl2cap://",    // 0x18
    "btgoep://",     // 0x19
    "tcpobex://",    // 0x1A
    "irdaobex://",   // 0x1B
    "file://",       // 0x1C
    "urn:epc:id:",   // 0x1D
    "urn:epc:tag:",  // 0x1E
    "urn:epc:pat:",  // 0x1F
    "urn:epc:raw:",  // 0x20
    "urn:epc:",      // 0x21
    "urn:nfc:",      // 0x22
};

// Big-endian UID bytes -> decimal string (any length up to 10 bytes).
void uid_to_decimal(const uint8_t* uid, int len, char* out, int cap)
{
    if (cap < 2 || len <= 0 || len > 10) {
        if (cap > 0) out[0] = '\0';
        return;
    }
    uint8_t work[10] = {};
    std::memcpy(work, uid, size_t(len));

    bool all_zero = true;
    for (int i = 0; i < len; ++i) {
        if (work[i] != 0) all_zero = false;
    }

    char rev[40];
    int n = 0;
    if (all_zero) {
        rev[n++] = '0';
    } else {
        while (true) {
            int rem = 0;
            bool nz = false;
            for (int i = 0; i < len; ++i) {
                const int cur = rem * 256 + int(work[i]);
                work[i]       = uint8_t(cur / 10);
                rem           = cur % 10;
                if (work[i] != 0) nz = true;
            }
            rev[n++] = char('0' + rem);
            if (!nz || n >= int(sizeof(rev))) break;
        }
    }

    const int olen = std::min(n, cap - 1);
    for (int i = 0; i < olen; ++i) {
        out[i] = rev[n - 1 - i];
    }
    out[olen] = '\0';
}

void spaced_hex(const uint8_t* d, int len, char* out, int cap)
{
    if (cap < 2) return;
    int pos = 0;
    for (int i = 0; i < len && pos + 3 < cap; ++i) {
        if (i > 0) out[pos++] = ' ';
        out[pos++] = kHexDigit[d[i] >> 4];
        out[pos++] = kHexDigit[d[i] & 0x0F];
    }
    out[pos] = '\0';
}

}  // namespace

AppNfc::AppNfc()
{
    setAppInfo().name = "NFC Card";
    setAppInfo().icon = const_cast<mcui::render::SurfaceView*>(&stopwatch_assets::icon_nfc);
}

void AppNfc::onCreate()
{
    mclog::tagInfo(getAppInfo().name, "on create");
}

void AppNfc::onOpen()
{
    mclog::tagInfo(getAppInfo().name, "on open");

    // Silence the HAL's global physical-button click sound while this app is open.
    _btn_cfg_backup = GetHAL().getButtonConfig();
    {
        auto cfg       = _btn_cfg_backup;
        cfg.sfxEnabled = false;
        GetHAL().setButtonConfig(cfg, false);
    }
    _btn_cfg_saved = true;

    _key_manager = std::make_unique<input::KeyManager>();
    _view        = std::make_unique<view::NfcView>();
    _rfid        = std::make_unique<Rfid2>();

    _scene           = {};
    _scene.stamp     = 1;
    _scene.page      = view::NfcPageCard;
    _last_len        = 0;
    _card_present    = false;
    _miss_count      = 0;
    _last_poll       = 0;
    _last_ui         = 0;
    _has_ver         = false;
    _pages_total     = 0;
    _user_bytes      = 0;
    _cc_valid        = false;
    _cc_ndef_bytes   = 0;
    _ndef_found      = false;
    _ndef_tlv_len    = 0;
    _ndef_records    = 0;
    _ndef_used_bytes = 0;
    _has_cnt         = false;
    _cnt_value       = 0;
    _has_sig         = false;
    _sig_bad         = false;
    _wifi_on         = false;
    _sensor_ok       = _rfid->begin();
    _scene.sensor_ok = _sensor_ok;
    _scene.present   = false;
    _scene.has_card  = false;

    if (!_sensor_ok) {
        mclog::tagError(getAppInfo().name, "RFID2 not ready");
    }
}

void AppNfc::add_info(const char* label, const char* value, uint8_t style)
{
    if (_scene.info_count >= view::NfcMaxInfoRows) return;
    auto& r = _scene.info[_scene.info_count];
    std::snprintf(r.label, sizeof(r.label), "%.11s", label);
    std::snprintf(r.value, sizeof(r.value), "%.23s", value);
    r.style = style;
    ++_scene.info_count;
}

void AppNfc::add_line(const char* text, uint8_t style)
{
    if (_scene.ndef_count >= view::NfcMaxNdefLines) return;
    auto& l = _scene.ndef[_scene.ndef_count];
    std::snprintf(l.text, sizeof(l.text), "%.23s", text);
    l.style = style;
    ++_scene.ndef_count;
}

void AppNfc::append_text(const uint8_t* data, int len, uint8_t style)
{
    char buf[420];
    int n = 0;
    for (int i = 0; i < len && n < int(sizeof(buf)) - 1; ++i) {
        const uint8_t c = data[i];
        if (c == '\r') continue;
        if (c == '\n' || c == '\t') {
            buf[n++] = ' ';
            continue;
        }
        buf[n++] = (c >= 0x20 && c < 0x7F) ? char(c) : '?';
    }
    buf[n] = '\0';
    if (n == 0) {
        add_line("empty text", 1);
        return;
    }
    char lines[32][24];
    const int count = mcui_text::wrap_lines(buf, UiMontserrat24, 340, 23, lines, 32);
    for (int i = 0; i < count; ++i) {
        add_line(lines[i], style);
    }
}

void AppNfc::add_hex(const uint8_t* data, int len)
{
    const int n = std::min(len, 96);
    for (int s = 0; s < n; s += 8) {
        char line[24];
        int pos = 0;
        for (int j = 0; j < 8 && s + j < n; ++j) {
            if (j > 0) line[pos++] = ' ';
            line[pos++] = kHexDigit[data[s + j] >> 4];
            line[pos++] = kHexDigit[data[s + j] & 0x0F];
        }
        line[pos] = '\0';
        add_line(line, 1);
    }
}

int AppNfc::dump_memory(int known_pages)
{
    const int limit = known_pages > 0 ? known_pages : 40;
    int p           = 0;
    int highest     = -1;
    int consec_fail = 0;
    int first_fail  = -1;
    while (p < limit && p < view::NfcMaxPages) {
        uint8_t buf[16] = {};
        if (_rfid && _rfid->read_pages(uint8_t(p), buf)) {
            std::memcpy(_scene.mem + p * 4, buf, 16);
            for (int i = 0; i < 4; ++i) {
                const int pg = p + i;
                if (pg < limit && pg < view::NfcMaxPages) {
                    _scene.ok[pg] = 1;
                    highest       = pg;
                }
            }
            consec_fail = 0;
        } else {
            if (first_fail < 0) first_fail = p;
            if (known_pages <= 0) break;
            if (++consec_fail >= 3) break;
        }
        p += 4;
    }
    if (first_fail >= 0) {
        mclog::tagWarn(getAppInfo().name, "dump read failed first at page {}", first_fail);
    }
    return highest + 1;
}

bool AppNfc::reselect_card()
{
    if (!_rfid) return false;
    _rfid->halt();
    vTaskDelay(pdMS_TO_TICKS(5));
    uint8_t uid[10] = {};
    int len         = 0;
    return _rfid->detect(uid, len) && len == _last_len &&
           std::memcmp(uid, _last_uid, size_t(len)) == 0;
}

void AppNfc::read_card()
{
    _has_ver = _rfid && _rfid->get_version(_ver);
    _has_cnt = false;
    _cnt_value = 0;
    _has_sig = false;

    const char* chip = nullptr;
    int pages        = 0;
    int user         = 0;

    if (_has_ver && _ver[0] == 0x00 && _ver[7] == 0x03) {
        if (_ver[2] == 0x04) {  // NTAG
            if (_ver[6] == 0x0F) {
                chip  = "NXP NTAG213";
                pages = 45;
                user  = 144;
            } else if (_ver[6] == 0x11) {
                chip  = "NXP NTAG215";
                pages = 135;
                user  = 504;
            } else if (_ver[6] == 0x13) {
                chip  = "NXP NTAG216";
                pages = 231;
                user  = 888;
            } else {
                chip = "NXP NTAG 21x";
            }
        } else if (_ver[2] == 0x03) {  // MIFARE Ultralight
            if (_ver[6] == 0x0B) {
                chip  = "NXP Ultralight EV1 48";
                pages = 20;
                user  = 48;
            } else if (_ver[6] == 0x0E) {
                chip  = "NXP Ultralight EV1 128";
                pages = 41;
                user  = 128;
            } else {
                chip = "NXP Ultralight";
            }
        } else if (_ver[2] == 0x02) {
            chip = "NXP MIFARE Plus";
        }
    }

    const uint8_t sak = _rfid ? _rfid->sak() : 0;
    bool try_dump     = true;
    if (chip == nullptr) {
        switch (sak) {
            case 0x00:
                chip = "NXP NTAG/Ultralight";
                break;
            case 0x08:
                chip     = "NXP MIFARE Classic 1K";
                try_dump = false;
                break;
            case 0x18:
                chip     = "NXP MIFARE Classic 4K";
                try_dump = false;
                break;
            case 0x09:
                chip     = "NXP MIFARE Mini";
                try_dump = false;
                break;
            case 0x20:
                chip     = "NXP MIFARE DESFire";
                try_dump = false;
                break;
            case 0x28:
                chip     = "NXP SmartMX / JCOP";
                try_dump = false;
                break;
            case 0x38:
                chip     = "NXP MIFARE Plus SL1";
                try_dump = false;
                break;
            case 0x40:
                chip     = "ISO14443-4 card";
                try_dump = false;
                break;
            default:
                chip     = "ISO14443A card";
                try_dump = false;
                break;
        }
    }
    std::snprintf(_scene.chip, sizeof(_scene.chip), "%s", chip);
    _pages_total = pages;
    _user_bytes  = user;

    std::snprintf(_scene.dump_note, sizeof(_scene.dump_note), "%s",
                  try_dump ? "no answer from memory" : "needs password or key");

    int dumped = 0;
    if (try_dump) dumped = dump_memory(pages);
    if (try_dump && dumped <= 0) {
        // GET_VERSION (or a NAK from an optional command) can leave some chips unresponsive:
        // halt + wake the card again and retry the dump once.
        if (reselect_card()) dumped = dump_memory(pages);
    }
    _scene.dump_pages = dumped;
    mclog::tagInfo(getAppInfo().name, "dump {} of {} pages", dumped, pages);

    _cc_valid = (dumped > 3) && (_scene.ok[3] != 0) && (_scene.mem[12] == 0xE1);
    _cc_ndef_bytes = _cc_valid ? int(_scene.mem[14]) * 8 : 0;

    if (_pages_total <= 0 && dumped > 0) {
        _pages_total = dumped;
    }

    if (_user_bytes > 0 && _pages_total > 0) {
        char b[64];
        std::snprintf(b, sizeof(b), "%d B user / %d B total", _user_bytes, _pages_total * 4);
        std::snprintf(_scene.cap, sizeof(_scene.cap), "%.31s", b);
    } else if (_pages_total > 0) {
        char b[64];
        std::snprintf(b, sizeof(b), "%d pages / %d B", _pages_total, _pages_total * 4);
        std::snprintf(_scene.cap, sizeof(_scene.cap), "%.31s", b);
    } else if (dumped > 0) {
        char b[64];
        std::snprintf(b, sizeof(b), "%d bytes read", dumped * 4);
        std::snprintf(_scene.cap, sizeof(_scene.cap), "%.31s", b);
    } else {
        _scene.cap[0] = '\0';
    }

    // Optional NTAG21x extras: read AFTER the dump so they can never disturb the memory read.
    if (_has_ver && _rfid) {
        _has_cnt = _rfid->read_cnt(_cnt_value);
        if (!_has_cnt) {
            // NAK/timeout can leave the card idle: wake it again before the next command.
            reselect_card();
        }
        _has_sig = _rfid->read_sig(_sig);
    }
    _sig_bad = false;
    if (_has_sig && _scene.dump_pages >= 4) {
        // Some clone chips answer READ_SIG with the first 4 memory pages doubled - reject that echo.
        bool echo = true;
        for (int i = 0; i < 16; ++i) {
            if (_sig[i] != _scene.mem[i] || _sig[16 + i] != _scene.mem[i]) {
                echo = false;
                break;
            }
        }
        if (echo) {
            _has_sig = false;
            _sig_bad = true;
        }
    }
    mclog::tagInfo(getAppInfo().name, "extras cnt {} sig {}", _has_cnt ? long(_cnt_value) : -1L,
                   _has_sig ? "ok" : (_sig_bad ? "invalid" : "none"));

    parse_ndef();
    build_chip_lines();
    build_map_lines();
    build_ndef_raw_lines();
    build_info();

    mclog::tagInfo(getAppInfo().name, "ver {} chip {} dumped {}p cc {} ndef {}B cnt {} sig {}",
                   _has_ver ? "ok" : "none", _scene.chip, dumped, _cc_valid ? "yes" : "no",
                   _ndef_tlv_len, _has_cnt ? long(_cnt_value) : -1L, _has_sig ? "ok" : "none");
}

void AppNfc::parse_ndef()
{
    _scene.ndef_count = 0;
    _ndef_found       = false;
    _ndef_tlv_len     = 0;
    _ndef_records     = 0;
    _ndef_used_bytes  = 0;

    if (_scene.dump_pages <= 0) {
        add_line(_scene.dump_note, 1);
        return;
    }

    const int avail = std::min(_scene.dump_pages * 4, view::NfcMaxPages * 4);
    int user_end    = avail;
    if (_user_bytes > 0) user_end = std::min(avail, 16 + _user_bytes);
    if (user_end <= 16) {
        add_line("no user memory", 1);
        return;
    }

    // Type-2 tag TLV area starts at page 4 (byte 16).
    const uint8_t* m = _scene.mem;
    int i            = 16;
    int off          = -1;
    int len          = 0;
    while (i < user_end) {
        const uint8_t t = m[i++];
        if (t == 0x00) continue;
        if (t == 0xFE) break;
        if (i >= user_end) break;
        int ll = m[i++];
        if (ll == 0xFF) {
            if (i + 2 > user_end) break;
            ll = (int(m[i]) << 8) | int(m[i + 1]);
            i += 2;
        }
        if (i + ll > user_end) {
            ll = user_end - i;  // truncated TLV
        }
        if (t == 0x03 && off < 0) {
            off = i;
            len = ll;
            break;
        }
        i += ll;
    }

    if (off < 0 || len <= 0) {
        add_line("no NDEF message", 1);
        return;
    }
    _ndef_found  = true;
    _ndef_tlv_len = len;
    _ndef_used_bytes = len + 3;  // T, L, terminator

    ndef_message(off, len, 0);

    if (_scene.ndef_count == 0) {
        add_line("empty NDEF message", 1);
    }
}

void AppNfc::ndef_message(int off, int len, int depth)
{
    if (depth > 2) return;
    const int end = std::min(off + len, view::NfcMaxPages * 4);
    int p         = off;
    while (p + 2 <= end) {
        const uint8_t hdr = _scene.mem[p++];
        const uint8_t tnf = hdr & 0x07;
        const bool sr     = (hdr & 0x10) != 0;
        const bool il     = (hdr & 0x08) != 0;
        const int type_len = _scene.mem[p++];
        int plen           = 0;
        if (sr) {
            if (p >= end) break;
            plen = _scene.mem[p++];
        } else {
            if (p + 4 > end) break;
            const uint32_t v = (uint32_t(_scene.mem[p]) << 24) |
                               (uint32_t(_scene.mem[p + 1]) << 16) |
                               (uint32_t(_scene.mem[p + 2]) << 8) | uint32_t(_scene.mem[p + 3]);
            p += 4;
            plen = (v > 999u) ? 999 : int(v);
        }
        int ilen = 0;
        if (il) {
            if (p >= end) break;
            ilen = _scene.mem[p++];
        }
        if (type_len > 64) break;
        const int type_off = p;
        p += type_len + ilen;
        if (p > end) break;
        const int payload_off = p;
        if (payload_off + plen > end) plen = end - payload_off;
        if (plen < 0) break;
        p = payload_off + plen;
        ndef_record(tnf, type_off, type_len, payload_off, plen, depth);
    }
}

void AppNfc::ndef_record(uint8_t tnf, int type_off, int type_len, int payload_off, int plen,
                         int depth)
{
    const uint8_t* m = _scene.mem;
    if (depth == 0) ++_ndef_records;
    if (_ndef_records > 24) return;

    const auto type_is = [&](const char* s) {
        const int n = int(std::strlen(s));
        return type_len == n && std::memcmp(m + type_off, s, size_t(n)) == 0;
    };

    char head[64];

    switch (tnf) {
        case 0x00:
            add_line("empty record", 1);
            break;

        case 0x01:  // NFC Forum well-known type
            if (type_is("T")) {
                if (plen < 1) {
                    add_line("text record - empty", 1);
                    return;
                }
                const uint8_t status = m[payload_off];
                const int lang_len   = status & 0x3F;
                if (1 + lang_len > plen) {
                    add_line("text record", 2);
                    return;
                }
                if (lang_len > 0 && lang_len < 16) {
                    char lang[16];
                    int ln = 0;
                    for (int i = 0; i < lang_len; ++i) {
                        const uint8_t c = m[payload_off + 1 + i];
                        lang[ln++]      = (c >= 0x20 && c < 0x7F) ? char(c) : '?';
                    }
                    lang[ln] = '\0';
                    std::snprintf(head, sizeof(head), "text %.12s", lang);
                } else {
                    std::snprintf(head, sizeof(head), "%s", "text record");
                }
                add_line(head, 2);
                const int txt_off = payload_off + 1 + lang_len;
                const int txt_len = plen - 1 - lang_len;
                append_text(m + txt_off, txt_len, 0);
            } else if (type_is("U")) {
                if (plen < 1) {
                    add_line("URI record - empty", 1);
                    return;
                }
                add_line("URI", 2);
                char url[220];
                const uint8_t pre = m[payload_off];
                const char* prefix =
                    (pre < uint8_t(sizeof(kUriPrefix) / sizeof(kUriPrefix[0]))) ? kUriPrefix[pre]
                                                                                : "";
                int u = std::snprintf(url, sizeof(url), "%s", prefix);
                for (int i = 1; i < plen && u < int(sizeof(url)) - 1; ++i) {
                    const uint8_t c = m[payload_off + i];
                    url[u++]        = (c >= 0x20 && c < 0x7F) ? char(c) : '?';
                }
                if (u >= int(sizeof(url)) - 1) u = int(sizeof(url)) - 1;
                url[u] = '\0';
                // append_text takes uint8_t data + len
                append_text(reinterpret_cast<const uint8_t*>(url), u, 0);
            } else if (type_is("Sp")) {
                add_line("smart poster", 2);
                ndef_message(payload_off, plen, depth + 1);
            } else {
                std::snprintf(head, sizeof(head), "NFC type %.2s", (const char*)(m + type_off));
                add_line(head, 2);
                add_hex(m + payload_off, plen);
            }
            break;

        case 0x02: {  // media type (MIME)
            std::snprintf(head, sizeof(head), "mime %.20s", (const char*)(m + type_off));
            add_line(head, 2);
            if (type_len >= 5 && std::memcmp(m + type_off, "text/", 5) == 0) {
                append_text(m + payload_off, plen, 0);
            } else {
                add_hex(m + payload_off, plen);
            }
            break;
        }

        case 0x03:  // absolute URI
            add_line("URI - absolute", 2);
            append_text(m + payload_off, plen, 0);
            break;

        case 0x04:  // NFC Forum external type
            std::snprintf(head, sizeof(head), "ext %.20s", (const char*)(m + type_off));
            add_line(head, 2);
            append_text(m + payload_off, plen, 0);
            break;

        case 0x05:
            add_line("unknown record", 2);
            add_hex(m + payload_off, plen);
            break;

        case 0x06:
            add_line("unchanged record", 1);
            break;

        default:
            add_line("reserved record", 1);
            break;
    }
}

void AppNfc::extra_line(view::NfcExtraLine* arr, int& count, const char* text, uint8_t style)
{
    if (count >= view::NfcMaxExtraLines) return;
    std::snprintf(arr[count].text, sizeof(arr[count].text), "%.23s", text);
    arr[count].style = style;
    ++count;
}

void AppNfc::build_chip_lines()
{
    _scene.chip_count = 0;
    const uint8_t* m  = _scene.mem;
    const auto okp    = [&](int p) {
        return p >= 0 && p < view::NfcMaxPages && _scene.ok[p] != 0;
    };
    const auto add = [&](const char* t, uint8_t st = 0) {
        extra_line(_scene.chipl, _scene.chip_count, t, st);
    };
    char b[64];

    add("UID breakdown", 2);
    if (okp(0)) {
        std::snprintf(b, sizeof(b), "id %02X %s", unsigned(m[0]), m[0] == 0x04 ? "NXP" : "?");
        add(b, 0);
        if (_last_len >= 4 && m[3] == uint8_t(_last_uid[0] ^ _last_uid[1] ^ _last_uid[2])) {
            std::snprintf(b, sizeof(b), "BCC0 %02X ok", unsigned(m[3]));
            add(b, 0);
        } else if (_last_len >= 4) {
            std::snprintf(b, sizeof(b), "BCC0 %02X BAD", unsigned(m[3]));
            add(b, 4);
        }
        if (_last_len == 7 && okp(2)) {
            const uint8_t x = uint8_t(_last_uid[3] ^ _last_uid[4] ^ _last_uid[5] ^ _last_uid[6]);
            if (m[8] == x) {
                std::snprintf(b, sizeof(b), "BCC1 %02X ok", unsigned(m[8]));
                add(b, 0);
            } else {
                std::snprintf(b, sizeof(b), "BCC1 %02X BAD", unsigned(m[8]));
                add(b, 4);
            }
            std::snprintf(b, sizeof(b), "internal %02X", unsigned(m[9]));
            add(b, 0);
        }
    }
    std::snprintf(b, sizeof(b), "ATQA %04X", unsigned(_rfid ? _rfid->atqa() : 0));
    add(b, 0);
    {
        const uint8_t sak = _rfid ? _rfid->sak() : 0;
        std::snprintf(b, sizeof(b), "SAK %02X %s", unsigned(sak), (sak & 0x04) ? "cascade" : "uid done");
        add(b, 0);
    }

    if (_has_ver) {
        add("Version GET_VERSION", 2);
        spaced_hex(_ver, 8, b, sizeof(b));
        add(b, 0);
        std::snprintf(b, sizeof(b), "vendor %02X %s", unsigned(_ver[1]), _ver[1] == 0x04 ? "NXP" : "?");
        add(b, 0);
        const char* type = "other";
        if (_ver[2] == 0x04) type = "NTAG";
        else if (_ver[2] == 0x03) type = "Ultralight";
        else if (_ver[2] == 0x02) type = "MIFARE Plus";
        std::snprintf(b, sizeof(b), "type %02X %s", unsigned(_ver[2]), type);
        add(b, 0);
        std::snprintf(b, sizeof(b), "sub %02X %s", unsigned(_ver[3]), _ver[3] == 0x02 ? "50 pF" : "?");
        add(b, 0);
        std::snprintf(b, sizeof(b), "rev %u.%u", unsigned(_ver[4]), unsigned(_ver[5]));
        add(b, 0);
        if (_user_bytes > 0) {
            std::snprintf(b, sizeof(b), "storage %02X %d B", unsigned(_ver[6]), _user_bytes);
        } else {
            std::snprintf(b, sizeof(b), "storage %02X", unsigned(_ver[6]));
        }
        add(b, 0);
        std::snprintf(b, sizeof(b), "proto %02X %s", unsigned(_ver[7]), _ver[7] == 0x03 ? "14443-3" : "?");
        add(b, 0);
    } else {
        add("Version", 2);
        add("no GET_VERSION answer", 1);
    }

    add("NFC features", 2);
    if (_has_cnt) {
        std::snprintf(b, sizeof(b), "counter %lu", static_cast<unsigned long>(_cnt_value));
        add(b, 3);
    } else {
        add("counter off", 1);
    }
    if (_has_sig) {
        add("sig 32 B read", 0);
    } else if (_sig_bad) {
        add("sig invalid response", 4);
    } else {
        add("sig none", 1);
    }

    bool any_lock = false;
    if (okp(2) && (m[10] | m[11])) any_lock = true;
    int cfg_base = -1;
    if (_pages_total == 45 || _pages_total == 135 || _pages_total == 231) cfg_base = _pages_total - 5;
    if (cfg_base >= 0 && okp(cfg_base) &&
        (m[cfg_base * 4] | m[cfg_base * 4 + 1] | m[cfg_base * 4 + 2])) {
        any_lock = true;
    }
    add(any_lock ? "locks SET" : "locks none", any_lock ? 4 : 1);
}

void AppNfc::build_map_lines()
{
    _scene.map_count = 0;
    const auto add   = [&](const char* t, uint8_t st = 0) {
        extra_line(_scene.mmap, _scene.map_count, t, st);
    };
    char b[64];

    add("Memory map", 2);
    if (_scene.dump_pages <= 0) {
        add("no memory read", 1);
        return;
    }
    const uint8_t* m = _scene.mem;
    const auto okp   = [&](int p) {
        return p >= 0 && p < view::NfcMaxPages && _scene.ok[p] != 0;
    };
    const int pages = _pages_total > 0 ? _pages_total : _scene.dump_pages;

    add("000-002 hdr/lock  12 B", 0);
    if (okp(3)) {
        char hx[24];
        spaced_hex(m + 12, 4, hx, sizeof(hx));
        std::snprintf(b, sizeof(b), "003 CC  %s", hx);
        add(b, 0);
    }

    int cfg_base = -1;
    if (pages == 45 || pages == 135 || pages == 231) cfg_base = pages - 5;
    const int user_last  = cfg_base >= 0 ? (cfg_base - 1) : (pages - 1);
    const int user_bytes = _user_bytes > 0 ? _user_bytes : (user_last - 3) * 4;
    if (user_last >= 4 && user_bytes > 0) {
        std::snprintf(b, sizeof(b), "%03d-%03d user  %5d B", 4, user_last, user_bytes);
        add(b, 0);
    }
    if (_ndef_found) {
        std::snprintf(b, sizeof(b), "  NDEF TLV   %5d B", _ndef_tlv_len);
        add(b, 3);
        if (_cc_valid) {
            const int fb = std::max(0, _cc_ndef_bytes - _ndef_used_bytes);
            std::snprintf(b, sizeof(b), "  NDEF free  %5d B", fb);
            add(b, 0);
        }
    } else {
        add("  NDEF none", 1);
    }

    if (cfg_base >= 0) {
        if (okp(cfg_base)) {
            std::snprintf(b, sizeof(b), "%03d DLock %02X %02X %02X", cfg_base, m[cfg_base * 4],
                          m[cfg_base * 4 + 1], m[cfg_base * 4 + 2]);
            add(b, 0);
        }
        if (okp(cfg_base + 1)) {
            std::snprintf(b, sizeof(b), "%03d CFG0  %02X %02X %02X %02X", cfg_base + 1,
                          m[(cfg_base + 1) * 4], m[(cfg_base + 1) * 4 + 1],
                          m[(cfg_base + 1) * 4 + 2], m[(cfg_base + 1) * 4 + 3]);
            add(b, 0);
        }
        if (okp(cfg_base + 2)) {
            std::snprintf(b, sizeof(b), "%03d CFG1  %02X %02X %02X %02X", cfg_base + 2,
                          m[(cfg_base + 2) * 4], m[(cfg_base + 2) * 4 + 1],
                          m[(cfg_base + 2) * 4 + 2], m[(cfg_base + 2) * 4 + 3]);
            add(b, 0);
        }
        std::snprintf(b, sizeof(b), "%03d PWD   hidden", cfg_base + 3);
        add(b, 1);
        std::snprintf(b, sizeof(b), "%03d PACK  hidden", cfg_base + 4);
        add(b, 1);
    }
}

void AppNfc::build_ndef_raw_lines()
{
    _scene.raw_count = 0;
    const uint8_t* m = _scene.mem;
    const auto add   = [&](const char* t, uint8_t st = 0) {
        extra_line(_scene.rawn, _scene.raw_count, t, st);
    };
    char b[64];

    add("TLV area at byte 016", 2);
    if (_scene.dump_pages <= 0) {
        add("no memory read", 1);
        return;
    }
    const int avail = std::min(_scene.dump_pages * 4, view::NfcMaxPages * 4);
    int user_end    = avail;
    if (_user_bytes > 0) user_end = std::min(avail, 16 + _user_bytes);
    if (user_end <= 16) {
        add("no user memory", 1);
        return;
    }

    int i         = 16;
    int ndef_off  = -1;
    int ndef_len  = 0;
    int tlv_count = 0;
    while (i < user_end && tlv_count < 8) {
        const uint8_t t = m[i++];
        if (t == 0x00) {
            add("TLV 00 NULL", 1);
            continue;
        }
        if (t == 0xFE) {
            add("TLV FE end", 1);
            break;
        }
        if (i >= user_end) break;
        int ll = m[i++];
        if (ll == 0xFF) {
            if (i + 2 > user_end) break;
            ll = (int(m[i]) << 8) | int(m[i + 1]);
            i += 2;
        }
        if (i + ll > user_end) ll = user_end - i;
        ++tlv_count;
        if (t == 0x03) {
            std::snprintf(b, sizeof(b), "TLV 03 NDEF %d B", ll);
            add(b, 3);
            if (ndef_off < 0) {
                ndef_off = i;
                ndef_len = ll;
            }
        } else if (t == 0x01) {
            std::snprintf(b, sizeof(b), "TLV 01 lock %d B", ll);
            add(b, 0);
        } else if (t == 0x02) {
            std::snprintf(b, sizeof(b), "TLV 02 memctl %d B", ll);
            add(b, 0);
        } else if (t == 0xFD) {
            std::snprintf(b, sizeof(b), "TLV FD prop %d B", ll);
            add(b, 0);
        } else {
            std::snprintf(b, sizeof(b), "TLV %02X len %d B", unsigned(t), ll);
            add(b, 0);
        }
        i += ll;
    }

    if (ndef_off >= 0 && ndef_len > 0) {
        add("NDEF records", 2);
        int p = ndef_off;
        const int end = std::min(ndef_off + ndef_len, avail);
        int idx       = 0;
        while (p + 2 <= end && idx < 6) {
            const uint8_t hdr = m[p++];
            const bool sr     = (hdr & 0x10) != 0;
            const bool il     = (hdr & 0x08) != 0;
            ++idx;
            std::snprintf(b, sizeof(b), "rec %d hdr %02X", idx, unsigned(hdr));
            add(b, 0);

            // Flags present in the header byte.
            char fl[24];
            int fp = 0;
            fl[0]  = '\0';
            const auto app_flag = [&](bool on, const char* nm) {
                if (!on) return;
                if (fp > 0 && fp < 22) fl[fp++] = ' ';
                for (const char* q = nm; *q != '\0' && fp < 22; ++q) fl[fp++] = *q;
                fl[fp] = '\0';
            };
            app_flag(hdr & 0x80, "MB");
            app_flag(hdr & 0x40, "ME");
            app_flag(hdr & 0x20, "CF");
            app_flag(hdr & 0x10, "SR");
            app_flag(hdr & 0x08, "IL");
            if (fp == 0) std::snprintf(fl, sizeof(fl), "flags none");
            add(fl, 1);
            std::snprintf(b, sizeof(b), "TNF %u", unsigned(hdr & 0x07));
            add(b, 0);

            if (p >= end) break;
            const int type_len = m[p++];
            int plen           = 0;
            if (sr) {
                if (p >= end) break;
                plen = m[p++];
            } else {
                if (p + 4 > end) break;
                plen = (int(m[p]) << 24) | (int(m[p + 1]) << 16) | (int(m[p + 2]) << 8) |
                       int(m[p + 3]);
                p += 4;
                if (plen < 0 || plen > 4096) plen = 0;
            }
            int ilen = 0;
            if (il) {
                if (p >= end) break;
                ilen = m[p++];
            }
            const int type_off = p;
            if (type_off + type_len > end) break;

            char tb[24];
            int tp = 0;
            for (int k = 0; k < type_len && k < 12 && tp < 20; ++k) {
                const uint8_t ch = m[type_off + k];
                tb[tp++]         = (ch >= 0x20 && ch < 0x7F) ? char(ch) : '?';
            }
            tb[tp] = '\0';
            if (type_len > 0) {
                std::snprintf(b, sizeof(b), "type %s %d B", tb, type_len);
            } else {
                std::snprintf(b, sizeof(b), "type none");
            }
            add(b, 0);
            if (ilen > 0) {
                std::snprintf(b, sizeof(b), "id len %d B", ilen);
                add(b, 1);
            }

            p = type_off + type_len + ilen;
            if (p > end) break;
            if (plen > end - p) plen = end - p;
            if (plen < 0) plen = 0;
            std::snprintf(b, sizeof(b), "payload %d B", plen);
            add(b, 0);
            p += plen;
        }
    } else {
        add("no NDEF message", 1);
    }

    // Raw TLV bytes (from byte 16 up to the end of the TLV area).
    add("raw TLV bytes", 2);
    int raw_end = user_end;
    if (ndef_off >= 0) raw_end = std::min(user_end, ndef_off + ndef_len + 1);
    const int raw_len = std::min(raw_end - 16, 96);
    static const char kHex[] = "0123456789ABCDEF";
    for (int s = 0; s < raw_len; s += 6) {
        char line[24];
        int pos = std::snprintf(line, sizeof(line), "%03d: ", 16 + s);
        for (int j = 0; j < 6 && s + j < raw_len; ++j) {
            if (j > 0) line[pos++] = ' ';
            const uint8_t v = m[16 + s + j];
            line[pos++]     = kHex[v >> 4];
            line[pos++]     = kHex[v & 0x0F];
        }
        line[pos] = '\0';
        add(line, 0);
    }
}

void AppNfc::build_info()
{
    char b[64];

    const char* chip = _scene.chip;
    if (std::strncmp(chip, "NXP ", 4) == 0) chip += 4;
    add_info("Chip", chip, 2);

    // UID in rows of up to 7 bytes (20 chars of hex).
    {
        int done   = 0;
        bool first = true;
        while (done < _last_len) {
            const int chunk = std::min(7, _last_len - done);
            spaced_hex(_last_uid + done, chunk, b, sizeof(b));
            add_info(first ? "UID" : "", b, 2);
            first = false;
            done += chunk;
        }
        if (_last_len > 0) {
            std::snprintf(b, sizeof(b), "%d bytes", _last_len);
            add_info("UID size", b, 1);
        }
    }

    {
        std::snprintf(b, sizeof(b), "%04X", unsigned(_rfid ? _rfid->atqa() : 0));
        add_info("ATQA", b, 0);
        std::snprintf(b, sizeof(b), "%02X", unsigned(_rfid ? _rfid->sak() : 0));
        add_info("SAK", b, 0);
    }

    if (_pages_total > 0) {
        std::snprintf(b, sizeof(b), "%d", _pages_total);
        add_info("Pages", b, 0);
        std::snprintf(b, sizeof(b), "%d B", _pages_total * 4);
        add_info("Total mem", b, 0);
    }
    if (_user_bytes > 0) {
        std::snprintf(b, sizeof(b), "%d B", _user_bytes);
        add_info("User mem", b, 0);
    }
    if (_cc_valid) {
        std::snprintf(b, sizeof(b), "%d B", _cc_ndef_bytes);
        add_info("NDEF cap", b, 0);
        if ((_scene.mem[15] & 0x0F) != 0) {
            char rb[32];
            spaced_hex(_scene.mem + 12, 4, rb, 16);
            std::strcat(rb, " RO");
            add_info("CC", rb, 4);
        } else {
            spaced_hex(_scene.mem + 12, 4, b, sizeof(b));
            add_info("CC", b, 0);
        }
    } else if (_scene.dump_pages > 3) {
        add_info("CC", "no NDEF CC", 1);
    }

    const uint8_t* m = _scene.mem;
    const auto okp   = [&](int p) {
        return p >= 0 && p < view::NfcMaxPages && _scene.ok[p] != 0;
    };

    // NTAG21x configuration pages (memory of 45 / 135 / 231 pages).
    int cfg_base = -1;
    if (_pages_total == 45 || _pages_total == 135 || _pages_total == 231) {
        cfg_base = _pages_total - 5;
    }
    const bool cfg_ok  = cfg_base >= 0 && okp(cfg_base + 1) && okp(cfg_base + 2);
    const uint8_t access0 = cfg_ok ? m[(cfg_base + 2) * 4 + 0] : uint8_t(0);
    const bool cnt_on     = (access0 & 0x10) != 0;

    if (_has_ver) {
        spaced_hex(_ver, 4, b, sizeof(b));
        add_info("Ver", b, 0);
        spaced_hex(_ver + 4, 4, b, sizeof(b));
        add_info("", b, 0);
        if (_has_cnt) {
            std::snprintf(b, sizeof(b), "%lu", static_cast<unsigned long>(_cnt_value));
            add_info("NFC cnt", b, 3);
        } else if (cfg_ok && !cnt_on) {
            add_info("NFC cnt", "off", 1);
        } else {
            add_info("NFC cnt", "not readable", 1);
        }
        if (_has_sig) {
            for (int i = 0; i < 4; ++i) {
                spaced_hex(_sig + i * 8, 8, b, sizeof(b));
                add_info(i == 0 ? "Sig" : "", b, 0);
            }
        } else if (_sig_bad) {
            add_info("Sig", "invalid response", 4);
        } else {
            add_info("Sig", "no signature", 1);
        }
    } else {
        add_info("Ver", "no answer", 1);
    }

    if (okp(2)) {
        spaced_hex(m + 10, 2, b, sizeof(b));
        add_info("Lock", b, 0);
    }

    if (cfg_ok) {
        if (okp(cfg_base)) {
            spaced_hex(m + cfg_base * 4, 3, b, sizeof(b));
            add_info("DLock", b, 0);
        }
        spaced_hex(m + (cfg_base + 1) * 4, 4, b, sizeof(b));
        add_info("CFG0", b, 0);
        spaced_hex(m + (cfg_base + 2) * 4, 4, b, sizeof(b));
        add_info("CFG1", b, 0);

        const uint8_t auth0  = m[(cfg_base + 1) * 4 + 3];
        const uint8_t access = m[(cfg_base + 2) * 4 + 0];
        std::snprintf(b, sizeof(b), "%02X", unsigned(auth0));
        add_info("AUTH0", b, auth0 != 0xFF ? 4 : 0);
        if (auth0 != 0xFF) {
            add_info("Protect", (access & 0x80) ? "read/write" : "write only", 3);
        } else {
            add_info("Protect", "off", 1);
        }
        add_info("CfgLock", (access & 0x40) ? "locked" : "open", (access & 0x40) ? 4 : 0);

        // Remaining config fields (CFG0 byte0: mirror conf/byte + strong modulation, ACCESS bits).
        const uint8_t cfg0_0   = m[(cfg_base + 1) * 4 + 0];
        const uint8_t mir_page = m[(cfg_base + 1) * 4 + 2];
        const uint8_t mir_conf = (cfg0_0 >> 6) & 0x03;
        const uint8_t mir_byte = (cfg0_0 >> 4) & 0x03;
        static const char* kMirror[] = {"off", "UID", "counter", "UID+cnt"};
        add_info("Mirror", kMirror[mir_conf], mir_conf != 0 ? 3 : 1);
        if (mir_conf != 0) {
            std::snprintf(b, sizeof(b), "page %02X", unsigned(mir_page));
            add_info("Mirr page", b, 0);
            std::snprintf(b, sizeof(b), "byte %u", unsigned(mir_byte));
            add_info("Mirr byte", b, 0);
        }
        add_info("Modul", (cfg0_0 & 0x08) ? "strong" : "normal", 0);
        add_info("Cnt en", (access & 0x10) ? "on" : "off", (access & 0x10) ? 3 : 1);
        add_info("Cnt prot", (access & 0x08) ? "on" : "off", (access & 0x08) ? 4 : 1);
        if ((access & 0x07) == 0) {
            add_info("AuthLim", "off", 1);
        } else {
            std::snprintf(b, sizeof(b), "%u tries", unsigned(access & 0x07));
            add_info("AuthLim", b, 0);
        }
    }

    if (_ndef_found) {
        std::snprintf(b, sizeof(b), "%d B  %d rec", _ndef_tlv_len, _ndef_records);
        add_info("NDEF", b, 3);
        if (_cc_valid && _cc_ndef_bytes > _ndef_used_bytes) {
            std::snprintf(b, sizeof(b), "%d B", _cc_ndef_bytes - _ndef_used_bytes);
            add_info("Free", b, 0);
        }
    } else if (_scene.dump_pages > 0) {
        add_info("NDEF", "none", 1);
    }
}

void AppNfc::save_note()
{
    if (!_scene.has_card) return;

    const std::string text = build_note_text();
    char uidhex[24];
    int p = 0;
    for (int i = 0; i < _last_len && p + 2 < int(sizeof(uidhex)); ++i) {
        uidhex[p++] = kHexDigit[_last_uid[i] >> 4];
        uidhex[p++] = kHexDigit[_last_uid[i] & 0x0F];
    }
    uidhex[p] = '\0';
    char name[48];
    std::snprintf(name, sizeof(name), "nfc_%s.txt", uidhex);

    const bool ok = nfc_notes::save_text(name, text);
    mclog::tagInfo(getAppInfo().name, "save note {} ({} bytes) {}", name, int(text.size()),
                   ok ? "ok" : "failed");

    if (ok) {
        if (!_wifi_on) {
            _wifi_on = nfc_notes::start();
            if (_wifi_on) {
                std::snprintf(_scene.foot, sizeof(_scene.foot), "%s", "M5NFC 192.168.4.1");
                _scene.foot_style = 2;
            } else {
                std::snprintf(_scene.foot, sizeof(_scene.foot), "%s", "wifi failed");
                _scene.foot_style = 5;
            }
        }
    } else if (!_wifi_on) {
        std::snprintf(_scene.foot, sizeof(_scene.foot), "%s", "save failed");
        _scene.foot_style = 5;
        audio::play_tone(440, 0.05f, 0.8f);
    }
}

std::string AppNfc::build_note_text()
{
    std::string s;
    s.reserve(7000);
    char line[160];

    s += "NFC card note\n";
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
    localtime_r(&now, &tmv);
    std::strftime(line, sizeof(line), "saved: %Y-%m-%d %H:%M:%S\n", &tmv);
    s += line;
    std::snprintf(line, sizeof(line), "chip: %s\n", _scene.chip);
    s += line;
    std::snprintf(line, sizeof(line), "card number: %s\n", _scene.number);
    s += line;
    std::snprintf(line, sizeof(line), "UID hex: %s\n", _scene.hex);
    s += line;
    if (_scene.cap[0]) {
        std::snprintf(line, sizeof(line), "memory: %s\n", _scene.cap);
        s += line;
    }

    s += "\n[INFO]\n";
    for (int i = 0; i < _scene.info_count; ++i) {
        const auto& r = _scene.info[i];
        if (r.label[0]) {
            std::snprintf(line, sizeof(line), "%-10s %s\n", r.label, r.value);
        } else {
            std::snprintf(line, sizeof(line), "           %s\n", r.value);
        }
        s += line;
    }

    s += "\n[NDEF]\n";
    if (_scene.ndef_count == 0) {
        s += "(empty)\n";
    } else {
        for (int i = 0; i < _scene.ndef_count; ++i) {
            if (_scene.ndef[i].style == 2) s += "\n";
            s += _scene.ndef[i].text;
            s += "\n";
        }
    }

    const auto append_extra = [&](const char* title, const view::NfcExtraLine* lines, int count) {
        s += "\n";
        s += title;
        s += "\n";
        for (int i = 0; i < count; ++i) {
            s += lines[i].text;
            s += "\n";
        }
    };
    append_extra("[CHIP]", _scene.chipl, _scene.chip_count);
    append_extra("[MEMORY MAP]", _scene.mmap, _scene.map_count);
    append_extra("[NDEF RAW]", _scene.rawn, _scene.raw_count);

    s += "\n[MEMORY DUMP]\n";
    if (_scene.dump_pages <= 0) {
        std::snprintf(line, sizeof(line), "not readable: %s\n", _scene.dump_note);
        s += line;
    } else {
        const int pages = _scene.dump_pages;
        for (int p0 = 0; p0 < pages; p0 += 4) {
            int pos = std::snprintf(line, sizeof(line), "%03d: ", p0);
            for (int j = 0; j < 16 && p0 + j / 4 < pages; ++j) {
                if (j) line[pos++] = ' ';
                const int pg = p0 + j / 4;
                if (_scene.ok[pg] != 0) {
                    const uint8_t b = _scene.mem[pg * 4 + (j % 4)];
                    line[pos++]      = kHexDigit[b >> 4];
                    line[pos++]      = kHexDigit[b & 0x0F];
                } else {
                    line[pos++] = '-';
                    line[pos++] = '-';
                }
            }
            line[pos++] = '\n';
            line[pos]   = '\0';
            s += line;
        }
    }
    return s;
}

void AppNfc::on_new_card(const uint8_t* uid, int len)
{
    std::memcpy(_last_uid, uid, size_t(len));
    _last_len     = len;
    _card_present = true;
    _miss_count   = 0;

    _scene.has_card   = true;
    _scene.present    = true;
    _scene.chip[0]    = '\0';
    _scene.cap[0]     = '\0';
    _scene.info_count = 0;
    _scene.ndef_count = 0;
    _scene.chip_count = 0;
    _scene.map_count  = 0;
    _scene.raw_count  = 0;
    _scene.dump_pages = 0;
    _scene.info_scroll = 0;
    _scene.ndef_scroll = 0;
    _scene.dump_scroll = 0;
    _scene.chip_scroll = 0;
    _scene.map_scroll  = 0;
    _scene.raw_scroll  = 0;
    std::snprintf(_scene.dump_note, sizeof(_scene.dump_note), "%s", "no memory dump");
    uid_to_decimal(uid, len, _scene.number, sizeof(_scene.number));
    spaced_hex(uid, len, _scene.hex, sizeof(_scene.hex));
    for (int i = 0; i < view::NfcMaxPages; ++i) {
        _scene.ok[i] = 0;
    }
    std::memset(_scene.mem, 0, sizeof(_scene.mem));

    read_card();

    if (_rfid) _rfid->halt();

    mclog::tagInfo(getAppInfo().name, "card {} uid {} ({} bytes) chip {}", _scene.number,
                   _scene.hex, len, _scene.chip);
    for (int i = 0; i < _scene.info_count; ++i) {
        mclog::tagInfo(getAppInfo().name, "info {} {}", _scene.info[i].label, _scene.info[i].value);
    }
    for (int i = 0; i < _scene.ndef_count; ++i) {
        mclog::tagInfo(getAppInfo().name, "ndef {}", _scene.ndef[i].text);
    }

    // Auto-save every card as a note (starts the Wi-Fi notes page on the first save).
    save_note();

    bump();

    // Two-tone confirmation beep.
    audio::play_tone(1760, 0.06f, 0.9f);
    vTaskDelay(pdMS_TO_TICKS(70));
    audio::play_tone(2349, 0.09f, 0.9f);
}

void AppNfc::change_page(int dir)
{
    const int n = view::NfcPageCount;
    int p       = int(_scene.page) + dir;
    p %= n;
    if (p < 0) p += n;
    _scene.page = uint8_t(p);
    bump();
}

void AppNfc::scroll_page(int dir)
{
    if (_scene.page == view::NfcPageInfo) {
        const int maxs     = std::max(0, _scene.info_count - view::NfcInfoRows);
        const int cur      = std::clamp(_scene.info_scroll, 0, maxs);
        _scene.info_scroll = std::clamp(cur + dir * 3, 0, maxs);
    } else if (_scene.page == view::NfcPageNdef) {
        const int maxs     = std::max(0, _scene.ndef_count - view::NfcNdefRows);
        const int cur      = std::clamp(_scene.ndef_scroll, 0, maxs);
        _scene.ndef_scroll = std::clamp(cur + dir * 3, 0, maxs);
    } else if (_scene.page == view::NfcPageDump) {
        const int lines    = (_scene.dump_pages + 1) / 2;
        const int maxs     = std::max(0, lines - view::NfcDumpRows);
        const int cur      = std::clamp(_scene.dump_scroll, 0, maxs);
        _scene.dump_scroll = std::clamp(cur + dir * 3, 0, maxs);
    } else if (_scene.page == view::NfcPageChip) {
        const int maxs     = std::max(0, _scene.chip_count - view::NfcExtraRows);
        const int cur      = std::clamp(_scene.chip_scroll, 0, maxs);
        _scene.chip_scroll = std::clamp(cur + dir * 3, 0, maxs);
    } else if (_scene.page == view::NfcPageMap) {
        const int maxs    = std::max(0, _scene.map_count - view::NfcExtraRows);
        const int cur     = std::clamp(_scene.map_scroll, 0, maxs);
        _scene.map_scroll = std::clamp(cur + dir * 3, 0, maxs);
    } else if (_scene.page == view::NfcPageRaw) {
        const int maxs    = std::max(0, _scene.raw_count - view::NfcExtraRows);
        const int cur     = std::clamp(_scene.raw_scroll, 0, maxs);
        _scene.raw_scroll = std::clamp(cur + dir * 3, 0, maxs);
    }
    bump();
}

void AppNfc::onRunning()
{
    if (_key_manager) {
        const auto ev = _key_manager->update();
        if (ev == input::KeyEvent::GoHome) {
            close();
            return;
        }
    }

    // Physical A = previous page, B = next page (press edge, instant).
    if (GetHAL().btnA.wasPressed()) {
        change_page(-1);
    } else if (GetHAL().btnB.wasPressed()) {
        change_page(1);
    }

    const uint32_t now = GetHAL().millis();

    if (_sensor_ok && _rfid && now - _last_poll >= 120) {
        _last_poll      = now;
        uint8_t uid[10] = {};
        int len         = 0;
        if (_rfid->detect(uid, len) && len >= 4) {
            const bool same = _card_present && len == _last_len &&
                              std::memcmp(uid, _last_uid, size_t(len)) == 0;
            if (same) {
                _miss_count = 0;
                if (!_scene.present) {
                    _scene.present = true;
                    bump();
                }
                _rfid->halt();
            } else {
                on_new_card(uid, len);
            }
        } else if (_card_present) {
            if (++_miss_count >= 3) {
                _card_present  = false;
                _scene.present = false;
                bump();
            }
        }
    }

    (void)now;

    if (_view && now - _last_ui >= 16) {
        _last_ui         = now;
        const int action = _view->update(_scene);
        if (action == view::kNfcSwipe) {
            change_page(_view->swipe_dir());
        } else if (action == view::kNfcScroll) {
            const int delta = _view->scroll_delta();
            scroll_page(delta < 0 ? 1 : -1);
        }
    }
}

void AppNfc::onClose()
{
    mclog::tagInfo(getAppInfo().name, "on close");
    if (_wifi_on) {
        nfc_notes::stop();
        _wifi_on = false;
    }
    if (_rfid) {
        _rfid->end();
        _rfid.reset();
    }
    if (_btn_cfg_saved) {
        GetHAL().setButtonConfig(_btn_cfg_backup, false);
        _btn_cfg_saved = false;
    }
    _key_manager.reset();
    _view.reset();
    GetHAL().invalidateMooncakeFrame();
}
