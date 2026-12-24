// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional board interfaces required by the selected macOS source profile.
#include <mach/boolean.h>
#include <mach/exception_types.h>
#include <mach/arm/exception.h>
#include <mach/vm_param.h>
#include <kern/backtrace.h>
#include <kern/startup.h>
#include <arm/thread.h>
#include <sys/proc.h>
#include <sys/signal.h>
#include <sys/types.h>
#include <sys/systm.h>
#include <pexpert/pexpert.h>
#if defined(XNU_PAD_DIRECT_UFS) && XNU_PAD_DIRECT_UFS
#include <IOKit/IOPlatformExpert.h>
#include <kern/kalloc.h>
#include <sys/proc_internal.h>
#include <sys/proc_private.h>
#include <sys/sysctl.h>
#endif

// The stock OPD2404 FDT selects the SMC conduit. SYSTEM_RESET only returns
// when firmware refuses the request.
static uint64_t
pad_psci_system_off(void)
{
    register uint64_t x0 __asm__("x0") = 0x84000008;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("dsb sy\n\tsmc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
        :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
        "x14", "x15", "x16", "x17", "cc", "memory");
    return x0;
}

static uint64_t
pad_psci_smc2(uint64_t fn, uint64_t a1)
{
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("dsb sy\n\tsmc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
        :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
        "x14", "x15", "x16", "x17", "cc", "memory");
    return x0;
}

static uint64_t
pad_psci_system_reset(void)
{
    register uint64_t x0 __asm__("x0") = 0x84000009;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("dsb sy\n\tsmc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
        :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
        "x14", "x15", "x16", "x17", "cc", "memory");
    return x0;
}

#if defined(XNU_PAD_DIRECT_UFS) && XNU_PAD_DIRECT_UFS
extern int opd2404_read_monotonic_rtc(uint64_t [2]) __attribute__((weak_import));
extern unsigned opd2404_iris33_report(char *, size_t) __attribute__((weak_import));
extern size_t opd2404_camera_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_camera_capture_test(int) __attribute__((weak_import));
extern const void *opd2404_camera_snapshot_buf(size_t *) __attribute__((weak_import));
extern unsigned opd2404_usb_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_usb_get_role(void) __attribute__((weak_import));
extern int opd2404_usb_set_role(int) __attribute__((weak_import));
extern int opd2404_usb_otg_get_enable(void) __attribute__((weak_import));
extern int opd2404_usb_otg_set_enable(int) __attribute__((weak_import));
extern unsigned opd2404_dp_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_dp_get_control(void) __attribute__((weak_import));
extern int opd2404_dp_set_control(int) __attribute__((weak_import));
extern size_t opd2404_pencil_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_camera_get_focus(void) __attribute__((weak_import));
extern int opd2404_camera_set_focus(int) __attribute__((weak_import));
extern int opd2404_camera_get_torch(void) __attribute__((weak_import));
extern int opd2404_camera_set_torch(int) __attribute__((weak_import));
extern unsigned opd2404_audio_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_audio_driver_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_cpufreq_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_cpu_idle_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_sleep_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_sleep_trigger_timed(int) __attribute__((weak_import));
extern void armcpu_sleep_set_wake_after(uint32_t) __attribute__((weak_import));
extern uint32_t armcpu_sleep_get_wake_after(void) __attribute__((weak_import));
extern unsigned opd2404_thermal_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_power_button_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_keepawake_get(void) __attribute__((weak_import));
extern void opd2404_keepawake_set(int) __attribute__((weak_import));
extern bool opd2404_gop_asleep(void) __attribute__((weak_import));
extern void opd2404_display_sleep_request(bool) __attribute__((weak_import));
extern unsigned opd2404_sensors_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_sensors_get_hall_sleep(void) __attribute__((weak_import));
extern void opd2404_sensors_set_hall_sleep(int) __attribute__((weak_import));
extern unsigned opd2404_haptics_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_haptics_pulse(int) __attribute__((weak_import));
extern unsigned opd2404_smc_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_volume_key_pulse(int) __attribute__((weak_import));
extern unsigned opd2404_backlight_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_backlight_get_level(int32_t *) __attribute__((weak_import));
extern int opd2404_backlight_set_level(uint32_t) __attribute__((weak_import));
extern unsigned opd2404_touch_report(char *, size_t, bool) __attribute__((weak_import));
extern unsigned opd2404_pogo_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_display_power_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_cover_wireless_cmd(const uint8_t *, size_t) __attribute__((weak_import));
extern int opd2404_pogo_pad_inject(const uint8_t *, size_t) __attribute__((weak_import));
extern int opd2404_pogo_get_power(int32_t *) __attribute__((weak_import));
extern int opd2404_pogo_set_power(int32_t) __attribute__((weak_import));
extern unsigned opd2404_bluetooth_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_wifi_power_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_wifi_sysctl_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_watchdog_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_watchdog_arm_sec(int) __attribute__((weak_import));
extern int opd2404_watchdog_trigger_test(int) __attribute__((weak_import));
extern void opd2404_pmic_wdt_disable(void) __attribute__((weak_import));
extern void opd2404_pmic_wdt_arm_emergency(uint8_t) __attribute__((weak_import));
extern void opd2404_pmic_sw_hard_reset(void) __attribute__((weak_import));
extern void opd2404_sdi_disable_atomic(void) __attribute__((weak_import));
extern unsigned opd2404_pmic_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_fastchg_get_enable(void) __attribute__((weak_import));
extern uint64_t opd2404_cpu_id_regs[8][12] __attribute__((weak_import));
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern int opd2404_fastchg_set_enable(int) __attribute__((weak_import));
extern int opd2404_gpu_fault_reset(int) __attribute__((weak_import));
extern volatile int opd2404_ufs_zerocopy_enable __attribute__((weak_import));
extern volatile int opd2404_ufs_coherent_enable __attribute__((weak_import));
extern volatile int opd2404_ufs_async_enable __attribute__((weak_import));
extern volatile int opd2404_ufs_unmap_enable __attribute__((weak_import));
extern unsigned opd2404_ufs_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_ufs_wb_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_ufs_mcq_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_ufs_mcq_trigger(int) __attribute__((weak_import));
extern unsigned opd2404_ufs_ice_report(char *, size_t) __attribute__((weak_import));
extern int opd2404_ufs_ice_trigger(int) __attribute__((weak_import));

#include "PadCoverProtocol.h"

static int
pad_cover_wireless SYSCTL_HANDLER_ARGS
{
    if (!opd2404_cover_wireless_cmd) {
        return ENODEV;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    if (!req->newptr || req->newlen == 0 || req->newlen > kPadCoverCommandBytes) {
        return EINVAL;
    }
    uint8_t buf[kPadCoverCommandBytes];
    int error = SYSCTL_IN(req, buf, req->newlen);
    if (error) {
        return error;
    }
    return opd2404_cover_wireless_cmd(buf, req->newlen);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_cover_wireless, CTLTYPE_OPAQUE | CTLFLAG_WR | CTLFLAG_LOCKED,
    NULL, 0, pad_cover_wireless, "S", "OPD2404 dual-mode wireless cover HID bridge (root only)");

static int
pad_pogo_pad_inject SYSCTL_HANDLER_ARGS
{
    if (!opd2404_pogo_pad_inject) {
        return ENODEV;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    if (!req->newptr || req->newlen == 0 || req->newlen > 30) {
        return EINVAL;
    }
    uint8_t buf[30];
    int error = SYSCTL_IN(req, buf, req->newlen);
    if (error) {
        return error;
    }
    return opd2404_pogo_pad_inject(buf, req->newlen);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_pogo_pad_inject, CTLTYPE_OPAQUE | CTLFLAG_WR | CTLFLAG_LOCKED,
    NULL, 0, pad_pogo_pad_inject, "S", "OPD2404 pogo trackpad raw packet inject (root only)");

static int
pad_pogo_power SYSCTL_HANDLER_ARGS
{
    if (!opd2404_pogo_get_power || !opd2404_pogo_set_power) {
        return ENODEV;
    }
    int32_t value = 1;
    int error = opd2404_pogo_get_power(&value);
    if (error) {
        return error;
    }
    error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_pogo_set_power(value ? 1 : 0);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_pogo_power, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_pogo_power, "I", "OPD2404 pogo keyboard VCC power enable (1=wired auto, 0=detached/BLE)");

static int
pad_bluetooth_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!opd2404_bluetooth_report || !opd2404_bluetooth_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_bluetooth_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_bluetooth_status, "A", "OPD2404 WCN7850 Bluetooth HCI and VSC shim status");

static int
pad_input_status SYSCTL_HANDLER_ARGS
{
    char text[1536];
    size_t used = 0;
    text[0] = '\0';
    if (opd2404_touch_report && used + 1 < sizeof(text)) {
        used += opd2404_touch_report(text + used, sizeof(text) - used, false);
    }
    if (opd2404_pogo_report && used + 1 < sizeof(text)) {
        used += opd2404_pogo_report(text + used, sizeof(text) - used);
    }
    if (opd2404_display_power_report && used + 1 < sizeof(text)) {
        used += opd2404_display_power_report(text + used, sizeof(text) - used);
    }
    if (!used) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_input_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_input_status, "A", "OPD2404 touch, pogo cover, and display power status");

static int
pad_audio_status SYSCTL_HANDLER_ARGS
{
    char text[1536];
    size_t used = 0;
    text[0] = '\0';
    if (opd2404_audio_report && used + 1 < sizeof(text)) {
        used += opd2404_audio_report(text + used, sizeof(text) - used);
    }
    if (opd2404_audio_driver_report && used + 1 < sizeof(text)) {
        used += opd2404_audio_driver_report(text + used, sizeof(text) - used);
    }
    if (!used) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_audio_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_audio_status, "A", "OPD2404 LPASS audio framework readiness");

static int
pad_camera_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!opd2404_camera_report || !opd2404_camera_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_camera_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_status, "A", "OPD2404 SM8650 camera subsystem status");

