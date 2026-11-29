// SPDX-License-Identifier: BSD-2-Clause-Patent
// Translate Tinno Pogo trackpad command 3 (5-finger absolute coordinates 0..2764 x 0..1630,
// 23 counts/mm, physical click flags) into native Apple Magic Trackpad 2 / Trackpad HID Bridge
// MTCompactV7 multitouch reports (0x02 mouse prefix + 0x31 4-byte header + N * 9-byte contacts)
// for stock AppleMultitouchTrackpadHIDEventDriver + AppleMultitouchDevice.
// Falls back to 8-byte 0x02 relative mouse packets before macOS leashes multitouch mode.
extern "C" bool opd2404_pogo_touch_report(IOService *, const uint8_t *, size_t);
extern "C" bool opd2404_pogo_mt_enabled(IOService *);
extern "C" bool opd2404_pogo_touchpad_disabled(IOService *);

struct PadPogoTrackpad {
    struct Point {
        uint8_t id;
        uint16_t x, y;
    };
    static constexpr int32_t kRawMaxX = 2764;
    static constexpr int32_t kRawMaxY = 1630;
    // Apple MT2 / Trackpad HID Bridge 13-bit signed sensor coordinate spans.
    static constexpr int32_t kMtSpanX = 8134;
    static constexpr int32_t kMtSpanY = 5206;
    static constexpr uint8_t kStateMake = 3;
    static constexpr uint8_t kStateTouch = 4;
    static constexpr uint8_t kStateLift = 7;

    Point active[5]{};
    unsigned count = 0;
    uint8_t buttons = 0;
    uint64_t startNs = 0;
    uint64_t lastMs = 0;
    bool haveLastMs = false;

    // Fallback relative mouse state used only while MT is not yet leashed.
    int32_t accX = 0, accY = 0;
    bool havePrev1 = false;
    int32_t prev1X = 0, prev1Y = 0;
    uint8_t prev1Id = 0xff;

    static uint64_t nowNs() {
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        return ns;
    }

    static int8_t clamp8(int32_t v) {
        return v > 127 ? 127 : (v < -127 ? -127 : static_cast<int8_t>(v));
    }

    static bool contains(const Point *points, unsigned n, uint8_t id) {
        for (unsigned i = 0; i < n; ++i)
            if (points[i].id == id) return true;
        return false;
    }

    static void packFinger(uint8_t out[9], const Point &pt, uint8_t state, bool clicked) {
        int32_t sx = (int32_t(pt.x) * kMtSpanX) / kRawMaxX - (kMtSpanX / 2);
        int32_t sy = (kMtSpanY / 2) - (int32_t(pt.y) * kMtSpanY) / kRawMaxY;
        if (sx < -4095) sx = -4095; else if (sx > 4095) sx = 4095;
        if (sy < -4095) sy = -4095; else if (sy > 4095) sy = 4095;

        const uint32_t ux = static_cast<uint32_t>(sx) & 0x1FFFu;
        const uint32_t uy = static_cast<uint32_t>(sy) & 0x1FFFu;
        const uint8_t fingerType = 2; // index finger
        const bool lifted = (state == kStateLift);

        out[0] = uint8_t(ux & 0xFFu);
        out[1] = uint8_t(((ux >> 8) & 0x1Fu) | ((uy & 0x07u) << 5));
        out[2] = uint8_t((uy >> 3) & 0xFFu);
        out[3] = uint8_t(((uy >> 11) & 0x03u) | ((fingerType & 0x07u) << 2) | ((state & 0x07u) << 5));
        out[4] = lifted ? 0u : 20u;                   // Touch_Major
        out[5] = lifted ? 0u : 20u;                   // Touch_Minor
        out[6] = lifted ? 0u : 10u;                   // Size
        out[7] = lifted ? 0u : (clicked ? 120u : 5u); // Pressure
        out[8] = uint8_t((((pt.id % 15u) + 1u) & 0x0Fu) | (4u << 5)); // ID (1..15) | neutral orientation
    }

