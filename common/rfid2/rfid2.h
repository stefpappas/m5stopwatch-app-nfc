/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <driver/i2c_master.h>
#include <cstdint>

/**
 * Minimal M5Stack Unit RFID2 (WS1850S, RC522-compatible over I2C @0x28)
 * ISO14443A reader: detects cards and reads their UID (4, 7 or 10 bytes).
 */
class Rfid2 {
public:
    ~Rfid2() { end(); }

    bool begin();
    void end();
    bool ready() const { return _ready; }

    /** Reads a card UID and halts the card. Returns true when a card answered. */
    bool read_uid(uint8_t* uid, int& len);

    /**
     * Detects + selects a card and leaves it in ACTIVE state (no HALT) so that
     * memory commands (GET_VERSION / READ) can follow. Call halt() when done.
     */
    bool detect(uint8_t* uid, int& len);
    void halt();

    /** NTAG21x GET_VERSION (0x60): 8 bytes product info (00 04 04 02 01 00 ss 03). */
    bool get_version(uint8_t out[8]);

    /** MIFARE Ultralight / NTAG READ (0x30): 16 bytes = 4 pages starting at `page`. */
    bool read_pages(uint8_t page, uint8_t out[16]);

    /** NTAG21x READ_CNT (0x39, addr 0x02): 24-bit NFC tap counter. */
    bool read_cnt(uint32_t& value);

    /** NTAG21x READ_SIG (0x3C, addr 0x00): 32-byte NXP ECC originality signature. */
    bool read_sig(uint8_t out[32]);

    int version() const { return _version; }
    uint16_t atqa() const { return _atqa; }
    uint8_t sak() const { return _sak; }

private:
    static constexpr uint8_t kAddr = 0x28;

    bool raw_write(uint8_t reg, const uint8_t* data, int len);
    bool raw_read(uint8_t reg, uint8_t* data, int len);
    bool write_reg(uint8_t reg, uint8_t val);
    uint8_t read_reg(uint8_t reg);
    void modify_bits(uint8_t reg, uint8_t set_mask, uint8_t clear_mask);

    bool transceive(const uint8_t* tx, int tx_len, uint8_t* rx, int& rx_len,
                    uint8_t tx_last_bits = 0, uint8_t rx_align = 0);
    bool anticoll(uint8_t sel, uint8_t out[4]);
    bool select(uint8_t sel, const uint8_t uid4[4], uint8_t& sak);
    bool halt_a();
    static void crc_a(const uint8_t* d, int len, uint8_t out[2]);

    i2c_master_bus_handle_t _bus = nullptr;
    i2c_master_dev_handle_t _dev = nullptr;
    bool _ready = false;
    bool _powered = false;
    int _version = 0;
    uint16_t _atqa = 0;
    uint8_t _sak = 0;
};
