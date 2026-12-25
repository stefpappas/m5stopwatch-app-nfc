/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "rfid2.h"
#include <hal/hal.h>
#include <mooncake_log.h>
#include <driver/uart.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstring>

namespace {
constexpr const char* kTag = "Rfid2";
constexpr int kSdaPin     = 10;
constexpr int kSclPin     = 11;

// MFRC522 / WS1850S registers
constexpr uint8_t CommandReg    = 0x01;
constexpr uint8_t ComIrqReg     = 0x04;
constexpr uint8_t DivIrqReg     = 0x05;
constexpr uint8_t ErrorReg      = 0x06;
constexpr uint8_t Status2Reg    = 0x08;
constexpr uint8_t FIFODataReg   = 0x09;
constexpr uint8_t FIFOLevelReg  = 0x0A;
constexpr uint8_t ControlReg    = 0x0C;
constexpr uint8_t BitFramingReg = 0x0D;
constexpr uint8_t CollReg       = 0x0E;
constexpr uint8_t ModeReg       = 0x11;
constexpr uint8_t TxModeReg     = 0x12;
constexpr uint8_t RxModeReg     = 0x13;
constexpr uint8_t TxControlReg  = 0x14;
constexpr uint8_t TxASKReg      = 0x15;
constexpr uint8_t CRCResultRegH = 0x21;
constexpr uint8_t CRCResultRegL = 0x22;
constexpr uint8_t ModWidthReg   = 0x24;
constexpr uint8_t CWGsPReg      = 0x28;
constexpr uint8_t ModGsPReg     = 0x29;
constexpr uint8_t TModeReg      = 0x2A;
constexpr uint8_t TPrescalerReg = 0x2B;
constexpr uint8_t TReloadRegH   = 0x2C;
constexpr uint8_t TReloadRegL   = 0x2D;
constexpr uint8_t VersionReg    = 0x37;

constexpr uint8_t kCmdIdle      = 0x00;
constexpr uint8_t kCmdTransceive = 0x0C;
constexpr uint8_t kCmdSoftReset = 0x0F;

constexpr uint8_t kReqa = 0x26;
constexpr uint8_t kWupa = 0x52;
constexpr uint8_t kHlt  = 0x50;

inline uint32_t millis_now()
{
    return GetHAL().millis();
}
}

bool Rfid2::raw_write(uint8_t reg, const uint8_t* data, int len)
{
    uint8_t buf[16];
    if (len > int(sizeof(buf)) - 1) {
        return false;
    }
    buf[0] = reg;
    for (int i = 0; i < len; ++i) {
        buf[i + 1] = data[i];
    }
    return i2c_master_transmit(_dev, buf, len + 1, 100) == ESP_OK;
}

bool Rfid2::raw_read(uint8_t reg, uint8_t* data, int len)
{
    if (i2c_master_transmit(_dev, &reg, 1, 100) != ESP_OK) {
        return false;
    }
    return i2c_master_receive(_dev, data, len, 100) == ESP_OK;
}

bool Rfid2::write_reg(uint8_t reg, uint8_t val)
{
    return raw_write(reg, &val, 1);
}

uint8_t Rfid2::read_reg(uint8_t reg)
{
    uint8_t v = 0;
    raw_read(reg, &v, 1);
    return v;
}

void Rfid2::modify_bits(uint8_t reg, uint8_t set_mask, uint8_t clear_mask)
{
    uint8_t v = read_reg(reg);
    write_reg(reg, uint8_t((v & ~clear_mask) | set_mask));
}

void Rfid2::crc_a(const uint8_t* d, int len, uint8_t out[2])
{
    uint16_t crc = 0x6363;
    for (int i = 0; i < len; ++i) {
        uint8_t ch = d[i] ^ uint8_t(crc & 0xFF);
        ch ^= uint8_t(ch << 4);
        crc = uint16_t((crc >> 8) ^ (uint16_t(ch) << 8) ^ (uint16_t(ch) << 3) ^ (uint16_t(ch) >> 4));
    }
    out[0] = uint8_t(crc & 0xFF);
    out[1] = uint8_t(crc >> 8);
}

