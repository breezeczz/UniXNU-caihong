#!/usr/bin/env python3
"""Build sheng's locked portable wireless module with caihong's Linux compiler."""
import os
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
sheng = root / "sources/UniXNU-sheng"
module = sheng / "drivers/Ath12kWifi"
recipe = sheng / "scripts/build-ath12k-wifi.py"
output = root / "out/wifi-wcn7850/objects"
prefix = root / ".cache/pad-toolchain"
llvm = Path("/usr/lib/llvm-21/bin")
compiler = prefix / "CommandLineTools/usr/bin/clang"
if not (compiler.is_file() and all((llvm / name).is_file() for name in ("llvm-nm", "llvm-objcopy"))):
    raise SystemExit("Prepare caihong's Linux arm64e compiler and LLVM object tools")
def rev(repo, spec):
    return subprocess.check_output(["git", "-C", repo, "rev-parse", spec], text=True).strip()
if rev(module, "HEAD") != rev(sheng, "HEAD:drivers/Ath12kWifi"):
    raise SystemExit("Ath12kWifi does not match the sheng revision")
runtime_path = Path("shim/src/lx_rt.c")
runtime_source = (module / runtime_path).read_text()
poll_limit = "return g_irq_polling && maximum > 1 ? 1 : maximum;"
if runtime_source.count(poll_limit) != 1:
    raise SystemExit("Review the Ath12kWifi polling deadline for OPD2404")
# PadWifiRuntime bounds each wait by association state and recent traffic.
# The shim has already shortened maximum for pending IRQs, work and both timer lists.
board_runtime = output / "opd2404" / runtime_path.name
board_runtime.parent.mkdir(parents=True, exist_ok=True)
board_runtime.write_text(runtime_source.replace(poll_limit, "return maximum;"))

# OPD2404 / WCN7850 single_pdev_only 5 GHz discovery fixes:
# 1. reg.c (ath12k_regd_update): ar->pdev->cap.band[] is indexed by NL80211_BAND_*
#    (0=2GHz, 1=5GHz), not WMI_HOST_WLAN_*_CAP (1, 2). Indexing with WMI_HOST_WLAN_5GHZ_CAP (2)
#    read uninitialized phy_id=0 (2 GHz reg_cap with low/high_5ghz_chan=0), leaving
#    ar->freq_range at 2.4 GHz only so ath12k_reg_update_chan_list omitted all 5 GHz channels.
#    Also allow 5 GHz range update even when supports_6ghz is true.
# 2. mac.c (ath12k_mac_setup_channels_rates): switch reg_cap to the 5 GHz phy_id before
#    testing reg_cap->high_5ghz_chan / low_5ghz_chan, instead of after those checks.
reg_path = Path("out/ath12k-src/reg.c")
reg_source = (module / reg_path).read_text()
old_reg_block = """\tif (supported_bands & WMI_HOST_WLAN_2GHZ_CAP) {
\t\tif (ab->hw_params->single_pdev_only) {
\t\t\tphy_id = ar->pdev->cap.band[WMI_HOST_WLAN_2GHZ_CAP].phy_id;
\t\t\treg_cap = &ab->hal_reg_cap[phy_id];
\t\t}

\t\tfreq_low = max(reg_cap->low_2ghz_chan, ab->reg_freq_2ghz.start_freq);
\t\tfreq_high = min(reg_cap->high_2ghz_chan, ab->reg_freq_2ghz.end_freq);

\t\tath12k_mac_update_freq_range(ar, freq_low, freq_high);
\t}

\tif (supported_bands & WMI_HOST_WLAN_5GHZ_CAP && !ar->supports_6ghz) {
\t\tif (ab->hw_params->single_pdev_only) {
\t\t\tphy_id = ar->pdev->cap.band[WMI_HOST_WLAN_5GHZ_CAP].phy_id;
\t\t\treg_cap = &ab->hal_reg_cap[phy_id];
\t\t}

\t\tfreq_low = max(reg_cap->low_5ghz_chan, ab->reg_freq_5ghz.start_freq);
\t\tfreq_high = min(reg_cap->high_5ghz_chan, ab->reg_freq_5ghz.end_freq);

\t\tath12k_mac_update_freq_range(ar, freq_low, freq_high);
\t}

\tif (supported_bands & WMI_HOST_WLAN_5GHZ_CAP && ar->supports_6ghz) {
\t\tfreq_low = max(reg_cap->low_5ghz_chan, ab->reg_freq_6ghz.start_freq);
\t\tfreq_high = min(reg_cap->high_5ghz_chan, ab->reg_freq_6ghz.end_freq);

\t\tath12k_mac_update_freq_range(ar, freq_low, freq_high);
\t}"""
new_reg_block = """\tif (supported_bands & WMI_HOST_WLAN_2GHZ_CAP) {
\t\tif (ab->hw_params->single_pdev_only) {
\t\t\tphy_id = ar->pdev->cap.band[NL80211_BAND_2GHZ].phy_id;
\t\t\treg_cap = &ab->hal_reg_cap[phy_id];
\t\t}

\t\tfreq_low = max(reg_cap->low_2ghz_chan, ab->reg_freq_2ghz.start_freq);
\t\tfreq_high = min(reg_cap->high_2ghz_chan, ab->reg_freq_2ghz.end_freq);

\t\tath12k_mac_update_freq_range(ar, freq_low, freq_high);
\t}

\tif (supported_bands & WMI_HOST_WLAN_5GHZ_CAP) {
\t\tif (ab->hw_params->single_pdev_only) {
\t\t\tphy_id = ar->pdev->cap.band[NL80211_BAND_5GHZ].phy_id;
\t\t\treg_cap = &ab->hal_reg_cap[phy_id];
\t\t}

\t\tif (reg_cap->low_5ghz_chan < ATH12K_MIN_6GHZ_FREQ) {
\t\t\tfreq_low = max(reg_cap->low_5ghz_chan, ab->reg_freq_5ghz.start_freq);
\t\t\tfreq_high = min(reg_cap->high_5ghz_chan, ab->reg_freq_5ghz.end_freq);
\t\t\tif (freq_low <= freq_high)
\t\t\t\tath12k_mac_update_freq_range(ar, freq_low, freq_high);
\t\t}

\t\tif (ar->supports_6ghz) {
\t\t\tfreq_low = max(reg_cap->low_5ghz_chan, ab->reg_freq_6ghz.start_freq);
\t\t\tfreq_high = min(reg_cap->high_5ghz_chan, ab->reg_freq_6ghz.end_freq);
\t\t\tif (freq_low <= freq_high)
\t\t\t\tath12k_mac_update_freq_range(ar, freq_low, freq_high);
\t\t}
\t}"""
if reg_source.count(old_reg_block) != 1:
    raise SystemExit("Review ath12k reg.c 5 GHz freq_range block")
