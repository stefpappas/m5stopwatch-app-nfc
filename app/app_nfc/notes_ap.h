/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <string>

/**
 * NFC notes sharing: saves card text notes on the storage partition
 * (/spiflash/nfc_notes) and serves them through a small SoftAP web page
 * (open SSID "M5NFC", http://192.168.4.1, captive portal redirect).
 */
namespace nfc_notes {

inline constexpr const char* kApSsid = "M5NFC";
inline constexpr const char* kApUrl  = "http://192.168.4.1";
inline constexpr const char* kDir    = "/spiflash/nfc_notes";

/** Writes (or overwrites) a note file. File name must match nfc_<hex>.txt. */
bool save_text(const char* file_name, const std::string& text);

/** Starts the notes AP + web server task (idempotent). Returns true when started. */
bool start();

/** Stops the AP + web server (waits briefly for shutdown). */
void stop();

bool running();

}  // namespace nfc_notes