bool Rfid2::begin()
{
    if (_ready) {
        return true;
    }
    end();

    if (uart_is_driver_installed(UART_NUM_1)) {
        uart_driver_delete(UART_NUM_1);
    }
    GetHAL().setGrovePower(true);
    _powered = true;
    vTaskDelay(pdMS_TO_TICKS(100));

    const auto make_bus = [&](int sda, int scl) -> bool {
        i2c_master_bus_config_t bus_conf = {};
        bus_conf.i2c_port                 = I2C_NUM_1;
        bus_conf.sda_io_num               = gpio_num_t(sda);
        bus_conf.scl_io_num               = gpio_num_t(scl);
        bus_conf.clk_source               = I2C_CLK_SRC_DEFAULT;
        bus_conf.glitch_ignore_cnt        = 7;
        bus_conf.flags.enable_internal_pullup = true;
        if (i2c_new_master_bus(&bus_conf, &_bus) != ESP_OK || _bus == nullptr) {
            _bus = nullptr;
            return false;
        }
        if (i2c_master_probe(_bus, kAddr, 100) != ESP_OK) {
            i2c_del_master_bus(_bus);
            _bus = nullptr;
            return false;
        }
        return true;
    };
    if (!make_bus(kSdaPin, kSclPin) && !make_bus(kSclPin, kSdaPin)) {
        mclog::tagError(kTag, "RFID2 not found at 0x28 on Grove PORT.A");
        end();
        return false;
    }

    i2c_device_config_t dev_conf = {};
    dev_conf.dev_addr_length     = I2C_ADDR_BIT_LEN_7;
    dev_conf.device_address      = kAddr;
    dev_conf.scl_speed_hz        = 100000;
    if (i2c_master_bus_add_device(_bus, &dev_conf, &_dev) != ESP_OK) {
        _dev = nullptr;
        end();
        return false;
    }

    // Soft reset then standard ISO14443A / MFRC522 configuration.
    write_reg(CommandReg, kCmdSoftReset);
    vTaskDelay(pdMS_TO_TICKS(50));
    for (int i = 0; i < 100 && (read_reg(CommandReg) & 0x10); ++i) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    write_reg(TModeReg, 0x80);
    write_reg(TPrescalerReg, 0xA9);
    write_reg(TReloadRegH, 0x03);
    write_reg(TReloadRegL, 0xE8);
    write_reg(TxModeReg, 0x00);
    write_reg(RxModeReg, 0x00);
    write_reg(ModeReg, 0x3D);
    write_reg(TxASKReg, 0x40);
    write_reg(ModWidthReg, 0x26);
    write_reg(CWGsPReg, 0x20);
    write_reg(ModGsPReg, 0x20);

    // Stop any Crypto1 session and enable antenna TX1/TX2.
    modify_bits(Status2Reg, 0x00, 0x08);
    write_reg(TxControlReg, read_reg(TxControlReg) | 0x03);
    write_reg(CollReg, 0x00);
    write_reg(BitFramingReg, 0x00);

    _version = read_reg(VersionReg);
    if (_version == 0x00 || _version == 0xFF) {
        mclog::tagError(kTag, "RFID2 version read failed ({:#04x})", _version);
        end();
        return false;
    }
    mclog::tagInfo(kTag, "RFID2 ready, version {:#04x}", _version);
    _ready = true;
    return true;
}

void Rfid2::end()
{
    if (_dev != nullptr) {
        write_reg(TxControlReg, read_reg(TxControlReg) & ~0x03);
        i2c_master_bus_rm_device(_dev);
        _dev = nullptr;
    }
    if (_bus != nullptr) {
        i2c_del_master_bus(_bus);
        _bus = nullptr;
    }
    if (_powered) {
        GetHAL().setGrovePower(false);
        _powered = false;
    }
    _ready = false;
}