board_reg = output / "opd2404" / reg_path.name
board_reg.write_text(reg_source.replace(old_reg_block, new_reg_block))

mac_path = Path("out/ath12k-src/mac.c")
mac_source = (module / mac_path).read_text()
old_mac_5g_head = """\tif (supported_bands & WMI_HOST_WLAN_5GHZ_CAP) {
\t\tif (reg_cap->high_5ghz_chan >= ATH12K_MIN_6GHZ_FREQ) {"""
new_mac_5g_head = """\tif (supported_bands & WMI_HOST_WLAN_5GHZ_CAP) {
\t\tif (ab->hw_params->single_pdev_only) {
\t\t\tphy_id = ath12k_get_phy_id(ar, WMI_HOST_WLAN_5GHZ_CAP);
\t\t\treg_cap = &ab->hal_reg_cap[phy_id];
\t\t}

\t\tif (reg_cap->high_5ghz_chan >= ATH12K_MIN_6GHZ_FREQ) {"""
old_mac_5g_dup = """\t\t\tif (ab->hw_params->single_pdev_only) {
\t\t\t\tphy_id = ath12k_get_phy_id(ar, WMI_HOST_WLAN_5GHZ_CAP);
\t\t\t\treg_cap = &ab->hal_reg_cap[phy_id];
\t\t\t}
"""
if mac_source.count(old_mac_5g_head) != 1 or mac_source.count(old_mac_5g_dup) != 1:
    raise SystemExit("Review ath12k mac.c 5 GHz reg_cap selection")
board_mac = output / "opd2404" / mac_path.name
board_mac.write_text(
    mac_source.replace(old_mac_5g_head, new_mac_5g_head, 1).replace(old_mac_5g_dup, "", 1)
)

