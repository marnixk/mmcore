"""#831: the Linux net backend parses iw/wpa_cli/ip output via a fake runner.

net_linux.c is compiled directly (the Makefile only links it on Linux) and run
with MMB_NET_CMD_DIR pointing at fake tools, so this works on any host.
"""

import os
import subprocess

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INCLUDES = [
    "-DMMB_PLATFORM_POSIX",
    "-I",
    os.path.join(REPO, "native"),
    "-I",
    os.path.join(REPO, "mmbasic", "include"),
    "-I",
    os.path.join(REPO, "mmbasic", "src"),
    "-I",
    os.path.join(REPO, "mmbasic", "third_party"),
    "-I",
    os.path.join(REPO, "console"),
]

IP_FAKE = """\
iface="$5"
case "$iface" in
  wlan0)
    echo "2: wlan0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 192.0.2.55/24 brd 192.0.2.255 scope global wlan0"
    ;;
  eth0)
    echo "2: eth0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 198.51.100.7/24 brd 198.51.100.255 scope global eth0"
    ;;
  *) exit 1 ;;
esac
"""

IP_BOOT = """\
iface="$5"
case "$iface" in
  wlan0)
    [ -f "$MMB_NET_WLAN_READY" ] || exit 1
    echo "2: wlan0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 192.0.2.55/24 brd 192.0.2.255 scope global wlan0"
    ;;
  *) exit 1 ;;
esac
"""

# #1187: an IPv4 lease exists only while the marker does, so mmb_net_available
# can be driven up and down by the host test.
IP_AVAIL = """\
iface="$5"
[ -f "$MMB_NET_AVAIL_READY" ] || exit 1
case "$iface" in
  wlan0)
    echo "2: wlan0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 192.0.2.55/24 brd 192.0.2.255 scope global wlan0"
    ;;
  eth0)
    echo "2: eth0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 198.51.100.7/24 brd 198.51.100.255 scope global eth0"
    ;;
  *) exit 1 ;;
esac
"""

# No interface has a lease: iface_ipv4() must report "not connected".
IP_NONE = "exit 1\n"

# Minimal lease answers for the interface-selection scenarios (#1195).
IP_VIRTUAL = """\
iface="$5"
case "$iface" in
  docker0)
    echo "3: docker0: <NO-CARRIER,BROADCAST,MULTICAST,UP> mtu 1500"
    echo "    inet 172.17.0.1/16 brd 172.17.255.255 scope global docker0"
    ;;
  *) exit 1 ;;
esac
"""

IP_ETH1 = """\
iface="$5"
case "$iface" in
  eth1)
    echo "3: eth1: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 203.0.113.9/24 brd 203.0.113.255 scope global eth1"
    ;;
  *) exit 1 ;;
esac
"""

IP_ETH_SWITCH = """\
iface="$5"
case "$iface" in
  eth0)
    [ -f "$MMB_NET_ETH0_READY" ] || exit 1
    echo "2: eth0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 192.0.2.10/24 brd 192.0.2.255 scope global eth0"
    ;;
  eth1)
    [ -f "$MMB_NET_ETH1_READY" ] || exit 1
    echo "3: eth1: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500"
    echo "    inet 203.0.113.9/24 brd 203.0.113.255 scope global eth1"
    ;;
  *) exit 1 ;;
esac
"""

IW_OK = """\
cat <<'EOF'
BSS aa:bb:cc:dd:ee:01(on wlan0)
\tSSID: NetOne
BSS aa:bb:cc:dd:ee:02(on wlan0)
\tSSID: Net Two
BSS aa:bb:cc:dd:ee:01(on wlan0)
\tSSID: NetOne
EOF
"""

IW_FAIL = "exit 1\n"

WPA_OK = """\
cat <<'EOF'
bssid / frequency / signal level / flags / ssid
aa:bb:cc:dd:ee:01\t2437\t-40\t[WPA2-PSK-CCMP][ESS]\tWpaOne
aa:bb:cc:dd:ee:02\t2437\t-50\t[WPA2-PSK-CCMP][ESS]\tWpa Two
EOF
"""


def _write_exe(path, body):
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("#!/bin/sh\n" + body)
    os.chmod(path, 0o755)