static int
pad_camera_test SYSCTL_HANDLER_ARGS
{
    if (!opd2404_camera_capture_test) {
        return ENODEV;
    }
    int sel = 0;
    int error = sysctl_handle_int(oidp, &sel, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_camera_capture_test(sel);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_camera_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_test, "I", "OPD2404 trigger live camera capture (1=front, 2=rear, 10=rear stream, 11=front stream)");

static int
pad_camera_focus SYSCTL_HANDLER_ARGS
{
    if (!opd2404_camera_get_focus || !opd2404_camera_set_focus) {
        return ENODEV;
    }
    int pos = opd2404_camera_get_focus();
    int error = sysctl_handle_int(oidp, &pos, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_camera_set_focus(pos);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_camera_focus, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_focus, "I", "OPD2404 rear camera GT9772 VCM focus (-1=auto CDAF, 0..1023=manual)");

static int
pad_camera_torch SYSCTL_HANDLER_ARGS
{
    if (!opd2404_camera_get_torch || !opd2404_camera_set_torch) {
        return ENODEV;
    }
    int pct = opd2404_camera_get_torch();
    int error = sysctl_handle_int(oidp, &pct, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_camera_set_torch(pct);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_torch, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_torch, "I", "OPD2404 PM8550 rear LED torch brightness (0..100%)");

static int
pad_pencil_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!opd2404_pencil_report || !opd2404_pencil_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_pencil_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_pencil_status, "A", "OPD2404 CPS8601 stylus wireless charger status");

static int
pad_sensors_status SYSCTL_HANDLER_ARGS
{
    char text[2048];
    if (!opd2404_sensors_report || !opd2404_sensors_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_sensors_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sensors_status, "A", "OPD2404 ADSP SSC/SEE sensors and Hall lid status");

static int
pad_hall_sleep SYSCTL_HANDLER_ARGS
{
    if (!opd2404_sensors_get_hall_sleep || !opd2404_sensors_set_hall_sleep) {
        return ENODEV;
    }
    int en = opd2404_sensors_get_hall_sleep();
    int error = sysctl_handle_int(oidp, &en, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    opd2404_sensors_set_hall_sleep(en);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_hall_sleep, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_hall_sleep, "I", "OPD2404 Hall magnetic cover auto display sleep/wake (0/1)");

static int
pad_haptics_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!opd2404_haptics_report || !opd2404_haptics_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_haptics_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_haptics_status, "A", "OPD2404 PM8550B high-voltage LRA haptics status");

static int
pad_haptics_pulse SYSCTL_HANDLER_ARGS
{
    if (!opd2404_haptics_pulse) {
        return ENODEV;
    }
    int pct = 0;
    int error = sysctl_handle_int(oidp, &pct, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    int rc = opd2404_haptics_pulse(pct);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_haptics_pulse, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_haptics_pulse, "I", "OPD2404 PM8550B LRA haptics pulse test (0=stop, 1..100=strength %, root only)");

static int
pad_smc_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!opd2404_smc_report || !opd2404_smc_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_smc_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_smc_status, "A", "OPD2404 AppleSMC battery/thermal keys and unknown-key telemetry");

static int
pad_keepawake SYSCTL_HANDLER_ARGS
{
    if (!opd2404_keepawake_get || !opd2404_keepawake_set) {
        return ENODEV;
    }
    int en = opd2404_keepawake_get();
    int error = sysctl_handle_int(oidp, &en, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    opd2404_keepawake_set(en);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_keepawake, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_keepawake, "I", "OPD2404 keep-awake assertion toggle (0/1)");

static int
pad_display_sleep SYSCTL_HANDLER_ARGS
{
    if (!opd2404_gop_asleep || !opd2404_display_sleep_request) {
        return ENODEV;
    }
    int asleep = opd2404_gop_asleep() ? 1 : 0;
    int error = sysctl_handle_int(oidp, &asleep, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    opd2404_display_sleep_request(asleep != 0);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_display_sleep, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_display_sleep, "I", "OPD2404 display sleep state (0=awake, 1=asleep)");

static int
pad_camera_frame SYSCTL_HANDLER_ARGS
{
    if (!opd2404_camera_snapshot_buf) {
        return ENODEV;
    }
    size_t len = 0;
    const void *buf = opd2404_camera_snapshot_buf(&len);
    if (!buf || !len) {
        return ENOENT;
    }
    return SYSCTL_OUT(req, buf, len);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_camera_frame, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_camera_frame, "S", "OPD2404 last captured 1280x720 YUY2 camera frame");

static int
pad_usb_status SYSCTL_HANDLER_ARGS
{
    char text[1536];
    if (!opd2404_usb_report || !opd2404_usb_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_usb_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_usb_status, "A", "OPD2404 SM8650 DWC3 dual-role USB status");

static int
pad_usb_role SYSCTL_HANDLER_ARGS
{
    if (!opd2404_usb_get_role || !opd2404_usb_set_role) {
        return ENODEV;
    }
    int role = opd2404_usb_get_role();
    int error = sysctl_handle_int(oidp, &role, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_usb_set_role(role);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_usb_role, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_usb_role, "I", "OPD2404 USB role override (0=auto, 1=device, 2=host, 3=off)");

static int
pad_usb_otg SYSCTL_HANDLER_ARGS
{
    if (!opd2404_usb_otg_get_enable || !opd2404_usb_otg_set_enable) {
        return ENODEV;
    }
    int en = opd2404_usb_otg_get_enable();
    int error = sysctl_handle_int(oidp, &en, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_usb_otg_set_enable(en);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_usb_otg, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_usb_otg, "I", "OPD2404 Type-C OTG/DRP enable (0=sink-only, 1=DRP/OTG)");

static int
pad_dp_status SYSCTL_HANDLER_ARGS
{
    char text[2048];
    if (!opd2404_dp_report || !opd2404_dp_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dp_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dp_status, "A", "OPD2404 DisplayPort AltMode controller status");

static int
pad_dp_ctrl SYSCTL_HANDLER_ARGS
{
    if (!opd2404_dp_get_control || !opd2404_dp_set_control) {
        return ENODEV;
    }
    int cmd = opd2404_dp_get_control();
    int error = sysctl_handle_int(oidp, &cmd, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_dp_set_control(cmd) == 0 ? 0 : EINVAL;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dp_ctrl, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dp_ctrl, "I", "OPD2404 DisplayPort control (root only)");

static int
pad_charger_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!opd2404_pmic_report || !opd2404_pmic_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_charger_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_charger_status, "A", "OPD2404 PM8550B PMIC GLINK charger and fast-charge status");

static int
pad_fastchg_enable SYSCTL_HANDLER_ARGS
{
    if (!opd2404_fastchg_get_enable || !opd2404_fastchg_set_enable) {
        return ENODEV;
    }
    int enabled = opd2404_fastchg_get_enable();
    int error = sysctl_handle_int(oidp, &enabled, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    return opd2404_fastchg_set_enable(enabled);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_fastchg_enable, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_fastchg_enable, "I", "OPD2404 macOS PD/QC fast charging control (0=5V standard, 1=enabled)");

static int
pad_thermal_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!opd2404_thermal_report || !opd2404_thermal_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_thermal_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_thermal_status, "A", "OPD2404 SM8650 TSENS thermal sensors and mTPL pressure level");

static int
pad_buttons_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!opd2404_power_button_report || !opd2404_power_button_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_buttons_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_buttons_status, "A", "OPD2404 SPMI hardware buttons status (Power, VolUp, VolDown)");

static int
pad_button_inject SYSCTL_HANDLER_ARGS
{
    if (!opd2404_volume_key_pulse) {
        return ENODEV;
    }
    int which = 0;
    int error = sysctl_handle_int(oidp, &which, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    int rc = opd2404_volume_key_pulse(which);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_button_inject, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_button_inject, "I", "OPD2404 volume button HID pulse test (1=VolUp, 2=VolDown, root only)");

static int
pad_watchdog_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!opd2404_watchdog_report || !opd2404_watchdog_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_watchdog_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_watchdog_status, "A", "OPD2404 hardware watchdog and hang-detector status");

static int
pad_watchdog_arm_sec SYSCTL_HANDLER_ARGS
{
    if (!opd2404_watchdog_arm_sec) return ENODEV;
    int sec = 0;
    int error = sysctl_handle_int(oidp, &sec, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    int rc = opd2404_watchdog_arm_sec(sec);
    return rc == 0 ? 0 : EIO;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_watchdog_arm_sec, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_watchdog_arm_sec, "I", "OPD2404 userspace deadman watchdog seconds (0=disarm, 10..600, root only)");

static int
pad_watchdog_test SYSCTL_HANDLER_ARGS
{
    if (!opd2404_watchdog_trigger_test) return ENODEV;
    int mode = 0;
    int error = sysctl_handle_int(oidp, &mode, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    int rc = opd2404_watchdog_trigger_test(mode);
    return rc == 0 ? 0 : EINVAL;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_watchdog_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_watchdog_test, "I", "OPD2404 watchdog test (1=Bark/PMIC, 2=PADBTPAN+reset, 3=16s timer WDT, 4=10s pure PMIC HW WDT, 5=3s safe S1 bark check, root only)");

static int
pad_gpu_fault_reset SYSCTL_HANDLER_ARGS
{
    if (!opd2404_gpu_fault_reset) return ENODEV;
    int mode = 0;
    int error = sysctl_handle_int(oidp, &mode, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    return opd2404_gpu_fault_reset(mode) == 0 ? 0 : EIO;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_gpu_fault_reset, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_fault_reset, "I", "OPD2404 reset GPU SMMU context fault latch and unmask SPI (root only)");

static int
pad_ufs_zerocopy SYSCTL_HANDLER_ARGS
{
    if (!&opd2404_ufs_zerocopy_enable) return ENODEV;
    int val = __atomic_load_n(&opd2404_ufs_zerocopy_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_ufs_zerocopy_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_zerocopy, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_zerocopy, "I", "OPD2404 UFS zero-copy PRD DMA enable (0=bounce buffer, 1=zero-copy, root only)");

static int
pad_ufs_coherent SYSCTL_HANDLER_ARGS
{
    if (!&opd2404_ufs_coherent_enable) return ENODEV;
    int val = __atomic_load_n(&opd2404_ufs_coherent_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_ufs_coherent_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_coherent, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_coherent, "I", "OPD2404 UFS hardware IO-coherent DMA enable (root only)");

static int
pad_ufs_stats SYSCTL_HANDLER_ARGS
{
    if (!opd2404_ufs_report) return ENODEV;
    char buf[1280];
    unsigned len = opd2404_ufs_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_stats, "A", "OPD2404 UFS link, slots, coherence and I/O statistics");

static int
pad_ufs_async SYSCTL_HANDLER_ARGS
{
    if (!&opd2404_ufs_async_enable) return ENODEV;
    int val = __atomic_load_n(&opd2404_ufs_async_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_ufs_async_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_async, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_async, "I", "OPD2404 UFS non-blocking async I/O enable (root only)");

static int
pad_ufs_wb SYSCTL_HANDLER_ARGS
{
    if (!opd2404_ufs_wb_report) return ENODEV;
    char buf[768];
    unsigned len = opd2404_ufs_wb_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_wb, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_wb, "A", "OPD2404 UFS 4.0 WriteBooster SLC cache status");

static int
pad_ufs_mcq SYSCTL_HANDLER_ARGS
{
    if (!opd2404_ufs_mcq_report) return ENODEV;
    char buf[1024];
    unsigned len = opd2404_ufs_mcq_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_mcq, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_mcq, "A", "OPD2404 UFS 4.0 Multi-Circular Queue status");

static int
pad_ufs_ice SYSCTL_HANDLER_ARGS
{
    if (!opd2404_ufs_ice_report) return ENODEV;
    char buf[1024];
    unsigned len = opd2404_ufs_ice_report(buf, sizeof(buf));
    return SYSCTL_OUT(req, buf, len + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_ice, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_ice, "A", "OPD2404 SM8650 UFS Inline Crypto Engine status");

static int
pad_ufs_mcq_enable SYSCTL_HANDLER_ARGS
{
    if (!opd2404_ufs_mcq_trigger) return ENODEV;
    int mode = 0;
    int error = sysctl_handle_int(oidp, &mode, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!mode) return 0;
    int rc = opd2404_ufs_mcq_trigger(mode);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_mcq_enable, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_mcq_enable, "I", "OPD2404 UFS 4.0 MCQ live activation trigger (root only)");

static int
pad_ufs_ice_test SYSCTL_HANDLER_ARGS
{
    if (!opd2404_ufs_ice_trigger) return ENODEV;
    int run = 0;
    int error = sysctl_handle_int(oidp, &run, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!run) return 0;
    int rc = opd2404_ufs_ice_trigger(run);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_ufs_ice_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_ufs_ice_test, "I", "OPD2404 UFS ICE init & AES-256-XTS self-test trigger (1=init, 2=selftest, 3=cge+selftest)");

static int
pad_hw_probe SYSCTL_HANDLER_ARGS
{
    char buf[2048];
    const int32_t psci_ver = (int32_t)pad_psci_smc2(0x84000000ull, 0);
    int32_t psci_cpu_susp = -1, psci_set_mode = -1, psci_sys_susp = -1;
    if (psci_ver >= 0x10000) {
        psci_cpu_susp = (int32_t)pad_psci_smc2(0x8400000aull, 0xc4000001ull);
        psci_set_mode = (int32_t)pad_psci_smc2(0x8400000aull, 0x8400000full);
        psci_sys_susp = (int32_t)pad_psci_smc2(0x8400000aull, 0xc400000eull);
    }
    static vm_offset_t rpmh_sram_va = 0;
    if (!rpmh_sram_va) {
        rpmh_sram_va = ml_io_map(0x0c3f0000ull, 0x1000);
    }
    uint32_t sram[8] = {0};
    if (rpmh_sram_va) {
        const volatile uint32_t *p = (const volatile uint32_t *)rpmh_sram_va;
        for (unsigned i = 0; i < 8; ++i) sram[i] = p[i];
    }
    int n = snprintf(buf, sizeof(buf),
        "psci: ver=0x%x cpu_suspend=0x%x set_mode=0x%x sys_suspend=0x%x\n"
        "rpmh_sram@c3f0000: %08x %08x %08x %08x %08x %08x %08x %08x\n",
        (unsigned)psci_ver, (unsigned)psci_cpu_susp, (unsigned)psci_set_mode, (unsigned)psci_sys_susp,
        sram[0], sram[1], sram[2], sram[3], sram[4], sram[5], sram[6], sram[7]);
    if (&opd2404_cpu_id_regs && n > 0 && (size_t)n < sizeof(buf)) {
        for (unsigned c = 0; c < 8 && (size_t)n < sizeof(buf); ++c) {
            const uint64_t *r = opd2404_cpu_id_regs[c];
            if (!r[0]) continue;
            const unsigned pmuver = (unsigned)((r[8] >> 8) & 0xfu);
            const unsigned pmcr_n = (unsigned)((r[9] >> 11) & 0x1fu);
            const unsigned api = (unsigned)((r[3] >> 8) & 0xfu);
            const unsigned apa = (unsigned)((r[3] >> 4) & 0xfu);
            const unsigned apa3 = (unsigned)((r[4] >> 12) & 0xfu);
            const unsigned specres = (unsigned)((r[3] >> 40) & 0xfu);
            const int w = snprintf(buf + n, sizeof(buf) - (size_t)n,
                "cpu%u: midr=%08llx isar1=%016llx isar2=%016llx dfr0=%016llx pmuv=%u pmcr=%08llx(N=%u) pac=%u/%u/%u specres=%u tcr=%016llx sctlr=%016llx\n",
                c, (unsigned long long)r[0], (unsigned long long)r[3], (unsigned long long)r[4],
                (unsigned long long)r[8], pmuver, (unsigned long long)r[9], pmcr_n,
                api, apa, apa3, specres, (unsigned long long)r[10], (unsigned long long)r[11]);
            if (w > 0) n += w;
        }
    }
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, (size_t)n + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_hw_probe, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_hw_probe, "A", "OPD2404 Stage 0 read-only PSCI, RPMh stats SRAM, and per-CPU ARMv9.2/PMUv3 probe");

static int
pad_brightness SYSCTL_HANDLER_ARGS
{
    if (!opd2404_backlight_get_level || !opd2404_backlight_set_level) {
        return ENODEV;
    }
    int32_t level = 0;
    if (!req->newptr) {
        int rc = opd2404_backlight_get_level(&level);
        if (rc) return rc < 0 ? -rc : EIO;
        return SYSCTL_OUT(req, &level, sizeof(level));
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    int error = SYSCTL_IN(req, &level, sizeof(level));
    if (error) return error;
    if (level < 0 || level > 2047) return EINVAL;
    int rc = opd2404_backlight_set_level((uint32_t)level);
    return rc == 0 ? 0 : (rc < 0 ? -rc : EIO);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_brightness, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_brightness, "I", "OPD2404 dual-KTZ8866 panel brightness (0..2047)");

static int
pad_backlight_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!opd2404_backlight_report || !opd2404_backlight_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_backlight_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_backlight_status, "A", "OPD2404 dual-KTZ8866 backlight hardware status");

static int
pad_cpufreq_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!opd2404_cpufreq_report || !opd2404_cpufreq_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_cpufreq_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_cpufreq_status, "A", "OPD2404 SM8650 4-domain EPSS CPU and L3 DVFS status");

static int
pad_cpu_idle_status SYSCTL_HANDLER_ARGS
{
    char text[2048];
    if (!opd2404_cpu_idle_report || !opd2404_cpu_idle_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_cpu_idle, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_cpu_idle_status, "A", "OPD2404 SM8650 CPU hardware deep idle (PSCI C4 / broadcast timer) status");

static int
pad_sleep_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    if (!opd2404_sleep_report || !opd2404_sleep_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_sleep_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sleep_status, "A", "OPD2404 IOPMrootDomain platform sleep status and wake counters");

static int
pad_sleep_wake_after SYSCTL_HANDLER_ARGS
{
    int val = (&armcpu_sleep_get_wake_after != NULL) ? (int)armcpu_sleep_get_wake_after() : 0;
    int err = sysctl_handle_int(oidp, &val, 0, req);
    if (err || !req->newptr) return err;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 86400) return EINVAL;
    if (&armcpu_sleep_set_wake_after == NULL) return ENODEV;
    armcpu_sleep_set_wake_after((uint32_t)val);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_sleep_wake_after, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_sleep_wake_after, "I", "OPD2404 platform sleep automatic timer wake-after seconds (0=off)");

static int
pad_sleep_test SYSCTL_HANDLER_ARGS
{
    int val = 0;
    int err = sysctl_handle_int(oidp, &val, 0, req);
    if (err || !req->newptr) return err;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!opd2404_sleep_trigger_timed) return ENODEV;
    if (val <= 0) return EINVAL;
    int rc = opd2404_sleep_trigger_timed(val);
    return rc < 0 ? -rc : 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_sleep_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_sleep_test, "I", "Trigger timed OPD2404 platform sleep for N seconds");

static int
pad_iris33_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (!opd2404_iris33_report) {
        strlcpy(text, "disabled\n", sizeof(text));
    } else if (!opd2404_iris33_report(text, sizeof(text))) {
        strlcpy(text, "pending\n", sizeof(text));
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_iris33_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_iris33_status, "A", "OPD2404 IRIS33 firmware and HFI startup status");

static int
pad_wifi_status SYSCTL_HANDLER_ARGS
{
    char text[4096];
    unsigned used = 0;
    text[0] = '\0';
    if (opd2404_wifi_power_report) {
        used += opd2404_wifi_power_report(text, sizeof(text));
    }
    if (!opd2404_wifi_sysctl_report) {
        if (!used) {
            strlcpy(text, "disabled\n", sizeof(text));
        }
    } else {
        unsigned added = opd2404_wifi_sysctl_report(text + used, sizeof(text) - used);
        if (!added && !used) {
            strlcpy(text, "pending\n", sizeof(text));
        } else if (!added && used < sizeof(text)) {
            strlcat(text, "OPD2404 ath12k: pending\n", sizeof(text));
        }
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_wifi_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_wifi_status, "A", "OPD2404 WCN7850 ath12k runtime, DP ring and recent log status");

/* Batch 1 + Batch 2 telemetry & live A/B switches */
uint64_t opd2404_aks_stats[6];
uint64_t opd2404_display_pacing[12];
int opd2404_timed_present_mode = 1;
int opd2404_relbuf_notify_mode = 1;
int opd2404_panel_active_hz = 120;
int opd2404_panel_auto_hz = 0;
int opd2404_panel_auto_min_hz = 30;
uint32_t opd2404_panel_hz_switches = 0;
/* [0]=up, [1]=dn, [2]=video, [3]=max_hold_us, [4]=confirm_fails, [5]=input_wakes, [6..12]=residency_ms(30,48,50,60,90,120,144) */
uint64_t opd2404_panel_auto_stats[16];
uint32_t opd2404_dpu_detach_stats[52];
int opd2404_dpu_ubwc_scanout = 2;
uint32_t opd2404_dpu_ubwc_flips = 0;
extern int opd2404_panel_set_hz(int hz) __attribute__((weak_import));

static int
pad_panel_hz SYSCTL_HANDLER_ARGS
{
    int value = __atomic_load_n(&opd2404_panel_active_hz, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) {
        return error;
    }
    if (proc_suser(current_proc()) != 0) {
        return EPERM;
    }
    if (!opd2404_panel_set_hz) {
        return ENODEV;
    }
    if (value != 0 && value != 30 && value != 48 && value != 50 && value != 60 &&
        value != 90 && value != 120 && value != 144) {
        return EINVAL;
    }
    int rc = opd2404_panel_set_hz(value);
    return rc == 0 ? 0 : EIO;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_panel_hz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_panel_hz, "I", "OPD2404 CSOT refresh (0=auto, 30/48/50/60/90/120/144 Hz)");

extern int opd2404_panel_set_cabc(unsigned) __attribute__((weak_import));
extern int opd2404_dpu_capture(unsigned, uint16_t *, unsigned, unsigned) __attribute__((weak_import));
static int
pad_panel_cabc SYSCTL_HANDLER_ARGS
{
    static int last;
    int value = __atomic_load_n(&last, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc())) return EPERM;
    if (value < 0 || value > 3) return EINVAL;
    if (!opd2404_panel_set_cabc) return ENODEV;
    if (opd2404_panel_set_cabc((unsigned)value)) return EIO;
    __atomic_store_n(&last, value, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_panel_cabc, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_panel_cabc, "I", "CSOT CABC (0 off, 1 UI, 2 still, 3 video)");

static int
pad_dpu_writeback SYSCTL_HANDLER_ARGS
{
    int value = 0;
    int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc())) return EPERM;
    if (value < 1 || value > 6) return EINVAL;
    if (!opd2404_dpu_capture) return ENODEV;
    return opd2404_dpu_capture((unsigned)value-1, NULL, 0, 0) ? EIO : 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_writeback, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_writeback, "I", "Verify one concurrent writeback (1 mixer, 2 DSPP, add 2 for trace or 4 for full-frame hashes)");

static int
pad_psci_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    const uint32_t ver = (uint32_t)pad_psci_smc2(0x84000000ULL, 0);
    const int32_t f_suspend = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC4000001ULL);
    const int32_t f_setmode = (int32_t)pad_psci_smc2(0x8400000AULL, 0x8400000EULL);
    const int32_t f_res = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC4000010ULL);
    const int32_t f_cnt = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC4000011ULL);
    const int32_t f_syssusp = (int32_t)pad_psci_smc2(0x8400000AULL, 0xC400000EULL);
    const int32_t f_cpuoff = (int32_t)pad_psci_smc2(0x8400000AULL, 0x84000002ULL);
    snprintf(text, sizeof(text),
        "psci: ver=%u.%u (%#x) cpu_suspend=%#x set_suspend_mode=%#x stat_res=%#x stat_cnt=%#x sys_suspend=%#x cpu_off=%#x\n",
        ver >> 16, ver & 0xffffu, ver,
        (unsigned)f_suspend, (unsigned)f_setmode, (unsigned)f_res, (unsigned)f_cnt,
        (unsigned)f_syssusp, (unsigned)f_cpuoff);
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_psci_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_psci_status, "A", "OPD2404 SM8650 PSCI 1.0 read-only capability probe");

extern unsigned armcpu_pad_sgi_probe(char *out, unsigned size) __attribute__((weak_import));

static int
pad_sgi_probe SYSCTL_HANDLER_ARGS
{
    char text[768];
    if (&armcpu_pad_sgi_probe) {
        armcpu_pad_sgi_probe(text, sizeof(text));
    } else {
        snprintf(text, sizeof(text), "unavailable\n");
    }
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_sgi_probe, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sgi_probe, "A", "OPD2404 GICv3 hardware SGI1R probe and live IPI fastpath");

uint64_t opd2404_clutch_ageout_stats[3];
void sheng_sched_note_gpu_client_thread(void);
void sheng_sched_note_gpu_client_thread(void) {}
extern uint64_t opd2404_conn_tg_count __attribute__((weak_import));
extern char opd2404_conn_tg_names[256] __attribute__((weak_import));
extern uint32_t opd2404_display_cadence[11] __attribute__((weak_import));
extern uint32_t opd2404_vblank_stats[6] __attribute__((weak_import));
extern uint64_t opd2404_present_us[2] __attribute__((weak_import));
extern uint32_t opd2404_direct_latches __attribute__((weak_import));

static int
pad_sched_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    const uint64_t total = &opd2404_clutch_ageout_stats ? __atomic_load_n(&opd2404_clutch_ageout_stats[0], __ATOMIC_RELAXED) : 0;
    const uint64_t rescued = &opd2404_clutch_ageout_stats ? __atomic_load_n(&opd2404_clutch_ageout_stats[1], __ATOMIC_RELAXED) : 0;
    const uint64_t nonzero = &opd2404_clutch_ageout_stats ? __atomic_load_n(&opd2404_clutch_ageout_stats[2], __ATOMIC_RELAXED) : 0;
    const uint64_t conn_cnt = &opd2404_conn_tg_count ? __atomic_load_n(&opd2404_conn_tg_count, __ATOMIC_RELAXED) : 0;
    const char *names = (&opd2404_conn_tg_names && opd2404_conn_tg_names[0]) ? opd2404_conn_tg_names : "none";
    snprintf(text, sizeof(text),
        "clutch_ageout: total=%llu zero_blocked_rescued=%llu nonzero=%llu | conn_tg: count=%llu daemons=%s\n",
        (unsigned long long)total, (unsigned long long)rescued, (unsigned long long)nonzero,
        (unsigned long long)conn_cnt, names);
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_sched_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_sched_status, "A", "OPD2404 sched_clutch ageout rescue and connectivity TG isolation stats");

static int
pad_aks_status SYSCTL_HANDLER_ARGS
{
    char text[256];
    snprintf(text, sizeof(text),
        "aks: total=%llu new_sel=%llu unsupported=%llu last_unsup=%llu notify_state=%llu cfg31=%llu\n",
        (unsigned long long)__atomic_load_n(&opd2404_aks_stats[0], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_aks_stats[1], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_aks_stats[2], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_aks_stats[3], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_aks_stats[4], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_aks_stats[5], __ATOMIC_RELAXED));
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_aks_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_aks_status, "A", "OPD2404 AppleKeyStore selector completion telemetry");

static int
pad_display_pacing_status SYSCTL_HANDLER_ARGS
{
    char text[768];
    uint64_t meas_ns = 0, nom_ns = 0;
    const uint64_t meas_ticks = __atomic_load_n(&opd2404_display_pacing[8], __ATOMIC_RELAXED);
    const uint64_t nom_ticks = __atomic_load_n(&opd2404_display_pacing[9], __ATOMIC_RELAXED);
    if (meas_ticks) absolutetime_to_nanoseconds(meas_ticks, &meas_ns);
    if (nom_ticks) absolutetime_to_nanoseconds(nom_ticks, &nom_ns);
    const uint32_t latches = &opd2404_direct_latches ? __atomic_load_n(&opd2404_direct_latches, __ATOMIC_RELAXED) : 0;
    const uint64_t pres_us = &opd2404_present_us ? __atomic_load_n(&opd2404_present_us[1], __ATOMIC_RELAXED) : 0;
    const uint32_t c_streak = &opd2404_display_cadence ? __atomic_load_n(&opd2404_display_cadence[0], __ATOMIC_RELAXED) : 0;
    const uint32_t c_max = &opd2404_display_cadence ? __atomic_load_n(&opd2404_display_cadence[1], __ATOMIC_RELAXED) : 0;
    const uint32_t c_consec = &opd2404_display_cadence ? __atomic_load_n(&opd2404_display_cadence[2], __ATOMIC_RELAXED) : 0;
    const uint32_t c_miss_b = &opd2404_display_cadence ? __atomic_load_n(&opd2404_display_cadence[3], __ATOMIC_RELAXED) : 0;
    const uint32_t c_miss_a = &opd2404_display_cadence ? __atomic_load_n(&opd2404_display_cadence[4], __ATOMIC_RELAXED) : 0;
    const uint32_t c_miss_2 = &opd2404_display_cadence ? __atomic_load_n(&opd2404_display_cadence[5], __ATOMIC_RELAXED) : 0;
    const uint32_t vb_irq = &opd2404_vblank_stats ? __atomic_load_n(&opd2404_vblank_stats[1], __ATOMIC_RELAXED) : 0;
    const uint32_t vb_hw = &opd2404_vblank_stats ? __atomic_load_n(&opd2404_vblank_stats[3], __ATOMIC_RELAXED) : 0;
    const uint32_t vb_tm = &opd2404_vblank_stats ? __atomic_load_n(&opd2404_vblank_stats[5], __ATOMIC_RELAXED) : 0;
    snprintf(text, sizeof(text),
        "relbuf(en=%d): sent=%llu no_client=%llu err=%llu\n"
        "timed(en=%d): nonzero=%llu due=%llu early=%llu needs_phase=%llu unphased=%llu latchup_broken=%llu bypass=%llu period_us=%llu/%llu\n"
        "cadence: latches=%u avg_present_us=%llu streak=%u max=%u consec=%u miss(b=%u,a=%u,both=%u) vblank(irq=%u,hw=%u,tm=%u) panel_hz=%d(auto=%d,min=%d,sw=%u)\n"
        "promotion: up=%llu dn=%llu vid=%llu wake=%llu max_hold_us=%llu cfail=%llu res_ms(30=%llu,48=%llu,50=%llu,60=%llu,90=%llu,120=%llu,144=%llu)\n",
        __atomic_load_n(&opd2404_relbuf_notify_mode, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[0], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[1], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[2], __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_timed_present_mode, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[10], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[3], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[4], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[5], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[6], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[7], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_display_pacing[11], __ATOMIC_RELAXED),
        (unsigned long long)(meas_ns / 1000ULL), (unsigned long long)(nom_ns / 1000ULL),
        latches, latches ? (unsigned long long)(pres_us / latches) : 0ULL,
        c_streak, c_max, c_consec, c_miss_b, c_miss_a, c_miss_2, vb_irq, vb_hw, vb_tm,
        __atomic_load_n(&opd2404_panel_active_hz, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_panel_auto_hz, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_panel_auto_min_hz, __ATOMIC_RELAXED),
        __atomic_load_n(&opd2404_panel_hz_switches, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[0], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[1], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[2], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[5], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[3], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[4], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[6], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[7], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[8], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[9], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[10], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[11], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&opd2404_panel_auto_stats[12], __ATOMIC_RELAXED));
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_display_pacing, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_display_pacing_status, "A", "OPD2404 display relbuf_info, timed present, and ProMotion cadence stats");

static int
pad_panel_auto_min_hz SYSCTL_HANDLER_ARGS
{
    int val = __atomic_load_n(&opd2404_panel_auto_min_hz, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val != 30 && val != 60) return EINVAL;
    __atomic_store_n(&opd2404_panel_auto_min_hz, val, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_panel_auto_min_hz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_panel_auto_min_hz, "I", "OPD2404 ProMotion auto-Hz minimum idle refresh rate (30 or 60)");

static int
pad_dpu_detach_status SYSCTL_HANDLER_ARGS
{
    char text[1024];
    uint32_t s[52];
    for (unsigned i = 0; i < 52; ++i)
        s[i] = __atomic_load_n(&opd2404_dpu_detach_stats[i], __ATOMIC_RELAXED);
    snprintf(text, sizeof(text),
        "accept(full=%u detach1=%u two_layer=%u) flips(detach1=%u two_layer=%u) reject(total=%u reason=%u upd=%#x dis=%#x bg=%#x opt=%#x/%#x/%#x layers=%#x)\n"
        "last_l0: surf=%ux%u fmt=%#x stride=%u src=(%u,%u,%u,%u) dst=(%u,%u,%u,%u)\n"
        "last_l1: surf=%ux%u src=(%u,%u,%u,%u) dst=(%u,%u,%u,%u)\n"
        "hw_snap: ctl_layer=(%#x,%#x,%#x,%#x) qseed_ver=%#x qseed_op=%#x vig1_out_xy=%#x lm0_b3_op=%#x\n"
        "diag: multi_calls=%u multi_fail=%u kick_ext_fail=%u kick_ext_info=%#x dslot_calls=%u dslot_fail=%u dslot_info=%#x cand_info=%#x\n",
        s[0], s[1], s[32], s[2], s[33], s[3], s[4], s[5], s[6], s[7], s[8], s[9], s[10], s[11],
        s[20], s[21], s[22], s[23], s[12], s[13], s[14], s[15], s[16], s[17], s[18], s[19],
        s[34], s[35], s[36], s[37], s[38], s[39], s[40], s[41], s[42], s[43],
        s[24], s[25], s[26], s[27], s[28], s[29], s[30], s[31],
        s[44], s[45], s[46], s[47], s[48], s[49], s[50], s[51]);
    return SYSCTL_OUT(req, text, strlen(text) + 1);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_detach, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_detach_status, "A", "OPD2404 DPU direct-scanout detached layer and QSEED4 telemetry");

extern int opd2404_dpu_regs_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_dpu_power_report(char *, size_t) __attribute__((weak_import));
extern unsigned opd2404_dpu_dump_report(char *, size_t) __attribute__((weak_import));
extern volatile int opd2404_dpu_qos_enable __attribute__((weak_import));
extern volatile int opd2404_dpu_dvfs_enable __attribute__((weak_import));
extern volatile int opd2404_dpu_deep_sleep_enable __attribute__((weak_import));
extern volatile int opd2404_dpu_mdp_override_khz __attribute__((weak_import));
extern uint32_t opd2404_dpu_read_mdp_khz(void) __attribute__((weak_import));
extern bool opd2404_dpu_set_mdp_khz(uint32_t) __attribute__((weak_import));
extern int opd2404_dpu_cold_reset_run(void) __attribute__((weak_import));
extern int opd2404_dpu_set_hsic_run(uint32_t) __attribute__((weak_import));
extern int opd2404_dpu_set_dither_run(unsigned) __attribute__((weak_import));
extern int opd2404_dpu_set_igc_run(unsigned) __attribute__((weak_import));
extern int opd2404_dpu_set_gamut_run(unsigned) __attribute__((weak_import));
extern int opd2404_dpu_set_dim_run(uint32_t) __attribute__((weak_import));
static uint32_t pad_dpu_cur_dim = 0;
volatile int opd2404_dpu_gc_override = 0;
volatile int opd2404_dpu_wide_scanout = 1;
static int pad_dpu_cur_hsic = 0;
static int pad_dpu_cur_dither = 4;
static int pad_dpu_cur_igc = 0;
static int pad_dpu_cur_gamut = 0;

static int
pad_dpu_regs_status SYSCTL_HANDLER_ARGS
{
    enum { capacity = 16384 };
    char *text = kalloc_data(capacity, Z_WAITOK | Z_ZERO);
    if (!text) return ENOMEM;
    if (!opd2404_dpu_regs_report || !opd2404_dpu_regs_report(text, capacity)) {
        strlcpy(text, "unavailable\n", capacity);
    }
    int error = SYSCTL_OUT(req, text, strlen(text) + 1);
    kfree_data(text, capacity);
    return error;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_regs, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_regs_status, "A", "OPD2404 DPU boot vs live hardware register dump");

static int
pad_dpu_power_status SYSCTL_HANDLER_ARGS
{
    enum { capacity = 4096 };
    char *text = kalloc_data(capacity, Z_WAITOK | Z_ZERO);
    if (!text) return ENOMEM;
    if (!opd2404_dpu_power_report || !opd2404_dpu_power_report(text, capacity)) {
        strlcpy(text, "unavailable\n", capacity);
    }
    int error = SYSCTL_OUT(req, text, strlen(text) + 1);
    kfree_data(text, capacity);
    return error;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_power, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_power_status, "A", "OPD2404 DPU power, clock, VBIF and QoS status");

static int
pad_dpu_dump_status SYSCTL_HANDLER_ARGS
{
    enum { capacity = 65536 };
    char *text = kalloc_data(capacity, Z_WAITOK | Z_ZERO);
    if (!text) return ENOMEM;
    if (!opd2404_dpu_dump_report || !opd2404_dpu_dump_report(text, capacity)) {
        strlcpy(text, "unavailable\n", capacity);
    }
    int error = SYSCTL_OUT(req, text, strlen(text) + 1);
    kfree_data(text, capacity);
    return error;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_dump, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dump_status, "A", "OPD2404 guarded DPU/DISPCC/DSI/PHY/VBIF/cmd-db register dump");

static int
pad_dpu_qos_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&opd2404_dpu_qos_enable) return ENODEV;
    int val = __atomic_load_n(&opd2404_dpu_qos_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_dpu_qos_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_qos, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_qos_sysctl, "I", "OPD2404 DPU stock-FDT VBIF/SSPP/WB QoS programming enable (0/1)");

static int
pad_dpu_dvfs_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&opd2404_dpu_dvfs_enable) return ENODEV;
    int val = __atomic_load_n(&opd2404_dpu_dvfs_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_dpu_dvfs_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    if (!val && opd2404_dpu_set_mdp_khz) (void)opd2404_dpu_set_mdp_khz(514000u);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_dvfs, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dvfs_sysctl, "I", "OPD2404 DPU automatic MDP DVFS enable (0/1)");

static int
pad_dpu_mdp_khz_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&opd2404_dpu_mdp_override_khz) return ENODEV;
    int val = opd2404_dpu_read_mdp_khz ? (int)opd2404_dpu_read_mdp_khz() : 0;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 600000) return EINVAL;
    __atomic_store_n(&opd2404_dpu_mdp_override_khz, val, __ATOMIC_RELEASE);
    if (val > 0 && opd2404_dpu_set_mdp_khz) {
        if (!opd2404_dpu_set_mdp_khz((uint32_t)val)) return EIO;
    }
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_mdp_khz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_mdp_khz_sysctl, "I", "OPD2404 DPU MDP core clock in kHz (read=live, write=override, 0=auto)");

static int
pad_dpu_deep_sleep_sysctl SYSCTL_HANDLER_ARGS
{
    if (!&opd2404_dpu_deep_sleep_enable) return ENODEV;
    int val = __atomic_load_n(&opd2404_dpu_deep_sleep_enable, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_dpu_deep_sleep_enable, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_deep_sleep, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_deep_sleep_sysctl, "I", "OPD2404 DPU MDSS_CORE_GDSC + DSI PHY deep sleep collapse enable (0/1)");

static int
pad_dpu_cold_reset_sysctl SYSCTL_HANDLER_ARGS
{
    int val = 0;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val != 1) return EINVAL;
    if (!opd2404_dpu_cold_reset_run) return ENODEV;
    return opd2404_dpu_cold_reset_run() ? EIO : 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_cold_reset, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_cold_reset_sysctl, "I", "OPD2404 DPU trigger full GDSC+PHY+panel cold reset cycle (write 1)");

static int
pad_dpu_gc_override_sysctl SYSCTL_HANDLER_ARGS
{
    int val = __atomic_load_n(&opd2404_dpu_gc_override, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_dpu_gc_override, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_gc_override, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_gc_override_sysctl, "I", "OPD2404 DPU allow overriding active firmware DSPP GC LUT (0/1)");

static int
pad_dpu_wide_scanout_sysctl SYSCTL_HANDLER_ARGS
{
    int val = __atomic_load_n(&opd2404_dpu_wide_scanout, __ATOMIC_ACQUIRE);
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    __atomic_store_n(&opd2404_dpu_wide_scanout, val ? 1 : 0, __ATOMIC_RELEASE);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_wide_scanout, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_wide_scanout_sysctl, "I", "OPD2404 DPU zero-copy 10-bit (l10r) and FP16 (RGhA) direct scanout (0/1)");

static int
pad_dpu_hsic_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_hsic;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!opd2404_dpu_set_hsic_run) return ENODEV;
    if (opd2404_dpu_set_hsic_run((uint32_t)val)) return EIO;
    pad_dpu_cur_hsic = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_hsic, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_hsic_sysctl, "I", "OPD2404 DSPP PA HSIC packed signed bytes (hue|sat<<8|val<<16|cont<<24)");

static int
pad_dpu_dither_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_dither;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 4) return EINVAL;
    if (!opd2404_dpu_set_dither_run) return ENODEV;
    if (opd2404_dpu_set_dither_run((unsigned)val)) return EIO;
    pad_dpu_cur_dither = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_dither, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dither_sysctl, "I", "OPD2404 DSPP+PP dither mode (0=off, 1=spatial, 2=temporal, 3=luma, 4=auto)");