# OPD2404 / WCN7850 peer_id == 0 datapath fix:
# WCN7850 firmware legitimately assigns peer_id 0 via HTT_T2H_MSG_TYPE_PEER_MAP2
# (especially on reconnects after peer delete/recreate). ath12k_dp_link_peer_assign()
# installs peer_id 0 at dp_hw->dp_peers[0], but ath12k_dp_peer_find_by_peerid()
# rejected !peer_id, causing RX decryption/802.3 delivery (DHCP/ARP/data), TX rate
# updates, and TX completion lookups to fail ("dp_tx: failed to find the peer with
# peer_id 0") while unencrypted EAPOL still passed on slow path -> Wi-Fi "!" wedge.
dp_peer_path = Path("out/ath12k-src/dp_peer.c")
dp_peer_source = (module / dp_peer_path).read_text()
old_dp_peer_find = """\tif (!peer_id || peer_id >= ATH12K_DP_PEER_ID_INVALID)
\t\treturn NULL;

\tindex = ath12k_dp_peer_get_peerid_index(dp, peer_id);

\treturn rcu_dereference(dp_pdev->dp_hw->dp_peers[index]);"""
new_dp_peer_find = """\tif (peer_id >= ATH12K_DP_PEER_ID_INVALID)
\t\treturn NULL;

\tindex = ath12k_dp_peer_get_peerid_index(dp, peer_id);
\tif (index >= MAX_DP_PEER_LIST_SIZE)
\t\treturn NULL;

\treturn rcu_dereference(dp_pdev->dp_hw->dp_peers[index]);"""
if dp_peer_source.count(old_dp_peer_find) != 1:
    raise SystemExit("Review ath12k dp_peer.c peer_id == 0 lookup check")
board_dp_peer = output / "opd2404" / dp_peer_path.name
board_dp_peer.write_text(dp_peer_source.replace(old_dp_peer_find, new_dp_peer_find, 1))

dp_rx_path = Path("out/ath12k-src/dp_rx.c")
dp_rx_source = (module / dp_rx_path).read_text()
old_dp_rx_find = """\tif (rxcb->peer_id)
\t\tpeer = ath12k_dp_link_peer_find_by_peerid(dp_pdev, rxcb->peer_id);"""
new_dp_rx_find = """\tif (rxcb->peer_id < ATH12K_DP_PEER_ID_INVALID)
\t\tpeer = ath12k_dp_link_peer_find_by_peerid(dp_pdev, rxcb->peer_id);"""
if dp_rx_source.count(old_dp_rx_find) != 1:
    raise SystemExit("Review ath12k dp_rx.c peer_id == 0 lookup check")
# OPD2404 / WCN7850: restore upstream Linux RXDMA ring sizes (4096/2048) instead of
# the shrunk 512/128 values, which overflow under 160 MHz 2x2 high-throughput bursts
# and trigger WCN7850 firmware RDDM (cmnos_thread_patch.c:1240).
old_refill_ring = """	ret = ath12k_dp_srng_setup(ab,
				   &dp->rx_refill_buf_ring.refill_buf_ring,
				   HAL_RXDMA_BUF, 0, 0,
				   DP_RXDMA_BUF_RING_SIZE);"""
new_refill_ring = """	ret = ath12k_dp_srng_setup(ab,
				   &dp->rx_refill_buf_ring.refill_buf_ring,
				   HAL_RXDMA_BUF, 0, 0,
				   4096);"""
old_mac_ring = """			ret = ath12k_dp_srng_setup(ab,
						   &dp->rx_mac_buf_ring[i],
						   HAL_RXDMA_BUF, 1,
						   i, DP_RX_MAC_BUF_RING_SIZE);"""
new_mac_ring = """			ret = ath12k_dp_srng_setup(ab,
						   &dp->rx_mac_buf_ring[i],
						   HAL_RXDMA_BUF, 1,
						   i, 2048);"""
if dp_rx_source.count(old_refill_ring) != 1 or dp_rx_source.count(old_mac_ring) != 1:
    raise SystemExit("Review ath12k dp_rx.c RXDMA ring setup sizes")
board_dp_rx = output / "opd2404" / dp_rx_path.name
board_dp_rx.write_text(
    dp_rx_source.replace(old_dp_rx_find, new_dp_rx_find, 1)
                .replace(old_refill_ring, new_refill_ring, 1)
                .replace(old_mac_ring, new_mac_ring, 1)
)

# OPD2404 / WCN7850 5 GHz band preference on SSID-only join (nw_mainline.c):
# Dual-band routers have 6-10 dB higher RSSI on 2.4 GHz than 5 GHz, causing raw RSSI
# selection to pin ui.frequency to 2.4 GHz 20 MHz. Apply a +20 dB preference for
# strong 5 GHz BSSes (>= -78 dBm) so mac80211/ath12k negotiates 5 GHz 11ac/11ax 80/160 MHz.
mainline_path = Path("src/nw_mainline.c")
mainline_source = (module / mainline_path).read_text()
old_join_pick = """  int best_signal = -200;
  for (unsigned i = 0; i < bss_count; i++) {
    const struct nw_bss_info *bss = &bsses[i];
    if (bss->ssid_len != length || memcmp(bss->ssid, ssid, length) ||
        (address && !ether_addr_equal(address, bss->bssid)) || bss->signal_dbm <= best_signal) continue;
    best_signal = bss->signal_dbm; ui.frequency = bss->freq_mhz;
  }"""