def _build(tmp_path):
    exe = os.path.join(str(tmp_path), "net_linux_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            *INCLUDES,
            "-o",
            exe,
            os.path.join(REPO, "tests", "net_linux_host.c"),
            os.path.join(REPO, "native", "net_linux.c"),
        ],
        check=True,
        cwd=REPO,
    )
    return exe


def _fake_dir(tmp_path, name, iw_body):
    d = os.path.join(str(tmp_path), name)
    os.makedirs(d, exist_ok=True)
    _write_exe(os.path.join(d, "iw"), iw_body)
    _write_exe(os.path.join(d, "wpa_cli"), WPA_OK)
    _write_exe(os.path.join(d, "ip"), IP_FAKE)
    _write_exe(os.path.join(d, "rc-service"), "exit 0\n")
    _write_exe(os.path.join(d, "udhcpc"), "exit 0\n")
    return d


def _env(cmd_dir, wpa_conf=None):
    env = dict(os.environ)
    env["MMB_NET_CMD_DIR"] = cmd_dir
    env["MMB_NET_WLAN_IFACE"] = "wlan0"
    env["MMB_NET_ETH_IFACE"] = "eth0"
    if wpa_conf:
        env["MMB_WPA_CONF"] = wpa_conf
    return env


def test_net_linux_iw_scan_status(tmp_path):
    exe = _build(tmp_path)
    cmd_dir = _fake_dir(tmp_path, "fake", IW_OK)
    out = subprocess.run(
        [exe], check=True, capture_output=True, text=True, env=_env(cmd_dir)
    )
    assert "all checks passed" in out.stdout


def test_net_linux_wpa_cli_fallback(tmp_path):
    exe = _build(tmp_path)
    cmd_dir = _fake_dir(tmp_path, "fake_fallback", IW_FAIL)
    out = subprocess.run(
        [exe, "wpa"],
        check=True,
        capture_output=True,
        text=True,
        env=_env(cmd_dir),
    )
    assert "all checks passed" in out.stdout