static int
pad_dpu_igc_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_igc;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 4) return EINVAL;
    if (!opd2404_dpu_set_igc_run) return ENODEV;
    if (opd2404_dpu_set_igc_run((unsigned)val)) return EIO;
    pad_dpu_cur_igc = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_igc, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_igc_sysctl, "I", "OPD2404 DSPP IGC v4.0 LUTDMA mode (0=off, 1=identity, 2=gamma2, 3=qdcm_std, 4=qdcm_hdr)");

static int
pad_dpu_gamut_sysctl SYSCTL_HANDLER_ARGS
{
    int val = pad_dpu_cur_gamut;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (val < 0 || val > 4) return EINVAL;
    if (!opd2404_dpu_set_gamut_run) return ENODEV;
    if (opd2404_dpu_set_gamut_run((unsigned)val)) return EIO;
    pad_dpu_cur_gamut = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_gamut, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_gamut_sysctl, "I", "OPD2404 DSPP 3D Gamut v4.3 LUTDMA mode (0=off, 1=identity, 2=warm, 3=qdcm_std, 4=qdcm_hdr)");

static int
pad_dpu_dim_sysctl SYSCTL_HANDLER_ARGS
{
    uint32_t val = pad_dpu_cur_dim;
    int error = sysctl_handle_int(oidp, &val, 0, req);
    if (error || !req->newptr) return error;
    if (proc_suser(current_proc()) != 0) return EPERM;
    if (!opd2404_dpu_set_dim_run) return ENODEV;
    if (opd2404_dpu_set_dim_run(val)) return EIO;
    pad_dpu_cur_dim = val;
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_dim, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_dim_sysctl, "IU", "DPU LM dim overlay ARGB");