new_join_pick = """  int best_score = -400;
  for (unsigned i = 0; i < bss_count; i++) {
    const struct nw_bss_info *bss = &bsses[i];
    if (bss->ssid_len != length || memcmp(bss->ssid, ssid, length) ||
        (address && !ether_addr_equal(address, bss->bssid))) continue;
    int score = bss->signal_dbm;
    if (!address && bss->freq_mhz >= 4900 && bss->signal_dbm >= -78) score += 20;
    if (score <= best_score) continue;
    best_score = score; ui.frequency = bss->freq_mhz;
  }"""
if mainline_source.count(old_join_pick) != 1:
    raise SystemExit("Review nw_mainline.c 5 GHz join preference block")
board_mainline = output / "opd2404" / mainline_path.name
board_mainline.write_text(mainline_source.replace(old_join_pick, new_join_pick, 1))

# OPD2404 / WCN7850 live PHY mode, channel width, wiphy channels & country code (nw_wifi.c):
wifi_c_path = Path("src/nw_wifi.c")
wifi_c_source = (module / wifi_c_path).read_text()
old_link_state_tail = """  struct nw_wifi_status updated; nw_wifi_status_get(&updated);
  snprintf(text, size, "freq %u rssi %d tx %u.%u Mbps flags %x mcs %u nss %u bw-code %u gi %u",
           state.freq_mhz, updated.signal_dbm, rate / 10, rate % 10, info.txrate.flags, info.txrate.mcs,
           info.txrate.nss, info.txrate.bw, info.txrate.he_gi);
}"""
new_link_state_tail = """  __atomic_store_n(&opd2404_phy_flags, (u32)info.txrate.flags, __ATOMIC_RELAXED);
  __atomic_store_n(&opd2404_phy_bw, (u32)info.txrate.bw, __ATOMIC_RELAXED);
  __atomic_store_n(&opd2404_phy_nss, (u32)info.txrate.nss, __ATOMIC_RELAXED);
  __atomic_store_n(&opd2404_phy_mcs, (u32)info.txrate.mcs, __ATOMIC_RELAXED);
  struct nw_wifi_status updated; nw_wifi_status_get(&updated);
  snprintf(text, size, "freq %u rssi %d tx %u.%u Mbps flags %x mcs %u nss %u bw-code %u gi %u",
           state.freq_mhz, updated.signal_dbm, rate / 10, rate % 10, info.txrate.flags, info.txrate.mcs,
           info.txrate.nss, info.txrate.bw, info.txrate.he_gi);
}
void opd2404_wifi_phy_info(uint32_t *flags, uint32_t *bw, uint32_t *nss, uint32_t *mcs) {
  if (flags) *flags = __atomic_load_n(&opd2404_phy_flags, __ATOMIC_RELAXED);
  if (bw)    *bw    = __atomic_load_n(&opd2404_phy_bw, __ATOMIC_RELAXED);
  if (nss)   *nss   = __atomic_load_n(&opd2404_phy_nss, __ATOMIC_RELAXED);
  if (mcs)   *mcs   = __atomic_load_n(&opd2404_phy_mcs, __ATOMIC_RELAXED);
}
unsigned opd2404_wifi_supported_freqs(uint16_t *out_mhz, unsigned max_count) {
  if (!out_mhz || !max_count || !g_hw || !g_hw->wiphy) return 0;
  unsigned n = 0;
  static const enum nl80211_band bands[] = { NL80211_BAND_2GHZ, NL80211_BAND_5GHZ };
  for (unsigned bi = 0; bi < 2 && n < max_count; bi++) {
    struct ieee80211_supported_band *sb = g_hw->wiphy->bands[bands[bi]];
    if (!sb) continue;
    for (int i = 0; i < sb->n_channels && n < max_count; i++) {
      const struct ieee80211_channel *ch = &sb->channels[i];
      if (ch->flags & IEEE80211_CHAN_DISABLED) continue;
      if (ch->center_freq < 2412 || ch->center_freq > 5885) continue;
      out_mhz[n++] = (uint16_t)ch->center_freq;
    }
  }
  return n;
}
int opd2404_wifi_set_country(const char cc[2]) {
  if (!g_hw || !g_hw->wiphy || !cc) return -ENODEV;
  if (cc[0] < 'A' || cc[0] > 'Z' || cc[1] < 'A' || cc[1] > 'Z') return -EINVAL;
  char alpha2[3] = { cc[0], cc[1], 0 };
  return regulatory_hint(g_hw->wiphy, alpha2);
}"""
old_link_state_head = "void nw_wifi_link_state(char *text, int size) {"
new_link_state_head = "static u32 opd2404_phy_flags, opd2404_phy_bw, opd2404_phy_nss, opd2404_phy_mcs;\nvoid nw_wifi_link_state(char *text, int size) {"
if wifi_c_source.count(old_link_state_head) != 1 or wifi_c_source.count(old_link_state_tail) != 1:
    raise SystemExit("Review nw_wifi.c link_state block")
