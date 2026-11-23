#pragma once
// Append-only record log over a ring of flash pages (wear levelling).
//
// Page layout: 8-byte page header {u32 magic ^ type, u32 generation}, then
// records {u16 RECORD_MAGIC, u16 payload length, u32 CRC-32 over type, length
// and payload}, each followed by its payload padded to 8 bytes. The newest
// record is the last valid one in the page with the highest generation. A
// page switch erases the oldest page and copies the newest record into it, so
// a power cut at any point leaves the previous record readable (the scan falls
// back to the previous page if the newest one holds no valid record).
//
// append() never erases, so it is safe in the brown-out path as long as a
// slot is free; rotate() erases (tens of ms with the CPU stalled), so the
// node only calls it when the motor is at rest.
#include <stdint.h>

#include "hal.h"

namespace node {

class FlashLog {
public:
    static constexpr uint32_t MAX_PAYLOAD = 512;

    FlashLog(Storage& s, uint32_t firstPage, uint32_t pages, uint16_t type)
        : s_(s), first_(firstPage), pages_(pages), type_(type) {}

    void begin();  // scan the pages
    // Newest valid payload. len is in/out: buffer size in, payload size out.
    bool latest(uint8_t* buf, uint32_t& len) const;
    bool hasRecord() const { return haveLatest_; }

    // Room for a record of this payload size in the active page?
    bool fits(uint32_t len) const;
    // Space for how many more records of this payload size in the active page.
    uint32_t freeSlots(uint32_t len) const;
    // Append without erasing. False if it doesn't fit or programming failed.
    bool append(const uint8_t* data, uint32_t len);
    // Erase the next page, start it and copy the newest record into it.
    bool rotate();
    // append(), rotating first if the active page is full (may erase).
    bool write(const uint8_t* data, uint32_t len);

    uint32_t generation() const { return gen_; }
    uint32_t activePage() const { return active_; }

    static uint32_t crc32(uint32_t crc, const uint8_t* p, uint32_t n);
    static constexpr uint16_t RECORD_MAGIC = 0x4C52;
    static constexpr uint32_t PAGE_MAGIC = 0x46474C4Du;

private:
    static uint32_t padded(uint32_t n) { return (n + 7u) & ~7u; }
    uint32_t recordCrc(const uint8_t* data, uint32_t len) const;
    bool scanPage(uint32_t page, uint32_t& endOffset, uint32_t& lastOffset, uint32_t& lastLen) const;

    Storage& s_;
    uint32_t first_, pages_;
    uint16_t type_;
    bool valid_ = false;         // an active page exists
    uint32_t active_ = 0;        // index within the ring
    uint32_t gen_ = 0;
    uint32_t writeOffset_ = 0;   // in the active page
    bool haveLatest_ = false;
    uint32_t latestPage_ = 0, latestOffset_ = 0, latestLen_ = 0;
};

}  // namespace node