extern bool opd2404_dpu_ubwc_ready(void) __attribute__((weak_import));
static int
pad_dpu_ubwc_scanout_sysctl SYSCTL_HANDLER_ARGS
{
    int requested = 0, changed = 0;
    const bool ready = opd2404_dpu_ubwc_ready && opd2404_dpu_ubwc_ready();
    int active = ready ? __atomic_load_n(&opd2404_dpu_ubwc_scanout, __ATOMIC_RELAXED) : 0;
    const int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) return error;
    if (requested < 0 || requested > 2) return EINVAL;
    if (requested && !ready) return ENOTSUP;
    __atomic_store_n(&opd2404_dpu_ubwc_scanout, requested, __ATOMIC_RELAXED);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_ubwc_scanout, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_ubwc_scanout_sysctl, "I", "Enable OPD2404 DPU UBWC 4.0 direct scanout (0=off, 1=apps, 2=all)");

static int
pad_timed_present_sysctl SYSCTL_HANDLER_ARGS
{
    int requested = 0, changed = 0;
    int active = __atomic_load_n(&opd2404_timed_present_mode, __ATOMIC_RELAXED);
    const int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) return error;
    if (requested != 0 && requested != 1) return EINVAL;
    __atomic_store_n(&opd2404_timed_present_mode, requested, __ATOMIC_RELAXED);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_timed_present, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_timed_present_sysctl, "I", "Enable OPD2404 SwitchTimedPresent pacing");