board_wifi_c = output / "opd2404" / wifi_c_path.name
old_pool_cfg = "  nw_wifi_buffer_pool_configure(1024 * 1024);"
new_pool_cfg = "  nw_wifi_buffer_pool_configure(16 * 1024 * 1024);"
old_wmi_rddm = '  lx_log(3, "stuck: asking for the RAM dump: %d", mhi_force_rddm_mode(ath12k_pci_priv(ab)->mhi_ctrl));'
new_wmi_rddm = '  lx_log(3, "stuck: wmi timeout observed (skipping forced RDDM)");'
if wifi_c_source.count(old_pool_cfg) != 1 or wifi_c_source.count(old_wmi_rddm) != 1:
    raise SystemExit("Review nw_wifi.c buffer pool or wmi_stuck block")
board_wifi_c.write_text(
    wifi_c_source.replace(old_link_state_head, new_link_state_head, 1)
                 .replace(old_link_state_tail, new_link_state_tail, 1)
                 .replace(old_pool_cfg, new_pool_cfg, 1)
                 .replace(old_wmi_rddm, new_wmi_rddm, 1)
)
source = recipe.read_text()
replacements = {
    "subprocess.run(['xcrun', '-f', 'clang'], check=True, capture_output=True, text=True).stdout.strip()": repr(str(compiler)),
    "Path(subprocess.run(['brew', '--prefix', 'llvm'], check=True, capture_output=True, text=True).stdout.strip()) / 'bin'": repr(llvm.as_posix()),
}
for original, new in replacements.items():
    if source.count(original) != 1:
        raise SystemExit("Review sheng's wireless build tool selection")
    source = source.replace(original, "Path(" + new + ")" if original.startswith("Path(") else new)
job = "    jobs.append((src, obj, extra))"
if source.count(job) != 1:
    raise SystemExit("Review the Ath12kWifi source selection")
overrides = (
    f"    if src == module / {runtime_path.as_posix()!r}:\n"
    f"        src = Path({str(board_runtime)!r})\n"
    f"    elif src == module / {reg_path.as_posix()!r}:\n"
    f"        src = Path({str(board_reg)!r})\n"
    f"    elif src == module / {mac_path.as_posix()!r}:\n"
    f"        src = Path({str(board_mac)!r})\n"
    f"    elif src == module / {dp_peer_path.as_posix()!r}:\n"
    f"        src = Path({str(board_dp_peer)!r})\n"
    f"    elif src == module / {dp_rx_path.as_posix()!r}:\n"
    f"        src = Path({str(board_dp_rx)!r})\n"
    f"    elif src == module / {mainline_path.as_posix()!r}:\n"
    f"        src = Path({str(board_mainline)!r})\n"
    f"    elif src == module / {wifi_c_path.as_posix()!r}:\n"
    f"        src = Path({str(board_wifi_c)!r})\n"
)
source = source.replace(job, overrides + job)
source = source.replace(
    "keep.add('_nw_wifi_set_platform')",
    "keep.update({'_nw_wifi_set_platform', '_opd2404_wifi_phy_info', '_opd2404_wifi_supported_freqs', '_opd2404_wifi_set_country'})",
)
os.environ.update(UNIXNU_XNU_ARCH="arm64e", UNIXNU_IOS_VERSION="27.0", UNIXNU_TOOLCHAIN=str(prefix))
sys.path.insert(0, str(root / "sources/UniXNU/scripts"))
sys.argv = [str(recipe), str(module), str(output)]
exec(compile(source, str(recipe), "exec"), {"__name__": "__main__", "__file__": str(recipe)})