bool Rfid2::transceive(const uint8_t* tx, int tx_len, uint8_t* rx, int& rx_len, uint8_t tx_last_bits,
                       uint8_t rx_align)
{
    const int capacity = rx_len;
    rx_len = 0;
    write_reg(CommandReg, kCmdIdle);
    write_reg(ComIrqReg, 0x7F);
    modify_bits(FIFOLevelReg, 0x80, 0x00);  // flush FIFO
    if (!raw_write(FIFODataReg, tx, tx_len)) {
        return false;
    }
    write_reg(BitFramingReg, uint8_t((rx_align << 4) | (tx_last_bits & 0x07)));
    write_reg(CommandReg, kCmdTransceive);
    modify_bits(BitFramingReg, 0x80, 0x00);

    const uint32_t t0 = millis_now();
    while (true) {
        const uint8_t irq = read_reg(ComIrqReg);
        if (irq & 0x30) {
            break;
        }
        if (irq & 0x01) {
            return false;  // timer timeout
        }
        if (millis_now() - t0 > 50) {
            return false;
        }
    }

    const uint8_t err = read_reg(ErrorReg);
    if (err & 0x13) {  // buffer overflow / parity / protocol
        return false;
    }
    if (err & 0x08) {  // collision
        return false;
    }

    const uint8_t n = read_reg(FIFOLevelReg) & 0x7F;
    int to_read = n;
    if (to_read > capacity) to_read = capacity;
    if (to_read > 0) {
        raw_read(FIFODataReg, rx, to_read);
    }
    rx_len = to_read;
    return true;
}

bool Rfid2::anticoll(uint8_t sel, uint8_t out[4])
{
    const uint8_t tx[2] = {sel, 0x20};
    uint8_t rx[8]       = {};
    int n               = 8;
    write_reg(CollReg, read_reg(CollReg) & 0x7F);
    write_reg(BitFramingReg, 0x00);
    if (!transceive(tx, 2, rx, n) || n != 5) {
        return false;
    }
    if (uint8_t(rx[0] ^ rx[1] ^ rx[2] ^ rx[3]) != rx[4]) {
        return false;
    }
    std::memcpy(out, rx, 4);
    return true;
}

bool Rfid2::select(uint8_t sel, const uint8_t uid4[4], uint8_t& sak)
{
    uint8_t tx[9];
    uint8_t crc[2];
    tx[0] = sel;
    tx[1] = 0x70;
    std::memcpy(tx + 2, uid4, 4);
    tx[6] = uint8_t(uid4[0] ^ uid4[1] ^ uid4[2] ^ uid4[3]);
    crc_a(tx, 7, crc);
    tx[7] = crc[0];
    tx[8] = crc[1];

    uint8_t rx[8] = {};
    int n         = 8;
    if (!transceive(tx, 9, rx, n) || n != 3) {
        return false;
    }
    uint8_t check[2];
    crc_a(rx, 1, check);
    if (check[0] != rx[1] || check[1] != rx[2]) {
        return false;
    }
    sak = rx[0];
    return true;
}

bool Rfid2::halt_a()
{
    uint8_t tx[4] = {kHlt, 0x00};
    crc_a(tx, 2, tx + 2);
    uint8_t rx[2] = {};
    int n         = 0;
    transceive(tx, 4, rx, n);  // no reply expected
    return true;
}

