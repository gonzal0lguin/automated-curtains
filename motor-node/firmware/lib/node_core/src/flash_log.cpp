#include "flash_log.h"

#include <string.h>

namespace node {

uint32_t FlashLog::crc32(uint32_t crc, const uint8_t* p, uint32_t n) {
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

uint32_t FlashLog::recordCrc(const uint8_t* data, uint32_t len) const {
    uint8_t hdr[4] = {(uint8_t)type_, (uint8_t)(type_ >> 8), (uint8_t)len, (uint8_t)(len >> 8)};
    return crc32(crc32(0, hdr, 4), data, len);
}

// Walks the records of one page. endOffset = first free (or unusable) byte,
// lastOffset/lastLen = the last valid record (lastLen 0xFFFFFFFF if none).
bool FlashLog::scanPage(uint32_t page, uint32_t& endOffset, uint32_t& lastOffset, uint32_t& lastLen) const {
    const uint32_t size = s_.pageSize();
    uint8_t h[8];
    s_.read(first_ + page, 0, h, 8);
    uint32_t magic, gen;
    memcpy(&magic, h, 4);
    memcpy(&gen, h + 4, 4);
    lastLen = 0xFFFFFFFFu;
    if (magic != (PAGE_MAGIC ^ type_) || gen == 0xFFFFFFFFu) return false;
    uint32_t off = 8;
    uint8_t buf[MAX_PAYLOAD];
    while (off + 8 <= size) {
        s_.read(first_ + page, off, h, 8);
        uint16_t m = (uint16_t)(h[0] | h[1] << 8), len = (uint16_t)(h[2] | h[3] << 8);
        uint32_t crc;
        memcpy(&crc, h + 4, 4);
        if (m == 0xFFFF && len == 0xFFFF && crc == 0xFFFFFFFFu) {
            // End of the log. A cut between payload and header leaves programmed
            // bytes after it, which can't be programmed again: then the page is
            // full for appends (the next write rotates).
            for (uint32_t o = off + 8; o < size; o += 8) {
                s_.read(first_ + page, o, h, 8);
                for (int i = 0; i < 8; i++)
                    if (h[i] != 0xFF) {
                        endOffset = size;
                        return true;
                    }
            }
            break;
        }
        if (m != RECORD_MAGIC || len > MAX_PAYLOAD || off + 8 + padded(len) > size) {
            off = size;  // garbage (interrupted write): page unusable for appends
            break;
        }
        s_.read(first_ + page, off + 8, buf, len);
        if (recordCrc(buf, len) == crc) {
            lastOffset = off;
            lastLen = len;
        }
        off += 8 + padded(len);
    }
    endOffset = off;
    return true;
}

void FlashLog::begin() {
    valid_ = haveLatest_ = false;
    uint32_t bestGen = 0;
    for (uint32_t p = 0; p < pages_; p++) {
        uint8_t h[8];
        s_.read(first_ + p, 0, h, 8);
        uint32_t magic, gen;
        memcpy(&magic, h, 4);
        memcpy(&gen, h + 4, 4);
        if (magic != (PAGE_MAGIC ^ type_) || gen == 0xFFFFFFFFu) continue;
        if (!valid_ || gen > bestGen) {
            valid_ = true;
            bestGen = gen;
            active_ = p;
        }
    }
    if (!valid_) return;
    gen_ = bestGen;
    uint32_t end = 0, lastOff = 0, lastLen = 0;
    scanPage(active_, end, lastOff, lastLen);
    writeOffset_ = end;
    if (lastLen != 0xFFFFFFFFu) {
        haveLatest_ = true;
        latestPage_ = active_;
        latestOffset_ = lastOff;
        latestLen_ = lastLen;
        return;
    }
    // Newest page holds nothing valid (cut during a page switch): use the previous one.
    for (uint32_t p = 0; p < pages_; p++) {
        uint8_t h[8];
        s_.read(first_ + p, 0, h, 8);
        uint32_t magic, gen;
        memcpy(&magic, h, 4);
        memcpy(&gen, h + 4, 4);
        if (magic != (PAGE_MAGIC ^ type_) || gen != bestGen - 1) continue;
        uint32_t e;
        if (scanPage(p, e, lastOff, lastLen) && lastLen != 0xFFFFFFFFu) {
            haveLatest_ = true;
            latestPage_ = p;
            latestOffset_ = lastOff;
            latestLen_ = lastLen;
        }
    }
}

bool FlashLog::latest(uint8_t* buf, uint32_t& len) const {
    if (!haveLatest_ || latestLen_ > len) return false;
    s_.read(first_ + latestPage_, latestOffset_ + 8, buf, latestLen_);
    len = latestLen_;
    return true;
}

uint32_t FlashLog::freeSlots(uint32_t len) const {
    if (!valid_) return 0;
    uint32_t size = s_.pageSize();
    if (writeOffset_ >= size) return 0;
    return (size - writeOffset_) / (8 + padded(len));
}

bool FlashLog::fits(uint32_t len) const { return len <= MAX_PAYLOAD && freeSlots(len) > 0; }

bool FlashLog::append(const uint8_t* data, uint32_t len) {
    if (!fits(len)) return false;
    uint8_t rec[8 + MAX_PAYLOAD];
    uint32_t total = 8 + padded(len);
    memset(rec, 0xFF, total);
    uint32_t crc = recordCrc(data, len);
    rec[0] = (uint8_t)RECORD_MAGIC;
    rec[1] = (uint8_t)(RECORD_MAGIC >> 8);
    rec[2] = (uint8_t)len;
    rec[3] = (uint8_t)(len >> 8);
    memcpy(rec + 4, &crc, 4);
    memcpy(rec + 8, data, len);
    // Payload first, header last: a cut leaves an erased header, i.e. the end of the log.
    bool ok = total == 8 || s_.program(first_ + active_, writeOffset_ + 8, rec + 8, total - 8);
    ok = ok && s_.program(first_ + active_, writeOffset_, rec, 8);
    uint32_t off = writeOffset_;
    writeOffset_ += total;
    if (!ok) return false;
    haveLatest_ = true;
    latestPage_ = active_;
    latestOffset_ = off;
    latestLen_ = len;
    return true;
}

bool FlashLog::rotate() {
    uint8_t keep[MAX_PAYLOAD];
    uint32_t keepLen = sizeof(keep);
    bool haveKeep = latest(keep, keepLen);
    uint32_t next = valid_ ? (active_ + 1) % pages_ : 0;
    uint32_t gen = valid_ ? gen_ + 1 : 1;
    if (!s_.erase(first_ + next)) return false;
    uint8_t h[8];
    uint32_t magic = PAGE_MAGIC ^ type_;
    memcpy(h, &magic, 4);
    memcpy(h + 4, &gen, 4);
    if (!s_.program(first_ + next, 0, h, 8)) return false;
    valid_ = true;
    active_ = next;
    gen_ = gen;
    writeOffset_ = 8;
    if (haveKeep) {
        // Until this copy lands, begin() falls back to the previous page.
        uint32_t page = latestPage_, off = latestOffset_, len = latestLen_;
        if (!append(keep, keepLen)) {
            haveLatest_ = true;
            latestPage_ = page;
            latestOffset_ = off;
            latestLen_ = len;
            return false;
        }
    }
    return true;
}

bool FlashLog::write(const uint8_t* data, uint32_t len) {
    if (len > MAX_PAYLOAD) return false;
    if (!fits(len) && !rotate()) return false;
    if (!fits(len)) return false;
    return append(data, len);
}

}  // namespace node