    bool sendMtFrame(IOService *service, uint8_t button, const uint8_t *fingers,
                     unsigned fingerCount, uint64_t minStepMs = 1) {
        uint8_t report[12 + 10 * 9]{};
        const uint64_t now = nowNs();
        if (!startNs) startNs = now > 10000000ULL ? (now - 10000000ULL) : 0;
        uint64_t ms = (now - startNs) / 1000000ULL;
        if (haveLastMs && ms < lastMs + minStepMs) ms = lastMs + minStepMs;
        lastMs = ms;
        haveLastMs = true;
        const uint8_t btn = button ? 1u : 0u;
        const bool btnEdge = (btn != buttons);

        if (fingerCount > 10) fingerCount = 10;
        size_t reportLen = 0;
        if (btnEdge) {
            // Raw MTCompactV7 (0x31) with bit 2 = 0 on physical click edges:
            // AppleMultitouchTrackpadHIDEventDriver extracts the mechanical switch
            // state via __atc_extractButtonStateFromV7Header and dispatches
            // handlePointerEventFromDevice(0, 0, btn, 0) -> MTTrackpadEmbeddedEventDispatcher
            // (handling stationary 1F left click, 2F/corner right click, and release),
            // then forwards the 0x31 touch frame directly to AppleMultitouchDevice.
            report[0] = 0x31;
            report[1] = uint8_t(((ms << 3) & 0xF8u) | btn);
            report[2] = uint8_t((ms >> 5) & 0xFFu);
            report[3] = uint8_t((ms >> 13) & 0xFFu);
            if (fingerCount) memcpy(report + 4, fingers, fingerCount * 9u);
            reportLen = 4u + fingerCount * 9u;
        } else {
            // 0x02-wrapped MTCompactV7 (0x31) for non-edge touch/drag frames:
            // reportID 0x02 skips handlePointerEventFromDevice (avoiding duplicate
            // "No change in device button state" errors) while bit 1 = 0 in report[7]
            // preserves an active click during drags, then strips the 8-byte prefix
            // and forwards the 0x31 touch frame to AppleMultitouchDevice.
            report[0] = 0x02;
            report[1] = btn;
            report[7] = 0x01u;
            report[8] = 0x31;
            report[9] = uint8_t(((ms << 3) & 0xF8u) | btn);
            report[10] = uint8_t((ms >> 5) & 0xFFu);
            report[11] = uint8_t((ms >> 13) & 0xFFu);
            if (fingerCount) memcpy(report + 12, fingers, fingerCount * 9u);
            reportLen = 12u + fingerCount * 9u;
        }

        if (!opd2404_pogo_touch_report(service, report, reportLen)) {
            POGO_COUNT(padRejected);
            return false;
        }
        POGO_COUNT(padTouchReports);
        buttons = btn;
        return true;
    }

    bool sendLegacyMouse(IOService *service, uint8_t nextButtons, int8_t dx, int8_t dy) {
        const uint8_t report[8] = {
            0x02,
            static_cast<uint8_t>(nextButtons & 7u),
            static_cast<uint8_t>(dx),
            static_cast<uint8_t>(dy),
            0, 0, 0, 0
        };
        if (!opd2404_pogo_touch_report(service, report, sizeof(report))) {
            POGO_COUNT(padRejected);
            return false;
        }
        POGO_COUNT(padTouchReports);
        buttons = nextButtons & 7u;
        return true;
    }

    // Called on disconnect / idle heartbeat lift with (keyboard, nullptr, 0, keepButtons).
    bool submit(IOService *service, const Point *, unsigned, uint8_t keepButtons) {
        const uint8_t target = keepButtons ? 1u : 0u;
        const bool hadContacts = (count > 0);
        const bool changed = (buttons != target);

        havePrev1 = false;
        accX = accY = 0;

        if (!hadContacts && !changed) return true;

        bool ok = true;
        if (opd2404_pogo_mt_enabled(service)) {
            if (hadContacts) {
                uint8_t liftBuf[5 * 9];
                for (unsigned i = 0; i < count; ++i)
                    packFinger(liftBuf + i * 9u, active[i], kStateLift, target != 0);
                ok = sendMtFrame(service, target, liftBuf, count);
                if (ok) (void)sendMtFrame(service, target, nullptr, 0, 10);
            } else {
                ok = sendMtFrame(service, target, nullptr, 0);
            }
        } else if (changed) {
            ok = sendLegacyMouse(service, target, 0, 0);
        }
        count = 0;
        return ok;
    }