bool Rfid2::detect(uint8_t* uid, int& len)
{
    if (!_ready || !_dev) {
        return false;
    }
    _atqa = 0;
    _sak  = 0;

    // WUPA: wakes cards in IDLE or HALT.
    write_reg(CollReg, read_reg(CollReg) & 0x7F);
    write_reg(BitFramingReg, 0x00);
    uint8_t req = kWupa;
    uint8_t atqa[4] = {};
    int atqa_len = 4;
    if (!transceive(&req, 1, atqa, atqa_len, 7, 0) || atqa_len != 2) {
        return false;
    }
    _atqa = uint16_t(atqa[0]) | (uint16_t(atqa[1]) << 8);

    static const uint8_t kSel[3] = {0x93, 0x95, 0x97};
    uint8_t full[10] = {};
    int total        = 0;

    for (int level = 0; level < 3; ++level) {
        uint8_t b[4] = {};
        if (!anticoll(kSel[level], b)) {
            return false;
        }
        const bool cascade = (b[0] == 0x88);
        const int copy_from = cascade ? 1 : 0;
        const int copy_n    = cascade ? 3 : 4;
        if (total + copy_n > 10) {
            return false;
        }
        for (int i = 0; i < copy_n; ++i) {
            full[total++] = b[copy_from + i];
        }
        uint8_t sak = 0;
        if (!select(kSel[level], b, sak)) {
            return false;
        }
        _sak = sak;
        if ((sak & 0x04) == 0) {
            // UID complete. Card stays ACTIVE so READ / GET_VERSION can follow.
            std::memcpy(uid, full, total);
            len = total;
            return total == 4 || total == 7 || total == 10;
        }
    }
    return false;
}

void Rfid2::halt()
{
    if (_ready && _dev) {
        halt_a();
    }
}

bool Rfid2::read_uid(uint8_t* uid, int& len)
{
    if (!detect(uid, len)) {
        return false;
    }
    halt_a();
    return true;
}

bool Rfid2::get_version(uint8_t out[8])
{
    if (!_ready || !_dev) {
        return false;
    }
    uint8_t tx[3] = {0x60, 0x00, 0x00};
    crc_a(tx, 1, tx + 1);
    uint8_t rx[12] = {};
    int n          = int(sizeof(rx));
    if (!transceive(tx, 3, rx, n) || n < 8) {
        return false;
    }
    if (n >= 10) {
        uint8_t check[2];
        crc_a(rx, 8, check);
        if (check[0] != rx[8] || check[1] != rx[9]) {
            return false;
        }
    }
    std::memcpy(out, rx, 8);
    return true;
}

bool Rfid2::read_pages(uint8_t page, uint8_t out[16])
{
    if (!_ready || !_dev) {
        return false;
    }
    uint8_t tx[4] = {0x30, page, 0x00, 0x00};
    crc_a(tx, 2, tx + 2);
    uint8_t rx[24] = {};
    int n          = int(sizeof(rx));
    if (!transceive(tx, 4, rx, n) || n < 16) {
        return false;
    }
    if (n >= 18) {
        uint8_t check[2];
        crc_a(rx, 16, check);
        if (check[0] != rx[16] || check[1] != rx[17]) {
            return false;
        }
    }
    std::memcpy(out, rx, 16);
    return true;
}

bool Rfid2::read_cnt(uint32_t& value)
{
    if (!_ready || !_dev) {
        return false;
    }
    uint8_t tx[4] = {0x39, 0x02, 0x00, 0x00};
    crc_a(tx, 2, tx + 2);
    uint8_t rx[8] = {};
    int n         = int(sizeof(rx));
    if (!transceive(tx, 4, rx, n) || n < 3) {
        return false;
    }
    if (n >= 5) {
        uint8_t check[2];
        crc_a(rx, 3, check);
        if (check[0] != rx[3] || check[1] != rx[4]) {
            return false;
        }
    }
    value = (uint32_t(rx[0]) << 16) | (uint32_t(rx[1]) << 8) | uint32_t(rx[2]);
    return true;
}

bool Rfid2::read_sig(uint8_t out[32])
{
    if (!_ready || !_dev) {
        return false;
    }
    uint8_t tx[4] = {0x3C, 0x00, 0x00, 0x00};
    crc_a(tx, 2, tx + 2);
    uint8_t rx[40] = {};
    int n          = int(sizeof(rx));
    if (!transceive(tx, 4, rx, n) || n < 32) {
        return false;
    }
    if (n >= 34) {
        uint8_t check[2];
        crc_a(rx, 32, check);
        if (check[0] != rx[32] || check[1] != rx[33]) {
            return false;
        }
    }
    std::memcpy(out, rx, 32);
    return true;
}