def test_net_linux_stuck_helper_is_killed(tmp_path):
    exe = _build(tmp_path)
    cmd_dir = os.path.join(str(tmp_path), "fake_stuck")
    os.makedirs(cmd_dir, exist_ok=True)
    _write_exe(os.path.join(cmd_dir, "ip"), IP_FAKE)
    _write_exe(
        os.path.join(cmd_dir, "wpa_cli"),
        "case \" $* \" in *reconfigure*) sleep 60 ;; esac\n" + WPA_OK,
    )
    _write_exe(os.path.join(cmd_dir, "rc-service"), "sleep 60\n")
    _write_exe(os.path.join(cmd_dir, "wpa_supplicant"), "sleep 60\n")
    wpa_conf = os.path.join(str(tmp_path), "wpa_supplicant.conf")
    env = _env(cmd_dir, wpa_conf)
    env["MMB_NET_CMD_TIMEOUT_MS"] = "200"
    out = subprocess.run(
        [exe, "stuck"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_connect_writes_config_and_restarts(tmp_path):
    exe = _build(tmp_path)
    cmd_dir = _fake_dir(tmp_path, "fake_connect", IW_OK)
    wpa_conf = os.path.join(str(tmp_path), "wpa_supplicant.conf")
    out = subprocess.run(
        [exe, "connect"],
        check=True,
        capture_output=True,
        text=True,
        env=_env(cmd_dir, wpa_conf),
    )
    assert "all checks passed" in out.stdout


def _boot_dir(tmp_path, name):
    d = os.path.join(str(tmp_path), name)
    os.makedirs(d, exist_ok=True)
    _write_exe(os.path.join(d, "iw"), IW_OK)
    _write_exe(os.path.join(d, "wpa_cli"), WPA_OK)
    _write_exe(os.path.join(d, "ip"), IP_BOOT)
    _write_exe(os.path.join(d, "rc-service"), "exit 0\n")
    _write_exe(os.path.join(d, "udhcpc"), "exit 0\n")
    return d


def test_net_linux_saved_wifi_retries_until_ready(tmp_path):
    """#1057: a saved SSID must associate on boot, not only via OPTION WIFI."""
    exe = _build(tmp_path)
    cmd_dir = _boot_dir(tmp_path, "fake_boot")
    wpa_conf = os.path.join(str(tmp_path), "wpa_supplicant.conf")
    env = _env(cmd_dir, wpa_conf)
    env["MMB_NET_WLAN_READY"] = os.path.join(str(tmp_path), "wlan-ready")
    env["MMB_NET_WLAN_INTERVAL_MS"] = "50"
    out = subprocess.run(
        [exe, "boot"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_wifi_pending_budget_expires(tmp_path):
    """A radio that never comes up must stop being retried (bounded)."""
    exe = _build(tmp_path)
    cmd_dir = _boot_dir(tmp_path, "fake_boot_timeout")
    wpa_conf = os.path.join(str(tmp_path), "wpa_supplicant.conf")
    env = _env(cmd_dir, wpa_conf)
    env["MMB_NET_WLAN_READY"] = os.path.join(str(tmp_path), "never")
    env["MMB_NET_WLAN_INTERVAL_MS"] = "50"
    env["MMB_NET_WLAN_BUDGET_MS"] = "2000"
    out = subprocess.run(
        [exe, "boot_timeout"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def _avail_dir(tmp_path, name):
    d = os.path.join(str(tmp_path), name)
    os.makedirs(d, exist_ok=True)
    _write_exe(os.path.join(d, "ip"), IP_AVAIL)
    _write_exe(os.path.join(d, "wpa_cli"), WPA_OK)
    _write_exe(os.path.join(d, "rc-service"), "exit 0\n")
    _write_exe(os.path.join(d, "udhcpc"), "exit 0\n")
    return d


def _run_avail(tmp_path, name, ttl):
    exe = _build(tmp_path)
    cmd_dir = _avail_dir(tmp_path, name)
    env = _env(cmd_dir)
    env["MMB_NET_AVAIL_READY"] = os.path.join(str(tmp_path), name + "-ready")
    env["MMB_NET_AVAIL_TTL_MS"] = str(ttl)
    out = subprocess.run(
        [exe, "avail"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_net_available_follows_lease(tmp_path):
    """#1187: mmb_net_available tracks the real lease (cache disabled)."""
    _run_avail(tmp_path, "avail_nocache", 0)


def test_net_linux_net_available_ttl_cache(tmp_path):
    """#1187: the `ip` probe is cached for a short TTL, then re-run."""
    _run_avail(tmp_path, "avail_cache", 200)


def _sysfs(tmp_path, name, wired=(), wireless=(), virtual=()):
    root = os.path.join(str(tmp_path), name)
    os.makedirs(root, exist_ok=True)
    for iface in list(wired) + list(wireless):
        os.makedirs(os.path.join(root, iface), exist_ok=True)
        os.makedirs(os.path.join(root, iface, "device"), exist_ok=True)
    for iface in wireless:
        os.makedirs(os.path.join(root, iface, "wireless"), exist_ok=True)
    for iface in virtual:
        os.makedirs(os.path.join(root, iface), exist_ok=True)
    return root


def _discovery_dir(tmp_path, name, ip_body=IP_FAKE):
    d = os.path.join(str(tmp_path), name)
    os.makedirs(d, exist_ok=True)
    _write_exe(os.path.join(d, "ip"), ip_body)
    return d


def _discovery_env(cmd_dir, sysfs):
    env = dict(os.environ)
    env["MMB_NET_CMD_DIR"] = cmd_dir
    env["MMB_NET_SYSFS_NET"] = sysfs
    return env


def test_net_linux_late_wired_nic_is_discovered(tmp_path):
    """#1193: a miss must not be cached, so a late wired NIC is picked up."""
    exe = _build(tmp_path)
    sysfs = _sysfs(tmp_path, "sysfs_late", wired=["lo"])
    cmd_dir = _discovery_dir(tmp_path, "fake_late", IP_NONE)
    out = subprocess.run(
        [exe, "late_eth"],
        check=True,
        capture_output=True,
        text=True,
        env=_discovery_env(cmd_dir, sysfs),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_kind_wifi_without_lease(tmp_path):
    """#1194: an unassociated wireless interface must report WIFI."""
    exe = _build(tmp_path)
    sysfs = _sysfs(tmp_path, "sysfs_wifi", wired=["eth0"], wireless=["wlan0"])
    cmd_dir = _discovery_dir(tmp_path, "fake_wifi", IP_NONE)
    out = subprocess.run(
        [exe, "kind_wifi"],
        check=True,
        capture_output=True,
        text=True,
        env=_discovery_env(cmd_dir, sysfs),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_kind_eth_without_wireless(tmp_path):
    """#1194: with no wireless interface the kind falls back to ETH."""
    exe = _build(tmp_path)
    sysfs = _sysfs(tmp_path, "sysfs_eth", wired=["lo", "eth0"])
    cmd_dir = _discovery_dir(tmp_path, "fake_eth", IP_NONE)
    out = subprocess.run(
        [exe, "kind_eth"],
        check=True,
        capture_output=True,
        text=True,
        env=_discovery_env(cmd_dir, sysfs),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_skips_virtual_interfaces(tmp_path):
    """#1195: docker0/veth must not be discovered as the wired NIC."""
    exe = _build(tmp_path)
    sysfs = _sysfs(
        tmp_path,
        "sysfs_virtual",
        wired=["eth0"],
        virtual=["docker0", "veth1234"],
    )
    cmd_dir = _discovery_dir(tmp_path, "fake_virtual", IP_VIRTUAL)
    out = subprocess.run(
        [exe, "virtual_eth"],
        check=True,
        capture_output=True,
        text=True,
        env=_discovery_env(cmd_dir, sysfs),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_prefers_wired_nic_with_lease(tmp_path):
    """#1195: when several wired NICs exist, pick the one with a lease."""
    exe = _build(tmp_path)
    sysfs = _sysfs(tmp_path, "sysfs_lease", wired=["eth0", "eth1"])
    cmd_dir = _discovery_dir(tmp_path, "fake_lease", IP_ETH1)
    out = subprocess.run(
        [exe, "lease_eth"],
        check=True,
        capture_output=True,
        text=True,
        env=_discovery_env(cmd_dir, sysfs),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_kind_honours_ethernet_option(tmp_path):
    """#1196: OPTION ETHERNET ON must win over a present unassociated Wi-Fi."""
    exe = _build(tmp_path)
    sysfs = _sysfs(tmp_path, "sysfs_option", wired=["eth0"], wireless=["wlan0"])
    cmd_dir = _discovery_dir(tmp_path, "fake_option", IP_NONE)
    out = subprocess.run(
        [exe, "kind_eth_option"],
        check=True,
        capture_output=True,
        text=True,
        env=_discovery_env(cmd_dir, sysfs),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_switches_to_newly_leased_wired_nic(tmp_path):
    """#1195: a lease that lands on another wired NIC must not stay cached out."""
    exe = _build(tmp_path)
    sysfs = _sysfs(tmp_path, "sysfs_switch", wired=["eth0", "eth1"])
    cmd_dir = _discovery_dir(tmp_path, "fake_switch", IP_ETH_SWITCH)
    first = tmp_path / "eth0-ready"
    second = tmp_path / "eth1-ready"
    first.write_text("")
    env = _discovery_env(cmd_dir, sysfs)
    env["MMB_NET_ETH0_READY"] = str(first)
    env["MMB_NET_ETH1_READY"] = str(second)
    out = subprocess.run(
        [exe, "lease_late"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout

# Real `iw dev wlan0 scan` shape: detail lines are tab-indented too, so only
# trimmed "SSID:" lines are names. Includes a hidden SSID, a duplicate and an
# empty SSID (#1559).
IW_REAL = """\
cat <<'EOF'
BSS 00:11:22:33:44:55(on wlan0)
\tlast seen: 1234.567s [boottime]
\tTSF: 987654321 usec (0d, 00:16:27)
\tfreq: 2437
\tbeacon interval: 100 TUs
\tcapability: ESS Privacy ShortSlotTime (0x0411)
\tsignal: -42.00 dBm
\tSSID: HomeNet
\tSupported rates: 1.0* 2.0* 5.5* 11.0* 6.0 9.0 12.0 18.0
\tDS Parameter set: channel 6
\tRSN:\t * Version: 1
\t\t * Group cipher: CCMP
\tHT capabilities:
\t\tCapabilities: 0x6e1
BSS 00:11:22:33:44:66(on wlan0)
\tfreq: 2412
\tSSID: Cafe Guest
\tcapability: ESS Privacy ShortSlotTime (0x0411)
BSS 00:11:22:33:44:77(on wlan0)
\tfreq: 2412
\tSSID: \\x00\\x00\\x00\\x00
BSS 00:11:22:33:44:88(on wlan0)
\tfreq: 2462
\tSSID: HomeNet
BSS 00:11:22:33:44:99(on wlan0)
\tfreq: 2462
\tSSID:
EOF
"""

# Real `wpa_cli -i wlan0 scan_results` shape: Selected line, header, tab rows
# with the SSID as field 5, plus malformed/empty rows that must be ignored.
WPA_REAL = """\
cat <<'EOF'
Selected interface 'wlan0'
bssid / frequency / signal level / flags / ssid
aa:bb:cc:dd:ee:01\t2462\t-35\t[WPA2-PSK-CCMP][ESS]\tHomeNet
aa:bb:cc:dd:ee:02\t2412\t-46\t[WPA2-PSK-CCMP][ESS]\tCafe Guest
aa:bb:cc:dd:ee:03\t2412\t-70\t[ESS]\t
aa:bb:cc:dd:ee:01\t2462\t-35\t[WPA2-PSK-CCMP][ESS]\tHomeNet
aa:bb:cc:dd:ee:04\t2412\t-50\t[ESS]\textra\tNoise
EOF
"""


def _scan_dir(tmp_path, name, iw_body, wpa_body):
    d = os.path.join(str(tmp_path), name)
    os.makedirs(d, exist_ok=True)
    _write_exe(os.path.join(d, "iw"), iw_body)
    _write_exe(os.path.join(d, "wpa_cli"), wpa_body)
    _write_exe(os.path.join(d, "ip"), IP_NONE)
    _write_exe(os.path.join(d, "rc-service"), "exit 0\n")
    _write_exe(os.path.join(d, "udhcpc"), "exit 0\n")
    return d


def test_net_linux_iw_scan_captured_output_only_ssids(tmp_path):
    """#1559: iw scan header/detail lines are not SSIDs."""
    exe = _build(tmp_path)
    cmd_dir = _scan_dir(tmp_path, "fake_iw_real", IW_REAL, WPA_OK)
    out = subprocess.run(
        [exe, "iw_real"],
        check=True,
        capture_output=True,
        text=True,
        env=_env(cmd_dir),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_wpa_cli_captured_output_only_ssids(tmp_path):
    """#1559: wpa_cli fallback needs the header and exactly five fields."""
    exe = _build(tmp_path)
    cmd_dir = _scan_dir(tmp_path, "fake_wpa_real", IW_FAIL, WPA_REAL)
    out = subprocess.run(
        [exe, "wpa_real"],
        check=True,
        capture_output=True,
        text=True,
        env=_env(cmd_dir),
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def _reconnect_dir(tmp_path, name, wpa_body, ip_body, udhcpc_body):
    d = os.path.join(str(tmp_path), name)
    os.makedirs(d, exist_ok=True)
    _write_exe(os.path.join(d, "iw"), IW_FAIL)
    _write_exe(os.path.join(d, "wpa_cli"), wpa_body)
    _write_exe(os.path.join(d, "ip"), ip_body)
    _write_exe(os.path.join(d, "rc-service"), "exit 0\n")
    _write_exe(os.path.join(d, "rfkill"), "exit 0\n")
    _write_exe(os.path.join(d, "wpa_supplicant"), "exit 0\n")
    _write_exe(os.path.join(d, "udhcpc"), udhcpc_body)
    return d


def test_net_linux_reconnect_pending_does_not_block_poll_loop(tmp_path):
    """#1558: sleeping helpers must not stall the main thread for seconds."""
    exe = _build(tmp_path)
    cmd_dir = _reconnect_dir(
        tmp_path,
        "fake_reconnect_slow",
        "sleep 5\n",
        IP_NONE,
        'touch "$MMB_NET_DHCP_MARK"\nsleep 5\n',
    )
    mark = os.path.join(str(tmp_path), "dhcp-mark")
    env = _env(cmd_dir, os.path.join(str(tmp_path), "wpa.conf"))
    env["MMB_NET_WLAN_INTERVAL_MS"] = "50"
    env["MMB_NET_WLAN_BUDGET_MS"] = "4000"
    env["MMB_NET_DHCP_MARK"] = mark
    out = subprocess.run(
        [exe, "reconnect_slow"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_reconnect_reachable_still_connects(tmp_path):
    """#1558: association + background DHCP still finish within budget."""
    exe = _build(tmp_path)
    wpa_status = """\
case " $* " in
  *" status "*) echo "wpa_state=COMPLETED" ;;
  *) exit 0 ;;
esac
"""
    cmd_dir = _reconnect_dir(
        tmp_path,
        "fake_reconnect_reachable",
        wpa_status,
        IP_BOOT,
        'touch "$MMB_NET_WLAN_READY"\nexit 0\n',
    )
    marker = os.path.join(str(tmp_path), "wlan-ready")
    env = _env(cmd_dir, os.path.join(str(tmp_path), "wpa.conf"))
    env["MMB_NET_WLAN_INTERVAL_MS"] = "50"
    env["MMB_NET_WLAN_BUDGET_MS"] = "5000"
    env["MMB_NET_WLAN_READY"] = marker
    out = subprocess.run(
        [exe, "reconnect_reachable"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_does_not_run_dhcp_before_association(tmp_path):
    """#1558: udhcpc is not started while wpa_state is not COMPLETED."""
    exe = _build(tmp_path)
    wpa_status = """\
case " $* " in
  *" status "*) echo "wpa_state=DISCONNECTED" ;;
  *) exit 0 ;;
esac
"""
    cmd_dir = _reconnect_dir(
        tmp_path,
        "fake_assoc_gate",
        wpa_status,
        IP_NONE,
        'touch "$MMB_NET_DHCP_MARK"\nexit 0\n',
    )
    mark = os.path.join(str(tmp_path), "dhcp-mark")
    env = _env(cmd_dir, os.path.join(str(tmp_path), "wpa.conf"))
    env["MMB_NET_WLAN_INTERVAL_MS"] = "20"
    env["MMB_NET_WLAN_BUDGET_MS"] = "2000"
    env["MMB_NET_DHCP_MARK"] = mark
    out = subprocess.run(
        [exe, "assoc_gate"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_dhcp_runs_in_background(tmp_path):
    """#1558: a slow udhcpc does not block the bring-up call."""
    exe = _build(tmp_path)
    wpa_status = """\
case " $* " in
  *" status "*) echo "wpa_state=COMPLETED" ;;
  *) exit 0 ;;
esac
"""
    cmd_dir = _reconnect_dir(
        tmp_path,
        "fake_dhcp_bg",
        wpa_status,
        IP_BOOT,
        'touch "$MMB_NET_DHCP_STARTED"\nsleep 2\n',
    )
    started = os.path.join(str(tmp_path), "dhcp-started")
    env = _env(cmd_dir, os.path.join(str(tmp_path), "wpa.conf"))
    env["MMB_NET_WLAN_INTERVAL_MS"] = "50"
    env["MMB_NET_WLAN_BUDGET_MS"] = "4000"
    env["MMB_NET_WLAN_READY"] = os.path.join(str(tmp_path), "never")
    env["MMB_NET_DHCP_STARTED"] = started
    out = subprocess.run(
        [exe, "dhcp_bg"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout


def test_net_linux_manual_connect_yields_while_waiting(tmp_path):
    """#1558: mmb_wlan_connect yields through mmb_poll and respects budget."""
    exe = _build(tmp_path)
    wpa_status = """\
case " $* " in
  *" status "*) echo "wpa_state=DISCONNECTED" ;;
  *) exit 0 ;;
esac
"""
    cmd_dir = _reconnect_dir(
        tmp_path,
        "fake_connect_yields",
        wpa_status,
        IP_NONE,
        'touch "$MMB_NET_DHCP_MARK"\nexit 0\n',
    )
    mark = os.path.join(str(tmp_path), "dhcp-mark")
    env = _env(cmd_dir, os.path.join(str(tmp_path), "wpa.conf"))
    env["MMB_NET_WLAN_INTERVAL_MS"] = "50"
    env["MMB_NET_WLAN_BUDGET_MS"] = "1500"
    env["MMB_NET_DHCP_MARK"] = mark
    out = subprocess.run(
        [exe, "connect_yields"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
        timeout=8,
    )
    assert "all checks passed" in out.stdout