static int
pad_relbuf_notify_sysctl SYSCTL_HANDLER_ARGS
{
    int requested = 0, changed = 0;
    int active = __atomic_load_n(&opd2404_relbuf_notify_mode, __ATOMIC_RELAXED);
    const int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) return error;
    if (requested != 0 && requested != 1) return EINVAL;
    __atomic_store_n(&opd2404_relbuf_notify_mode, requested, __ATOMIC_RELAXED);
    return 0;
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_relbuf_notify, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_relbuf_notify_sysctl, "I", "Enable OPD2404 IOMobileFramebufferRelbufInfo type-7 notifications");

#if (defined(XNU_PAD_DPU_COMMIT_ACTIVE) && XNU_PAD_DPU_COMMIT_ACTIVE) || defined(XNU_PAD_A750_GRAPHICS)
static int
pad_set_boolean(int *mode, struct sysctl_req *req)
{
    int requested = 0, changed = 0;
    int active = __atomic_load_n(mode, __ATOMIC_RELAXED);
    int error = sysctl_io_number(req, active, sizeof(active), &requested, &changed);
    if (error || !changed) {
        return error;
    }
    if (requested != 0 && requested != 1) {
        return EINVAL;
    }
    __atomic_store_n(mode, requested, __ATOMIC_RELAXED);
    return 0;
}
#endif

