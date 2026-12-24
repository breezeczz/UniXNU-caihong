#!/usr/bin/env python3
"""Extract the bound CSOT panel's modes, DCS programs and DPU topology."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

DEVICE = Path(__file__).resolve().parents[1]
FDT = DEVICE / "out/root-diagnosis/stock-fdt.bin"
QDCM = DEVICE / "out/android-qdcm-nt36532.json"
MDP = "/soc/qcom,mdss_mdp@ae00000"
PANEL = MDP + "/qcom,mdss_dsi_panel_csot_nt36532_2120_3000_dual_dsc_144hz_vid"
TIMING = PANEL + "/qcom,mdss-dsi-display-timings/timing@0"


def field(node, name, kind='u'):
    raw = subprocess.check_output(['fdtget', '-t', kind, FDT, node, name], text=True).strip()
    if kind == 's':
        return raw
    return tuple(map(int, raw.split()))


def require(ok, what):
    if not ok:
        raise ValueError('Check the OPD2404 FDT for ' + what)


def commands(name):
    key = 'qcom,mdss-dsi-' + name + '-command'
    values = bytes(field(TIMING, key, 'bu'))
    state = field(TIMING, key + '-state', 's')
    require(state in ('dsi_lp_mode', 'dsi_hs_mode'), key)
    i = 0
    packets = []
    while i < len(values):
        t, last, vc, flags, wait, hi, lo = values[i:i + 7]
        i += 7
        n = hi * 256 + lo
        require(last in (0, 1) and not vc and flags in (0, 0x40) and
                (t == 0x39 or t == 0x15 and n == 2) and 0 < n <= 24 and i+n <= len(values), key)
        data = values[i:i+n]
        i += n
        packets.append((t, wait, data))
    require(i == len(values) and packets and len(packets) <= 255, key)
    return state == 'dsi_lp_mode', packets


def generate(out):
    require(field(PANEL, 'qcom,dsi-ctrl-num') == (0, 1), 'DSI controller order')
    require(field(PANEL, 'qcom,mdss-dsi-panel-type', 's') == 'dsi_video_mode', 'video mode')
    for key, value in [('display-topology', (4, 4, 2)), ('mdss-dsc-slice-width', (750,)),
                       ('mdss-dsc-slice-height', (20,)), ('mdss-dsc-bit-per-component', (8,)),
                       ('mdss-dsc-slice-per-pkt', (2,)), ('mdss-dsc-version', (0x12,)),
                       ('mdss-dsc-bit-per-pixel', (8,)), ('mdss-dsi-panel-width', (1500,)),
                       ('mdss-dsi-panel-height', (2120,))]:
        require(field(TIMING, 'qcom,' + key) == value, key)
    for key, expected in [('sspp-off', (0x5000, 0x7000, 0x9000, 0xb000, 0x25000, 0x27000,
                                        0x29000, 0x2b000, 0x2d000, 0x2f000)),
                          ('dspp-off', (0x55000, 0x57000, 0x59000, 0x5b000)),
                          ('sspp-csc-off', (0x1a00,)), ('wb-off', (0x65000, 0x66000)),
                          ('wb-id', (1, 2)), ('wb-size', (0x2c8,)),
                          ('dsc-off',(0x81000,0x81000,0x82000,0x82000,0x83000,0x83000)),
                          ('dsc-enc',(0x100,0x200)*3), ('dsc-ctl',(0xf00,0xf80)*3),
                          ('dsc-enc-size',(0x9c,)), ('dsc-ctl-size',(0x24,)),
                          ('pp-cwb', (0,0,0,0,0,0,1,1,1,1)),
                          ('pp-off', (0x6a000,0x6b000,0x6c000,0x6d000,0x6e000,0x6f000,
                                      0x67000,0x67400,0x7f000,0x7f400)),
                          ('merge-3d-off', (0x4f000,0x50000,0x51000,0x67700,0x7f700)),
                          ('qseed-scalar-version', (0x3003,))]:
        require(field(MDP, 'qcom,sde-' + key) == expected, key)
    require(field(MDP, 'reg')[:2] == (0x0ae00000, 0x84000), 'DPU MMIO')
    # SDE top-level plane addressing is shared by all four SSPPs. The
    # DT has a separate highest-bank-bit encoding for each DDR type.
    ddr, = field('/memory', 'ddr_device_type')
    banks = field(MDP, 'qcom,sde-highest-bank-bit')
    bank = dict(zip(banks[0::2], banks[1::2], strict=True)).get(ddr)
    swizzle, = field(MDP, 'qcom,sde-ubwc-swizzle')
    channels, = field(MDP, 'qcom,sde-macrotile-mode')
    static, = field(MDP, 'qcom,sde-ubwc-static')
    revision, = field(MDP, 'qcom,sde-ubwc-version')
    require((ddr, bank, swizzle, channels, static, revision) == (8, 3, 6, 1, 1, 0x40030001),
            'display/GPU UBWC bank and macrotile contract')
    ubwc = swizzle | (static << 3) | (bank << 4) | (channels << 12)
    for key, expected in [('gc', (0x17c0, 0x10008)), ('pcc', (0x1700, 0x40000)),
                          ('igc', (0x1260, 0x40000)), ('gamut', (0x1000, 0x40003))]:
        require(field(MDP + '/qcom,sde-dspp-blocks', 'qcom,sde-dspp-' + key) == expected, key)
    require(field(PANEL, 'qcom,platform-reset-gpio')[1:] == (133, 0), 'reset pin')
    require(field(PANEL, 'qcom,error-flag-gpio')[1:] == (86, 0) and
            field(PANEL, 'qcom,error-flag-gpio-slave')[1:] == (43, 0), 'ESD inputs')
    reset = field(PANEL, 'qcom,mdss-dsi-reset-sequence')
    require(reset == (1, 10, 0, 5, 1, 10), 'panel reset sequence')
    hz = field(PANEL, 'qcom,dsi-supported-dfps-list')
    require(sorted(hz) == [30, 48, 50, 60, 90, 120, 144], 'panel refresh set')
    porches = [field(PANEL, 'qcom,dsi-dfps-' + k + '-list')
               for k in ('hpw', 'hbp', 'hfp', 'vpw', 'vbp', 'vfp')]
    lines = ['// Generated from the bound panel FDT ' + hashlib.sha256(FDT.read_bytes()).hexdigest(),
             f'static constexpr unsigned padUbwcStatic = {ubwc:#x}u, padUbwcVersion = {revision:#x}u;',
             f'static constexpr unsigned padUbwcFetch = 0x87u | ({bank}u<<18);',
             'struct PadDcsPacket { uint8_t type, delayMs, size, data[24]; };',
             'struct PadDcsProgram { const PadDcsPacket *packets; unsigned count; bool lowPower; };',
             'struct PadPanelTiming { unsigned hz, hpw, hbp, hfp, vpw, vbp, vfp; PadDcsProgram select;',
             '    constexpr unsigned line() const { return 500u + hpw + hbp + hfp; }',
             '    constexpr unsigned lines() const { return 2120u + vpw + vbp + vfp; }',
             '    constexpr unsigned fetchStart() const { return (lines()-24u)*line()+1u; }',
             '};']
    def program(symbol, key):
        lp, pkts = commands(key)
        lines.append('static constexpr PadDcsPacket ' + symbol + 'Data[] = {')
        for typ, wait, data in pkts:
            lines.append('    {%d, %d, %d, {%s}},' % (typ, wait, len(data), ','.join(map(str, data))))
        lines.append('};')
        lines.append('static constexpr PadDcsProgram %s{%sData, %d, %s};' %
                     (symbol, symbol, len(pkts), 'true' if lp else 'false'))
        return symbol
    lines.append('static constexpr unsigned padResetSequence[] = {' + ','.join(map(str, reset)) + '};')
    rows = []
    for values in zip(hz, *porches, strict=True):
        # SM8650 delay-programmable-fetch. 40 lines at 60 Hz scaled to
        # the maximum DFPS fit entirely in the sync and back porch.
        require(values[4] + values[5] >= 40 * max(hz) // 60 and values[6] >= 25, 'prefetch window')
        rate, hpw, hbp, hfp, vpw, vbp, vfp = values
        ticks = (500+hpw+hbp+hfp)*(2120+vpw+vbp+vfp)*rate
        require(abs(ticks-738*2356*120) < ticks//1000, 'DSC transport clock')
        sym = program('padDcsHz%d' % rate, 'fps-switch-%d' % rate)
        rows.append('    {' + ', '.join(map(str, values)) + ', ' + sym + '},')
    lines += ['static constexpr PadPanelTiming padPanelModes[] = {', *rows, '};']
    for name in ('on', 'off', 'cabc-off', 'cabc-ui', 'cabc-still-image', 'cabc-video'):
        program('padDcs'+name.title().replace('-', ''), name)
    # Extract SM8650 VBIF, SSPP QoS LUTs, CDP, XIN IDs, bandwidth ceilings,
    # panel colorimetry/HDR luminance, and DSI PHY v5.2 electrical tuning.
    sspp_xin = field(MDP, 'qcom,sde-sspp-xin-id')
    wb_xin = field(MDP, 'qcom,sde-wb-xin-id')
    require(len(sspp_xin) == 10 and len(wb_xin) == 2, 'SSPP/WB XIN IDs')
    memtype = field(MDP, 'qcom,sde-vbif-memtype-0') + field(MDP, 'qcom,sde-vbif-memtype-1')
    require(len(memtype) == 16, 'VBIF memtype')
    ot_rd, = field(MDP, 'qcom,sde-vbif-default-ot-rd-limit')
    ot_wr, = field(MDP, 'qcom,sde-vbif-default-ot-wr-limit')
    qos_rt = field(MDP, 'qcom,sde-vbif-qos-rt-remap')
    qos_cwb = field(MDP, 'qcom,sde-vbif-qos-cwb-remap')
    qos_nrt = field(MDP, 'qcom,sde-vbif-qos-nrt-remap')
    qos_lut = field(MDP, 'qcom,sde-vbif-qos-lutdma-remap')
    require(all(len(x) == 16 for x in (qos_rt, qos_cwb, qos_nrt, qos_lut)), 'VBIF QoS remaps')
    danger_lut = field(MDP, 'qcom,sde-danger-lut')
    safe_lut = field(MDP, 'qcom,sde-safe-lut')
    creq_raw = field(MDP, 'qcom,sde-creq-lut')
    require(len(danger_lut) == 18 and len(safe_lut) == 18 and len(creq_raw) == 36, 'SSPP QoS LUTs')
    creq_lut = [(creq_raw[2*i] << 32) | creq_raw[2*i+1] for i in range(18)]
    cdp = field(MDP, 'qcom,sde-cdp-setting')
    require(len(cdp) == 4, 'CDP setting')
    min_core_ib, = field(MDP, 'qcom,sde-min-core-ib-kbps')
    max_bw_high, = field(MDP, 'qcom,sde-max-bw-high-kbps')
    max_bw_low, = field(MDP, 'qcom,sde-max-bw-low-kbps')
    dsi_clk, = field(TIMING, 'qcom,mdss-dsi-panel-clockrate')
    prim = field(PANEL, 'qcom,mdss-dsi-panel-hdr-color-primaries')
    peak_br, = field(PANEL, 'qcom,mdss-dsi-panel-peak-brightness')
    avg_br, = field(PANEL, 'qcom,mdss-dsi-panel-average-brightness')
    blk_br, = field(PANEL, 'qcom,mdss-dsi-panel-blackness-level')
    require(len(prim) == 8, 'panel HDR color primaries')
    PHY0 = '/soc/qcom,mdss_dsi_phy0@ae95500'
    phy_reg = field(PHY0, 'qcom,platform-regulator-settings', 'bu')
    phy_lane = field(PHY0, 'qcom,platform-lane-config')
    phy_str = field(PHY0, 'qcom,platform-strength-ctrl', 'bu')
    require(len(phy_reg) == 5 and len(phy_lane) == 5 and len(phy_str) == 10, 'DSI PHY tuning')
    def u8_arr(sym, vals):
        lines.append(f'static constexpr uint8_t {sym}[{len(vals)}] = {{{", ".join(str(v) for v in vals)}}};')
    def u32_arr(sym, vals):
        lines.append(f'static constexpr uint32_t {sym}[{len(vals)}] = {{{", ".join(hex(v)+"u" for v in vals)}}};')
    def u64_arr(sym, vals):
        lines.append(f'static constexpr uint64_t {sym}[{len(vals)}] = {{{", ".join(hex(v)+"ull" for v in vals)}}};')
    u8_arr('padSsppXinId', sspp_xin)
    u8_arr('padWbXinId', wb_xin)
    u8_arr('padVbifMemtype', memtype)
    u8_arr('padVbifQosRt', qos_rt)
    u8_arr('padVbifQosCwb', qos_cwb)
    u8_arr('padVbifQosNrt', qos_nrt)
    u8_arr('padVbifQosLut', qos_lut)
    u32_arr('padDangerLut', danger_lut)
    u32_arr('padSafeLut', safe_lut)
    u64_arr('padCreqLut', creq_lut)
    u8_arr('padCdpSetting', cdp)
    lines.append(f'static constexpr uint32_t padVbifOtRd = {ot_rd}u, padVbifOtWr = {ot_wr}u;')
    lines.append(f'static constexpr uint32_t padMinCoreIbKbps = {min_core_ib}u, padMaxBwLowKbps = {max_bw_low}u, padMaxBwHighKbps = {max_bw_high}u;')
    lines.append(f'static constexpr uint32_t padDsiBitClockHz = {dsi_clk}u;')
    u32_arr('padPanelPrimaries', prim)
    lines.append(f'static constexpr uint32_t padPanelPeakNits10k = {peak_br}u, padPanelAvgNits10k = {avg_br}u, padPanelBlackNits10k = {blk_br}u;')
    u8_arr('padDsiPhyRegSettings', phy_reg)
    u32_arr('padDsiPhyLaneConfig', phy_lane)
    u8_arr('padDsiPhyStrengthCtrl', phy_str)

    # Extract factory CSOT NT36532 QDCM calibration (StandardP3 & D65-HDR IGC,
    # 17^3 3D Gamut LUTs, and LUMA 4x4 Bayer dither matrix) from stock Android.
    if QDCM.is_file():
        def decode_qdcm(hex_str):
            raw = bytearray(bytes.fromhex(hex_str))
            if raw[:2] == b'"{':
                for i in range(0, len(raw) - 1, 2):
                    raw[i], raw[i + 1] = raw[i + 1], raw[i]
            elif raw[:2] != b'{"':
                for i in range(1, len(raw) - 1, 2):
                    raw[i], raw[i + 1] = raw[i + 1], raw[i]
            return json.loads(raw.decode('latin1'))

        qdcm_root = json.loads(QDCM.read_text())['Dual_dsi_csot_nt36532_video_mode_panel_with_DSC']
        std_mode = qdcm_root['23926_StandardP3']
        hdr_mode = qdcm_root['23926-D65-HDR']
        dit = decode_qdcm(hdr_mode['PostBlendDither'])
        require(len(dit['matrix']) == 16, 'QDCM dither matrix')
        u8_arr('padQdcmDitherMatrix', [int(v) & 0xf for v in dit['matrix']])

        lines.append('#ifdef __APPLE__')
        lines.append('#define PAD_QDCM_RODATA __attribute__((section("__DATA_CONST,__const")))')
        lines.append('#else')
        lines.append('#define PAD_QDCM_RODATA')
        lines.append('#endif')

        def emit_igc(prefix, mode_obj):
            igc = decode_qdcm(mode_obj['PostBlendIGC'])
            for ch in ('R', 'G', 'B'):
                arr = [int(v) & 0xfff for v in igc['lut' + ch]]
                require(len(arr) == 257, f'QDCM {prefix} IGC {ch}')
                lines.append(f'static const uint16_t {prefix}Igc{ch}[257] PAD_QDCM_RODATA = {{{",".join(map(str, arr))}}};')

        def emit_gamut(sym, mode_obj):
            gam = decode_qdcm(mode_obj['PostBlendGamut'])
            fine = gam['mapFine']
            require(len(fine) == 4913, f'QDCM {sym} gamut')
            lines.append(f'static const uint16_t {sym}[4913][3] PAD_QDCM_RODATA = {{')
            chunk = []
            for entry in fine:
                r, g, b = (int(x) & 0xfff for x in entry.split(','))
                chunk.append(f'{{{r},{g},{b}}}')
                if len(chunk) == 17:
                    lines.append('    ' + ','.join(chunk) + ',')
                    chunk = []
            if chunk:
                lines.append('    ' + ','.join(chunk) + ',')
            lines.append('};')

        emit_igc('padQdcmStd', std_mode)
        emit_igc('padQdcmHdr', hdr_mode)
        emit_gamut('padQdcmStdGamut', std_mode)
        emit_gamut('padQdcmHdrGamut', hdr_mode)
        lines.append('static constexpr bool padQdcmAvailable = true;')
    else:
        lines.append('static constexpr bool padQdcmAvailable = false;')
    out.write_text('\n'.join(lines)+'\n')


if __name__ == '__main__':
    generate(Path(sys.argv[1]))