    void update(IOService *service, const uint8_t *p, unsigned size) {
        if (size < 2 || size > 30 || p[size - 2] > 5 || 5u * p[size - 2] > size - 2) {
            POGO_COUNT(padBad);
            return;
        }
        if (opd2404_pogo_touchpad_disabled(service)) {
            if (count || buttons) (void)submit(service, nullptr, 0, 0);
            return;
        }

        Point next[5];
        unsigned n = 0, seen = 0;
        for (unsigned i = 0; i < p[size - 2]; ++i) {
            const uint8_t *rec = p + 5 * i;
            const uint8_t id = rec[0] >> 4;
            if (seen & (1u << id)) { POGO_COUNT(padBad); return; }
            seen |= 1u << id;
            if (!(rec[0] & 2)) continue;
            const uint16_t x = static_cast<uint16_t>(rec[1] | (unsigned(rec[2]) << 8));
            const uint16_t y = static_cast<uint16_t>(rec[3] | (unsigned(rec[4]) << 8));
            if (x > kRawMaxX || y > kRawMaxY) { POGO_COUNT(padBad); return; }
            next[n++] = {id, x, y};
        }
        // Preserve active contacts omitted from partial MCU updates.
        for (unsigned i = 0; i < count; ++i) {
            if (seen & (1u << active[i].id)) continue;
            if (n == 5) { POGO_COUNT(padBad); return; }
            next[n++] = active[i];
        }

        POGO_COUNT(padFrames);
        if (n) POGO_COUNT(padContacts);
        if (count > n) __atomic_add_fetch(&pogoStats.padLifts, count - n, __ATOMIC_RELAXED);

        const uint8_t rawFlags = p[size - 1] & 3u;
        const uint8_t nextButton = rawFlags ? 1u : 0u;
        if (nextButton && !buttons) POGO_COUNT(padClicks);

        if (opd2404_pogo_mt_enabled(service)) {
            uint8_t fingers[10 * 9];
            unsigned outCount = 0;
            // If fingers and physical click arrive on the exact same first packet,
            // announce contacts first (btn=0) so MTParser evaluates 2-finger / corner
            // secondary-click state before the 0x31 FW button edge fires.
            if (count == 0 && n > 0 && nextButton && !buttons) {
                for (unsigned i = 0; i < n; ++i)
                    packFinger(fingers + i * 9u, next[i], kStateMake, false);
                (void)sendMtFrame(service, 0, fingers, n);
                for (unsigned i = 0; i < n; ++i)
                    packFinger(fingers + i * 9u, next[i], kStateTouch, true);
                outCount = n;
            } else {
                for (unsigned i = 0; i < n; ++i) {
                    const uint8_t st = contains(active, count, next[i].id) ? kStateTouch : kStateMake;
                    packFinger(fingers + outCount * 9u, next[i], st, nextButton != 0);
                    ++outCount;
                }
                for (unsigned i = 0; i < count; ++i) {
                    if (contains(next, n, active[i].id)) continue;
                    packFinger(fingers + outCount * 9u, active[i], kStateLift, nextButton != 0);
                    ++outCount;
                }
            }
            if (outCount || nextButton != buttons) {
                if (n == 1) POGO_COUNT(padMoves);
                else if (n == 2) POGO_COUNT(padScrolls);
                else if (n >= 3) POGO_COUNT(padGestures);
                const bool sent = sendMtFrame(service, nextButton, fingers, outCount);
                // After all fingers lift, emit a 0-contact idle frame (+10 ms) so gesture/tap timers close cleanly.
                if (sent && n == 0 && outCount > 0)
                    (void)sendMtFrame(service, nextButton, nullptr, 0, 10);
            }
            havePrev1 = false;
            accX = accY = 0;
        } else {
            // Early-boot fallback before macOS leashes multitouch mode: 8-byte relative mouse.
            int8_t dx = 0, dy = 0;
            const uint8_t fallbackButtons = rawFlags ? (((rawFlags & 2u) || n >= 2u) ? 2u : 1u) : 0u;
            if (n == 1) {
                if (havePrev1 && prev1Id == next[0].id) {
                    const int32_t rx = static_cast<int32_t>(next[0].x) - prev1X;
                    const int32_t ry = static_cast<int32_t>(next[0].y) - prev1Y;
                    if (rx > -400 && rx < 400 && ry > -400 && ry < 400) {
                        accX += rx;
                        accY += ry;
                        const int32_t mx = accX / 2;
                        const int32_t my = accY / 2;
                        accX -= mx * 2;
                        accY -= my * 2;
                        dx = clamp8(mx);
                        dy = clamp8(my);
                    }
                }
                prev1Id = next[0].id;
                prev1X = next[0].x;
                prev1Y = next[0].y;
                havePrev1 = true;
            } else {
                havePrev1 = false;
                accX = accY = 0;
            }
            if (dx || dy || fallbackButtons != buttons) {
                if (dx || dy) POGO_COUNT(padMoves);
                (void)sendLegacyMouse(service, fallbackButtons, dx, dy);
            }
        }

        if (n) memcpy(active, next, n * sizeof(Point));
        count = n;
    }
};