#if defined(XNU_PAD_DPU_COMMIT_ACTIVE) && XNU_PAD_DPU_COMMIT_ACTIVE
int opd2404_dpu_overlap_mode = 1;
int opd2404_dpu_shared_clean = 0;
int opd2404_dpu_skip_gpu_clean = 1;
int opd2404_dpu_reuse_layout = 1;
int opd2404_dpu_concurrent_wb = 1;

static int
pad_dpu_concurrent_wb SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_dpu_concurrent_wb,req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_concurrent_wb, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_concurrent_wb, "I", "Allow scanout to advance during DCWB hardware waits");

static int
pad_dpu_reuse_layout SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_dpu_reuse_layout,req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_reuse_layout, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_reuse_layout, "I", "Reuse a latched DPU layout on address-only flips");

static int
pad_dpu_skip_gpu_clean SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_dpu_skip_gpu_clean, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_skip_gpu_clean, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_skip_gpu_clean, "I", "Skip redundant CPU scanout clean when Adreno already cleaned and invalidated the surface");

static int
pad_dpu_shared_clean SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_dpu_shared_clean, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_shared_clean, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_shared_clean, "I", "Distribute remaining direct scanout cache ranges between the caller and its worker");

static int
pad_dpu_swap_overlap SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_dpu_overlap_mode, req);
}

SYSCTL_PROC(_hw, OID_AUTO, opd2404_dpu_swap_overlap, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_dpu_swap_overlap, "I", "Queue the next direct display swap while the programmed frame awaits vblank");
#endif

#if defined(XNU_PAD_A750_GRAPHICS)
int opd2404_gpu_display_wake = 1;
int opd2404_gpu_measured_bw = 1;
int opd2404_gpu_ifpc_pause = 0;
int opd2404_gpu_min_level = 0;
int opd2404_gpu_max_level = 0;
int opd2404_gpu_bcl = 0;
static int
pad_gpu_display_wake SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_gpu_display_wake, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_gpu_display_wake, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_display_wake, "I", "Wake the GPU governor on a pending 120 Hz display fence");
static int
pad_gpu_measured_bw SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_gpu_measured_bw, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_gpu_measured_bw, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_measured_bw, "I", "Use measured A750 bus traffic for GMU average bandwidth");
static int
pad_gpu_ifpc_pause SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_gpu_ifpc_pause, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_gpu_ifpc_pause, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_ifpc_pause, "I", "Hold GMU keepalive to pause A750 IFPC");
static int
pad_gpu_bcl SYSCTL_HANDLER_ARGS
{
    return pad_set_boolean(&opd2404_gpu_bcl, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_gpu_bcl, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_bcl, "I", "Enable GMU BCL feature control");
static int
pad_gpu_level_bound(int *slot, struct sysctl_req *req)
{
    int value = __atomic_load_n(slot, __ATOMIC_RELAXED);
    const int error = sysctl_handle_int(NULL, &value, 0, req);
    if (error || !req->newptr) return error;
    if (value < 0 || value > 12) return EINVAL;
    __atomic_store_n(slot, value, __ATOMIC_RELAXED);
    return 0;
}
static int
pad_gpu_min_level SYSCTL_HANDLER_ARGS
{
    return pad_gpu_level_bound(&opd2404_gpu_min_level, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_gpu_min_level, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_min_level, "I", "Optional minimum A750 DCVS OPP level (0=auto, 1..12)");
static int
pad_gpu_max_level SYSCTL_HANDLER_ARGS
{
    return pad_gpu_level_bound(&opd2404_gpu_max_level, req);
}
SYSCTL_PROC(_hw, OID_AUTO, opd2404_gpu_max_level, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, pad_gpu_max_level, "I", "Optional maximum A750 DCVS OPP level (0=auto, 1..12)");
#endif

static int
pad_monotonic_clock SYSCTL_HANDLER_ARGS
{
    uint64_t sample[2] = { 0 };
    size_t size = req->oldlen > sizeof(sample[0]) ? sizeof(sample) : sizeof(sample[0]);
    if (req->oldptr) {
        int error = opd2404_read_monotonic_rtc(sample);
        if (error) {
            return error;
        }
    }
    return SYSCTL_OUT(req, sample, size);
}

static long long pad_rtc_resolution_us = 1000000;
SYSCTL_OID_MANUAL(_kern, OID_AUTO, monotonicclock_rate_usecs, CTLTYPE_QUAD | CTLFLAG_RD | CTLFLAG_KERN,
    &pad_rtc_resolution_us, 0, sysctl_handle_quad, "Q", "PMK8550 counter resolution in microseconds");
SYSCTL_OID_MANUAL(_kern, OID_AUTO, monotonicclock_usecs, CTLTYPE_QUAD | CTLFLAG_RD | CTLFLAG_KERN,
    NULL, 0, pad_monotonic_clock, "Q", "PMK8550 elapsed microseconds with optional Mach time sample");

void opd2404_publish_monotonic_clock(void);
void
opd2404_publish_monotonic_clock(void)
{
    static bool published;
    if (opd2404_read_monotonic_rtc && !__atomic_exchange_n(&published, true, __ATOMIC_ACQ_REL)) {
        sysctl_register_oid(&sysctl__kern_monotonicclock_rate_usecs);
        sysctl_register_oid(&sysctl__kern_monotonicclock_usecs);
    }
}

static int
pad_halt_restart(unsigned int type)
{
    switch (type) {
    case kPEHaltCPU:
        if (opd2404_pmic_wdt_disable) {
            opd2404_pmic_wdt_disable();
        }
        return (int32_t)pad_psci_system_off();
    case kPERestartCPU:
    case kPEPanicRestartCPU:
    case kPEPanicRestartCPUNoCallouts:
        if (opd2404_pmic_wdt_arm_emergency) {
            opd2404_pmic_wdt_arm_emergency(8);
        }
        if (opd2404_sdi_disable_atomic) {
            opd2404_sdi_disable_atomic();
        }
        {
            const int32_t rc = (int32_t)pad_psci_system_reset();
            if (opd2404_pmic_wdt_arm_emergency) {
                opd2404_pmic_wdt_arm_emergency(2);
            }
            if (opd2404_pmic_sw_hard_reset) {
                opd2404_pmic_sw_hard_reset();
            }
            return rc;
        }
    default:
        return -1;
    }
}

// Called during single-threaded startup. XNU invokes the platform hook
// after its normal shutdown notifications and filesystem shutdown.
__startup_func
static void
pad_register_restart(void)
{
    if (PE_halt_restart == NULL) {
        PE_halt_restart = pad_halt_restart;
    }
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, pad_register_restart);
#endif

__startup_func
static void
pad_reset_after_page_check(void)
{
    uint64_t frequency, start, now;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r" (frequency));
    if (frequency == 0 || frequency > UINT32_MAX) {
        return;
    }

    // A dedicated first-entry image uses this delay as a signal when the
    // framebuffer is unavailable. The counter works with IRQs masked.
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r" (start));
    do {
        __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r" (now));
    } while (now - start < frequency * 8);

    const uint64_t status = pad_psci_system_reset();
    printf("OPD2404 page checkpoint: PSCI returned 0x%llx\n", (unsigned long long)status);
}

// This runs on the boot CPU after VM and the console are initialized, before
// IOKit starts the board drivers. Log the live register, not TCR_EL1_BOOT.
__startup_func
static void
pad_report_page_granules(void)
{
    int enabled = 0;
    if (!PE_parse_boot_argn("opd2404-page-diag", &enabled, sizeof(enabled)) || enabled < 1 || enabled > 2) {
        return;
    }

    uint64_t tcr, sctlr;
    __asm__ volatile("mrs %0, tcr_el1" : "=r" (tcr));
    __asm__ volatile("mrs %0, sctlr_el1" : "=r" (sctlr));
    unsigned tg0 = (tcr >> TCR_TG0_GRANULE_SHIFT) & TCR_TG0_GRANULE_MASK;
    unsigned tg1 = (tcr >> TCR_TG1_GRANULE_SHIFT) & TCR_TG1_GRANULE_MASK;
    printf("OPD2404 pages: TCR_EL1=0x%llx TG0=%u TG1=%u MMU=%u arm_shift=%u vm_shift=%d vm_bytes=%llu\n",
        (unsigned long long)tcr, tg0, tg1, (unsigned)(sctlr & 1),
        (unsigned)ARM_PGSHIFT, page_shift, (unsigned long long)page_size);

    if (enabled == 2 && tg0 == 2 && tg1 == 1 && (sctlr & 1) && ARM_PGSHIFT == 14 &&
        page_shift == 14 && page_size == 16384) {
        pad_reset_after_page_check();
    }
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, pad_report_page_granules);

void native_exit_trace(int pid, const char *name, int status);
void native_exit_trace(int pid, const char *name, int status) {
    int enabled = 0;
    if (PE_parse_boot_argn("exec-log", &enabled, sizeof(enabled)) && enabled)
        printf("OPD2404 exit: pid=%d name=%s status=%d\n", pid, name ? name : "?", status);
}

#if defined(XNU_PAD_DIRECT_UFS) && XNU_PAD_DIRECT_UFS
extern void opd2404_sample_display_wait(task_t, const char *, int, bool);
static unsigned pad_display_wait_lock;
static char pad_windowserver_wait[448];
static char pad_loginwindow_wait[448];
static char pad_kernelmanagerd_wait[448];
static char pad_user_account_updater_wait[448];
static char pad_desktop_session[128];
static char pad_windowserver_exit[160];
static char pad_loginwindow_exit[160];
static char pad_authd_exit[160];
static char pad_securityagent_exit[160];
static char pad_user_account_updater_exit[160];
static bool pad_desktop_processes_ready;

bool opd2404_desktop_processes_running(void);
bool
opd2404_desktop_processes_running(void)
{
    return __atomic_load_n(&pad_desktop_processes_ready, __ATOMIC_ACQUIRE);
}

void opd2404_note_desktop_exit(const char *, int, int, unsigned, uint64_t);
void
opd2404_note_desktop_exit(const char *name, int pid, int status, unsigned reason_namespace, uint64_t reason)
{
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("opd2404-boot-trace", &enabled, sizeof(enabled)) || enabled != 1)
        return;
    if (!strcmp(name, "WindowServer") || !strcmp(name, "loginwindow"))
        __atomic_store_n(&pad_desktop_processes_ready, false, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    char *line = pad_loginwindow_exit;
    if (!strcmp(name, "WindowServer"))
        line = pad_windowserver_exit;
    else if (!strcmp(name, "authd"))
        line = pad_authd_exit;
    else if (!strcmp(name, "SecurityAgent"))
        line = pad_securityagent_exit;
    else if (!strcmp(name, "UserAccountUpdat"))
        line = pad_user_account_updater_exit;
    snprintf(line, sizeof(pad_windowserver_exit),
        "OPD2404 desktop exit: %s pid=%d status=%#x reason=%u:%llu",
        name, pid, (unsigned)status, reason_namespace, (unsigned long long)reason);
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

void opd2404_note_display_primary_sample(const char *name, const char *line);
void
opd2404_note_display_primary_sample(const char *name, const char *line)
{
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    if (!strcmp(name, "WindowServer"))
        strlcpy(pad_windowserver_wait, line, sizeof(pad_windowserver_wait));
    if (!strcmp(name, "loginwindow"))
        strlcpy(pad_loginwindow_wait, line, sizeof(pad_loginwindow_wait));
    if (!strcmp(name, "kernelmanagerd"))
        strlcpy(pad_kernelmanagerd_wait, line, sizeof(pad_kernelmanagerd_wait));
    if (!strcmp(name, "UserAccountUpdater"))
        strlcpy(pad_user_account_updater_wait, line, sizeof(pad_user_account_updater_wait));
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

unsigned opd2404_copy_display_wait_samples(char *text, size_t capacity);
static char pad_authd_peer_lookups[4][104];

void opd2404_note_authd_peer_lookup(unsigned, int, int, unsigned, unsigned, int);
void
opd2404_note_authd_peer_lookup(unsigned kind, int caller, int target, unsigned operation,
    unsigned detail, int result)
{
    unsigned enabled = 0;
    if (kind >= sizeof(pad_authd_peer_lookups) / sizeof(pad_authd_peer_lookups[0]) ||
        !PE_parse_boot_argn("opd2404-boot-trace", &enabled, sizeof(enabled)) || enabled != 1 ||
        __atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    char *line = pad_authd_peer_lookups[kind];
    snprintf(line, sizeof(pad_authd_peer_lookups[0]),
        "OPD2404 authd peer: kind=%u caller=%d target=%d op=%u detail=%u result=%d",
        kind, caller, target, operation, detail, result);
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

unsigned
opd2404_copy_display_wait_samples(char *text, size_t capacity)
{
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return 0;
    const char *const lines[] = {pad_desktop_session, pad_user_account_updater_wait, pad_user_account_updater_exit,
        pad_windowserver_exit, pad_loginwindow_exit, pad_authd_exit, pad_securityagent_exit,
        pad_authd_peer_lookups[0], pad_authd_peer_lookups[1], pad_authd_peer_lookups[2], pad_authd_peer_lookups[3],
        pad_windowserver_wait, pad_loginwindow_wait, pad_kernelmanagerd_wait};
    size_t written = 0;
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        const size_t length = strlen(lines[i]);
        if (length && length < capacity - written) {
            memcpy(text + written, lines[i], length);
            written += length;
            text[written++] = '\n';
        }
    }
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
    return (unsigned)written;
}

struct pad_display_wait_snapshot {
    bool primary;
    int windowserver, loginwindow, finder, dock, setup, user_account_updater;
};

static int
padSampleDisplayProcess(proc_t proc, void *arg)
{
    struct pad_display_wait_snapshot *snapshot = arg;
    const char *name = proc_best_name(proc);
    const int pid = proc_pid(proc);
    if (!strcmp(name, "WindowServer")) {
        snapshot->windowserver = pid;
        opd2404_sample_display_wait(proc_task(proc), name, pid, snapshot->primary);
    } else if (!strcmp(name, "loginwindow")) {
        snapshot->loginwindow = pid;
        opd2404_sample_display_wait(proc_task(proc), name, pid, true);
    } else if (!strcmp(name, "kernelmanagerd")) {
        opd2404_sample_display_wait(proc_task(proc), name, pid, true);
    } else if (!strcmp(name, "Finder")) {
        snapshot->finder = pid;
    } else if (!strcmp(name, "Dock")) {
        snapshot->dock = pid;
    } else if (!strcmp(name, "Setup Assistant")) {
        snapshot->setup = pid;
    } else if (!strcmp(name, "UserAccountUpdater") || !strcmp(name, "UserAccountUpdat")) {
        snapshot->user_account_updater = pid;
        opd2404_sample_display_wait(proc_task(proc), "UserAccountUpdater", pid, true);
    } else if (!snapshot->primary && !strcmp(name, "clocksyncd")) {
        opd2404_sample_display_wait(proc_task(proc), name, pid, false);
    }
    return PROC_RETURNED;
}

void opd2404_display_wait_snapshot(bool primary);
void
opd2404_display_wait_snapshot(bool primary)
{
    struct pad_display_wait_snapshot snapshot = {.primary = primary};
    proc_iterate(PROC_ALLPROCLIST | PROC_NOWAITTRANS, padSampleDisplayProcess, &snapshot, NULL, NULL);
    __atomic_store_n(&pad_desktop_processes_ready,
        snapshot.windowserver && snapshot.loginwindow && snapshot.finder && snapshot.dock,
        __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&pad_display_wait_lock, 1, __ATOMIC_ACQUIRE))
        return;
    snprintf(pad_desktop_session, sizeof(pad_desktop_session),
        "OPD2404 session: WindowServer=%d loginwindow=%d Finder=%d Dock=%d SetupAssistant=%d UserAccountUpdater=%d",
        snapshot.windowserver, snapshot.loginwindow, snapshot.finder, snapshot.dock, snapshot.setup,
        snapshot.user_account_updater);
    __atomic_store_n(&pad_display_wait_lock, 0, __ATOMIC_RELEASE);
}

// Keep the last delivered exception for PID 1 while the Boot trace is enabled.
// The exit path formats it into the existing panic record.
static unsigned init_fault_enabled;
static unsigned init_fault_lock;
static uint64_t init_image_base;
static uint64_t watchdog_image_base;
static int watchdog_image_pid;
static uint64_t windowserver_image_base;
static int windowserver_image_pid;
static struct {
    unsigned valid;
    int exception;
    uint64_t code, subcode, pc, lr, sp, esr, far, slide, tcr;
    uint64_t x0, x1, x16, x17;
} init_fault;

__startup_func
static void
pad_init_fault_trace(void)
{
    PE_parse_boot_argn("opd2404-boot-trace", &init_fault_enabled, sizeof(init_fault_enabled));
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, pad_init_fault_trace);

void opd2404_note_init_exec(uint64_t image_base);
void
opd2404_note_init_exec(uint64_t image_base)
{
    if (init_fault_enabled && proc_selfpid() == 1)
        __atomic_store_n(&init_image_base, image_base, __ATOMIC_RELAXED);
}

void opd2404_note_watchdog_exec(int pid, uint64_t image_base);
void
opd2404_note_watchdog_exec(int pid, uint64_t image_base)
{
    if (!init_fault_enabled)
        return;
    __atomic_store_n(&watchdog_image_base, image_base, __ATOMIC_RELAXED);
    __atomic_store_n(&watchdog_image_pid, pid, __ATOMIC_RELEASE);
}

void opd2404_note_windowserver_exec(int pid, uint64_t image_base);
void
opd2404_note_windowserver_exec(int pid, uint64_t image_base)
{
    if (!init_fault_enabled)
        return;
    __atomic_store_n(&windowserver_image_base, image_base, __ATOMIC_RELAXED);
    __atomic_store_n(&windowserver_image_pid, pid, __ATOMIC_RELEASE);
}

void opd2404_capture_init_fault(int exception, const int64_t *codes, unsigned count,
                              void *saved_state, uint32_t slide);
void
opd2404_capture_init_fault(int exception, const int64_t *codes, unsigned count,
                          void *saved_state, uint32_t slide)
{
    if (!init_fault_enabled || proc_selfpid() != 1)
        return;
    const int type = exception & ~EXC_PTRAUTH_BIT;
    if (type != EXC_BAD_ACCESS && type != EXC_BAD_INSTRUCTION &&
        type != EXC_ARITHMETIC && type != EXC_BREAKPOINT)
        return;
    arm_saved_state_t *state = saved_state;
    if (!state || !is_saved_state64(state) ||
        __atomic_exchange_n(&init_fault_lock, 1, __ATOMIC_ACQUIRE))
        return;

    init_fault.exception = exception;
    init_fault.code = count ? (uint64_t)codes[0] : 0;
    init_fault.subcode = count > 1 ? (uint64_t)codes[1] : 0;
    init_fault.pc = get_saved_state_pc(state);
    init_fault.lr = get_saved_state_lr(state);
    init_fault.sp = get_saved_state_sp(state);
    init_fault.esr = get_saved_state_esr(state);
    init_fault.far = get_saved_state_far(state);
    init_fault.slide = slide;
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(init_fault.tcr));
    init_fault.x0 = get_saved_state_reg(state, 0);
    init_fault.x1 = get_saved_state_reg(state, 1);
    init_fault.x16 = get_saved_state_reg(state, 16);
    init_fault.x17 = get_saved_state_reg(state, 17);
    init_fault.valid = 1;
    __atomic_store_n(&init_fault_lock, 0, __ATOMIC_RELEASE);
}

static void
padAppendUserStack(char *out, size_t capacity, size_t used, uint64_t image_base)
{
    uintptr_t frames[16];
    struct backtrace_user_info info = BTUINFO_INIT;
    const unsigned count = backtrace_user(frames, sizeof(frames) / sizeof(frames[0]), NULL, &info);
    int written = snprintf(out + used, capacity - used,
        "image_base=%#llx unwind_error=%d frames=",
        image_base, info.btui_error);
    if (written < 0 || (size_t)written >= capacity - used)
        return;
    used += (size_t)written;
    for (unsigned i = 0; i < count; ++i) {
        written = snprintf(out + used, capacity - used, " %#llx", (unsigned long long)frames[i]);
        if (written < 0 || (size_t)written >= capacity - used)
            return;
        used += (size_t)written;
    }
}

void opd2404_trace_windowserver_abort(int pid);
void
opd2404_trace_windowserver_abort(int pid)
{
    if (!init_fault_enabled || pid != proc_selfpid())
        return;
    const uint64_t base = __atomic_load_n(&windowserver_image_pid, __ATOMIC_ACQUIRE) == pid
        ? __atomic_load_n(&windowserver_image_base, __ATOMIC_RELAXED) : 0;
    char report[512];
    const int prefix = snprintf(report, sizeof(report), "OPD2404 WindowServer SIGABRT pid=%d ", pid);
    padAppendUserStack(report, sizeof(report), (size_t)prefix, base);
    printf("%s\n", report);
}

void opd2404_trace_windowserver_metal_error(user_addr_t payload, uint32_t length);
void
opd2404_trace_windowserver_metal_error(user_addr_t payload, uint32_t length)
{
    if (!init_fault_enabled || !payload || !length)
        return;

    char message[897];
    const size_t bytes = length < sizeof(message) ? length : sizeof(message) - 1;
    const int error = copyin(payload, message, bytes);
    if (error) {
        printf("OPD2404 WindowServer Metal library pid=%d payload_bytes=%u copy_error=%d\n",
            proc_selfpid(), length, error);
        return;
    }
    message[bytes] = '\0';
    for (size_t i = 0; i < bytes && message[i]; ++i) {
        if ((unsigned char)message[i] < 32 || (unsigned char)message[i] > 126)
            message[i] = ' ';
    }
    printf("OPD2404 WindowServer Metal library pid=%d payload_bytes=%u: %s\n",
        proc_selfpid(), length, message);
}

void opd2404_append_watchdog_fault(int pid, int signal, char *out, size_t capacity);
void
opd2404_append_watchdog_fault(int pid, int signal, char *out, size_t capacity)
{
    if (!init_fault_enabled || signal != SIGTRAP || pid != proc_selfpid())
        return;
    const size_t used = strnlen(out, capacity);
    if (used == capacity)
        return;

    arm_saved_state_t *state = find_user_regs(current_thread());
    if (!state || !is_saved_state64(state))
        return;
    const uint64_t pc = get_saved_state_pc(state);
    const uint64_t x0 = get_saved_state_reg(state, 0);
    uint32_t instruction = 0;
    const int instruction_error = copyin(pc, &instruction, sizeof(instruction));
    char message[161] = { 0 };
    size_t copied = 0;
    if (copyinstr(x0, message, sizeof(message), &copied))
        message[0] = '\0';
    for (size_t i = 0; message[i]; ++i) {
        if ((unsigned char)message[i] < 32 || (unsigned char)message[i] > 126)
            message[i] = '?';
    }
    const int written = snprintf(out + used, capacity - used,
        "\nwatchdogd SIGTRAP PC=%#llx ESR=%#llx insn=%#x insn_error=%d x0=%#llx message=%.160s\n",
        pc, get_saved_state_esr(state), instruction, instruction_error, x0, message);
    if (written < 0 || (size_t)written >= capacity - used)
        return;
    const uint64_t base = __atomic_load_n(&watchdog_image_pid, __ATOMIC_ACQUIRE) == pid
        ? __atomic_load_n(&watchdog_image_base, __ATOMIC_RELAXED) : 0;
    padAppendUserStack(out, capacity, used + (size_t)written, base);
}

void opd2404_format_init_fault(const char *prefix, int signal, int sender,
                             char *out, size_t capacity);
void
opd2404_format_init_fault(const char *prefix, int signal, int sender,
                         char *out, size_t capacity)
{
    int length = snprintf(out, capacity, "%s", prefix);
    if (!init_fault_enabled || length < 0 || (size_t)length >= capacity)
        return;

    if (signal == SIGABRT && proc_selfpid() == 1) {
        const uint64_t image_base = __atomic_load_n(&init_image_base, __ATOMIC_RELAXED);
        const int written = snprintf(out + length, capacity - (size_t)length,
            "\nPID 1 SIGABRT si_pid=%d ", sender);
        if (written >= 0 && (size_t)written < capacity - (size_t)length)
            padAppendUserStack(out, capacity, (size_t)length + (size_t)written, image_base);
        return;
    }

    if (__atomic_exchange_n(&init_fault_lock, 1, __ATOMIC_ACQUIRE))
        return;
    // The aborted thread can have run another exception handler before exit.
    __typeof__(init_fault) fault = init_fault;
    __atomic_store_n(&init_fault_lock, 0, __ATOMIC_RELEASE);
    if (!fault.valid)
        return;
    snprintf(out + length, capacity - (size_t)length,
        "\nPID 1 last EL0 exception=%d code=%#llx subcode=%#llx"
        "\nPC=%#llx LR=%#llx SP=%#llx ESR=%#llx FAR=%#llx cache_slide=%#llx TCR=%#llx"
        "\nx0=%#llx x1=%#llx x16=%#llx x17=%#llx",
        fault.exception, fault.code, fault.subcode, fault.pc, fault.lr, fault.sp,
        fault.esr, fault.far, fault.slide, fault.tcr, fault.x0, fault.x1, fault.x16, fault.x17);
}
#endif
