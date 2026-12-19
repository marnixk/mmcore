/*
 * Linux network backend (native build): Wi-Fi scan/status and wired/wireless
 * interface queries.
 *
 * Interface discovery reads /sys/class/net (a wireless interface has a
 * `wireless` directory). External tools are run through one runner so tests
 * can inject fakes with MMB_NET_CMD_DIR; the interface names can be pinned
 * with MMB_NET_WLAN_IFACE / MMB_NET_ETH_IFACE and MMB_NET_SYSFS_NET points
 * discovery at a test directory. Wi-Fi scan uses `iw` and falls
 * back to `wpa_cli`; addresses come from `ip -4 addr show`. Joining writes
 * the wpa_supplicant config and reloads it in place. Every helper has a
 * deadline (MMB_NET_CMD_TIMEOUT_MS in tests) so a stuck supplicant cannot
 * freeze the console.
 */
#include "mmbasic.h"
#include "mmb_priv.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define IFNAME_MAX 32
#define CMD_OUT 8192

static int path_exists(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0;
}

/* lstat() so a sysfs "device" symlink counts even when a test points it at a
 * target that does not exist. */
static int link_exists(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0;
}

static int iface_ipv4(const char *iface, char *buf, size_t cap);
static int iface_ipv4_b(const char *iface, char *buf, size_t cap, unsigned budget);

/* Interface discovery reads sysfs. MMB_NET_SYSFS_NET overrides the directory
 * so tests can present a controlled set of interfaces (and add one later). */
static const char *sysfs_net_dir(void)
{
	const char *e = getenv("MMB_NET_SYSFS_NET");

	return (e && e[0]) ? e : "/sys/class/net";
}

static int is_wireless(const char *name)
{
	char path[160];

	snprintf(path, sizeof path, "%s/%s/wireless", sysfs_net_dir(), name);
	return path_exists(path);
}

/* Physical NICs have a "device" symlink under /sys/class/net/<name>. Bridges,
 * docker0, veth*, virbr0 and tun/tap devices do not, so requiring it keeps
 * discovery from latching a virtual interface. */
static int is_physical(const char *name)
{
	char path[160];

	snprintf(path, sizeof path, "%s/%s/device", sysfs_net_dir(), name);
	return link_exists(path);
}

/* First physical interface matching `want_wireless` (1 wireless, 0 wired), or
 * NULL. When several match, prefer one that already has an IPv4 lease so a
 * wired NIC without one cannot shadow a connected NIC. */
static const char *discover_iface(int want_wireless)
{
	static char name[IFNAME_MAX];
	char fallback[IFNAME_MAX];
	DIR *d = opendir(sysfs_net_dir());
	struct dirent *e;

	name[0] = 0;
	fallback[0] = 0;
	if (!d)
		return 0;
	while ((e = readdir(d)))
	{
		char ip[40];

		if (e->d_name[0] == '.')
			continue;
		if (strcmp(e->d_name, "lo") == 0)
			continue;
		if (is_wireless(e->d_name) != want_wireless)
			continue;
		if (!is_physical(e->d_name))
			continue;
		if (!fallback[0])
			snprintf(fallback, sizeof fallback, "%s", e->d_name);
		if (iface_ipv4(e->d_name, ip, sizeof ip))
		{
			snprintf(name, sizeof name, "%s", e->d_name);
			break;
		}
	}
	closedir(d);
	if (!name[0] && fallback[0])
		snprintf(name, sizeof name, "%s", fallback);
	return name[0] ? name : 0;
}

static const char *wlan_iface(void)
{
	static char cached[IFNAME_MAX];
	const char *env;

	/* Keep a found name. A miss is not cached: the radio module may
	 * appear after the first OPTION WIFI. */
	if (cached[0])
		return cached;
	env = getenv("MMB_NET_WLAN_IFACE");
	if (env && env[0])
	{
		snprintf(cached, sizeof cached, "%s", env);
		return cached;
	}
	{
		const char *name = discover_iface(1);

		if (name)
			snprintf(cached, sizeof cached, "%s", name);
	}
	return cached[0] ? cached : 0;
}

static const char *eth_iface(void)
{
	static char cached[IFNAME_MAX];
	const char *env;

	/* Keep a found name while it has a lease. A wired NIC whose DHCP is
	 * still pending (or that lost its lease) is re-evaluated, so a lease that
	 * lands on another wired NIC later is picked up instead of staying
	 * latched to the first physical port. A miss is not cached either: a USB
	 * or late-loaded wired NIC may appear after the first query. */
	if (cached[0])
	{
		char ip[40];

		if (iface_ipv4(cached, ip, sizeof ip))
			return cached;
		cached[0] = 0;
	}
	env = getenv("MMB_NET_ETH_IFACE");
	if (env && env[0])
	{
		snprintf(cached, sizeof cached, "%s", env);
		return cached;
	}
	{
		const char *name = discover_iface(0);

		if (name)
			snprintf(cached, sizeof cached, "%s", name);
	}
	return cached[0] ? cached : 0;
}

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* MMB_NET_CMD_TIMEOUT_MS shortens every helper deadline (tests). */
static unsigned cmd_budget_ms(unsigned fallback)
{
	const char *e = getenv("MMB_NET_CMD_TIMEOUT_MS");
	unsigned v;

	if (!e || !e[0])
		return fallback;
	v = (unsigned)atoi(e);
	return v ? v : fallback;
}

/* Run `cmd` (parsed by the shell) capturing stdout. MMB_NET_CMD_DIR prefixes
 * argv[0] so tests supply fakes. Stdin is /dev/null and the child is its own
 * process group: a helper that waits on the keyboard, or on OpenRC, is killed
 * when `budget_ms` elapses instead of freezing the console. Returns the exit
 * status, or -1. `timed_out`, when non-NULL, distinguishes a deadline kill
 * from an ordinary nonzero exit. */
static int run_capture_ex(const char *cmd, char *out, size_t outcap,
			  unsigned budget_ms, int *timed_out)
{
	char full[512];
	const char *dir = getenv("MMB_NET_CMD_DIR");
	int pipefd[2];
	pid_t pid;
	long long deadline;
	size_t used = 0;
	int status = 0;
	int did_timeout = 0;

	if (timed_out)
		*timed_out = 0;
	if (out && outcap)
		out[0] = 0;
	budget_ms = cmd_budget_ms(budget_ms);
	if (dir && dir[0])
		snprintf(full, sizeof full, "%s/%s", dir, cmd);
	else
		snprintf(full, sizeof full, "%s", cmd);
	if (pipe(pipefd) != 0)
		return -1;
	pid = fork();
	if (pid < 0)
	{
		close(pipefd[0]);
		close(pipefd[1]);
		return -1;
	}
	if (pid == 0)
	{
		int devnull, fd;

		setpgid(0, 0);
		devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0)
		{
			dup2(devnull, 0);
			dup2(devnull, 2);
			if (devnull > 2)
				close(devnull);
		}
		dup2(pipefd[1], 1);
		close(pipefd[0]);
		close(pipefd[1]);
		for (fd = 3; fd < 256; fd++)
			close(fd);
		execl("/bin/sh", "sh", "-c", full, (char *)0);
		_exit(127);
	}
	setpgid(pid, pid);
	close(pipefd[1]);
	deadline = now_ms() + (long long)budget_ms;
	for (;;)
	{
		struct pollfd pfd;
		long long left = deadline - now_ms();
		int pr;
		char chunk[512];
		ssize_t n;

		if (left < 0)
			left = 0;
		pfd.fd = pipefd[0];
		pfd.events = POLLIN;
		pr = poll(&pfd, 1, (int)left);
		if (pr < 0)
		{
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0)
		{
			did_timeout = 1;
			break;
		}
		n = read(pipefd[0], chunk, sizeof chunk);
		if (n > 0)
		{
			if (out && outcap > 1 && used + 1 < outcap)
			{
				size_t take = (size_t)n;

				if (used + take >= outcap)
					take = outcap - 1 - used;
				memcpy(out + used, chunk, take);
				used += take;
				out[used] = 0;
			}
			continue;
		}
		break;
	}
	close(pipefd[0]);
	if (!did_timeout)
	{
		for (;;)
		{
			pid_t w = waitpid(pid, &status, WNOHANG);

			if (w == pid)
				break;
			if (w < 0 && errno != EINTR)
				return -1;
			if (now_ms() > deadline)
			{
				did_timeout = 1;
				break;
			}
			usleep(10000);
		}
	}
	if (did_timeout)
	{
		kill(-pid, SIGKILL);
		kill(pid, SIGKILL);
		waitpid(pid, &status, 0);
		if (timed_out)
			*timed_out = 1;
		return -1;
	}
	if (!WIFEXITED(status))
		return -1;
	return WEXITSTATUS(status);
}

static int run_capture(const char *cmd, char *out, size_t outcap, unsigned budget_ms)
{
	return run_capture_ex(cmd, out, outcap, budget_ms, 0);
}

/* IPv4 address of `iface` from `ip -4 addr show dev <iface>`, or 0. */
static int iface_ipv4_b(const char *iface, char *buf, size_t cap, unsigned budget)
{
	char cmd[160], out[CMD_OUT];
	const char *p;
	size_t i = 0;

	if (!iface || !buf || cap == 0)
		return 0;
	buf[0] = 0;
	snprintf(cmd, sizeof cmd, "ip -4 addr show dev %s", iface);
	if (run_capture(cmd, out, sizeof out, budget) != 0)
		return 0;
	p = strstr(out, "inet ");
	if (!p)
		return 0;
	for (p += 5; *p && *p != ' ' && *p != '/' && i + 1 < cap; p++)
		buf[i++] = *p;
	buf[i] = 0;
	return buf[0] != 0;
}

static int iface_ipv4(const char *iface, char *buf, size_t cap)
{
	return iface_ipv4_b(iface, buf, cap, 800);
}

static void copy_bounded(char *dst, size_t cap, const char *src, size_t len)
{
	if (cap == 0)
		return;
	if (len >= cap)
		len = cap - 1;
	memcpy(dst, src, len);
	dst[len] = 0;
}

static void scan_add_ssid(char ssids[][64], int maxn, int *n, const char *ssid)
{
	int i;

	if (!ssid || !ssid[0] || *n >= maxn)
		return;
	if (strncmp(ssid, "\\x00", 4) == 0)
		return;
	for (i = 0; i < *n; i++)
		if (strcmp(ssids[i], ssid) == 0)
			return;
	snprintf(ssids[*n], 64, "%s", ssid);
	(*n)++;
}

/* `iw dev <if> scan` prints one BSS block per network; the SSID is a tab
 * indented "SSID: ..." line and every other detail line is tab indented too.
 * Only trimmed lines that start with SSID: are names. */
static int parse_iw_scan(const char *out, char ssids[][64], int maxn)
{
	const char *line = out;
	int n = 0;

	while (*line)
	{
		const char *end = strchr(line, '\n');
		size_t len = end ? (size_t)(end - line) : strlen(line);
		char buf[256];
		const char *t;

		copy_bounded(buf, sizeof buf, line, len);
		if (buf[0] && buf[strlen(buf) - 1] == '\r')
			buf[strlen(buf) - 1] = 0;
		t = buf;
		while (*t == ' ' || *t == '\t')
			t++;
		if (strncmp(t, "SSID:", 5) == 0)
		{
			const char *ssid = t + 5;

			if (*ssid == ' ')
				ssid++;
			scan_add_ssid(ssids, maxn, &n, ssid);
		}
		if (!end)
			break;
		line = end + 1;
	}
	return n;
}

/* `wpa_cli -i <if> scan_results` prints a header, then tab-separated rows with
 * exactly five fields (the last is the SSID). Skip optional Selected
 * interface lines until the header, then take field 5 only from well-formed
 * rows. */
static int parse_wpa_scan(const char *out, char ssids[][64], int maxn)
{
	const char *line = out;
	int header = 0, n = 0;

	while (*line)
	{
		const char *end = strchr(line, '\n');
		size_t len = end ? (size_t)(end - line) : strlen(line);
		char buf[256];

		copy_bounded(buf, sizeof buf, line, len);
		if (buf[0] && buf[strlen(buf) - 1] == '\r')
			buf[strlen(buf) - 1] = 0;
		if (!header)
		{
			const char *t = buf;

			while (*t == ' ' || *t == '\t')
				t++;
			if (strncmp(t, "bssid", 5) == 0 &&
			    strstr(t, "frequency"))
				header = 1;
		}
		else
		{
			char *fields[8];
			char *p = buf;
			int nf = 1;

			fields[0] = buf;
			while (*p)
			{
				if (*p == '\t')
				{
					*p = 0;
					if (nf < (int)(sizeof fields / sizeof fields[0]))
						fields[nf] = p + 1;
					nf++;
					if (nf >= (int)(sizeof fields / sizeof fields[0]))
						break;
				}
				p++;
			}
			if (nf == 5)
				scan_add_ssid(ssids, maxn, &n, fields[4]);
		}
		if (!end)
			break;
		line = end + 1;
	}
	return n;
}

/* #1057: boot-time association. The ini can already hold an SSID when
 * mmb_poll() first runs, but the radio module, the interface, wpa_supplicant,
 * association and DHCP may all still be pending. mmb_wlan_start() is therefore
 * a non-blocking, idempotent bring-up: it returns 0 only once the station has
 * an IPv4 address, and -1 while the attempt is still in flight.
 * mmb_wlan_radio_pending() reports that window so core's boot bring-up retries
 * instead of latching `net_boot` and giving up. The window is bounded so a
 * missing radio cannot spin forever.
 *
 * #1558: every call also has a short wall-clock call budget and every helper
 * has a sub-second timeout, so a saved network that is out of range cannot
 * stall the poll loop for seconds at a time. Setup is resumable across calls,
 * association is checked before DHCP, DHCP runs as a background child reaped
 * with WNOHANG, and retries back off. */
#define WLAN_BOOT_BUDGET_MS 60000u
#define WLAN_ATTEMPT_MS 700u
#define WLAN_HELPER_MS 700u
#define WLAN_CALL_BUDGET_MS 900u
#define WLAN_DHCP_MS 10000u

enum {
	WLAN_STEP_CONF = 0,
	WLAN_STEP_MODPROBE,
	WLAN_STEP_LINKUP,
	WLAN_STEP_RFKILL,
	WLAN_STEP_RECONF,
	WLAN_STEP_RESTART,
	WLAN_STEP_SUPPLICANT,
	WLAN_STEP_DONE
};

static int s_wlan_window;       /* a start attempt window is open */
static int s_wlan_conf;         /* wpa_supplicant.conf written this window */
static int s_wlan_modprobe;     /* tried to load the radio module */
static int s_wlan_step = WLAN_STEP_CONF;
static long long s_wlan_deadline;
static long long s_wlan_next_try;
static long long s_wlan_call_deadline;
static unsigned s_wlan_attempt;
static char s_wlan_ssid[128];
static char s_wlan_psk[128];
static pid_t s_wlan_dhcp_pid = -1;
static long long s_wlan_dhcp_deadline;
static int s_wlan_dhcp_exited;

/* Shorten the retry window (tests). */
static unsigned wlan_env_ms(const char *name, unsigned fallback)
{
	const char *e = getenv(name);
	unsigned v;

	if (!e || !e[0])
		return fallback;
	v = (unsigned)atoi(e);
	return v ? v : fallback;
}

int mmb_wlan_available(void)
{
	return wlan_iface() != 0;
}

int mmb_wlan_radio_pending(void)
{
	if (!s_wlan_window)
		return 0;
	return now_ms() < s_wlan_deadline;
}

int mmb_wlan_scan(char ssids[][64], int maxn)
{
	const char *iface = wlan_iface();
	char cmd[160], out[CMD_OUT];
	int rc, wpa_mode = 0;

	if (!iface || maxn <= 0)
		return 0;
	snprintf(cmd, sizeof cmd, "iw dev %s scan", iface);
	rc = run_capture(cmd, out, sizeof out, 20000);
	if (rc != 0)
	{
		wpa_mode = 1;
		snprintf(cmd, sizeof cmd, "wpa_cli -i %s scan_results", iface);
		rc = run_capture(cmd, out, sizeof out, 8000);
	}
	if (rc != 0)
		return 0;
	return wpa_mode ? parse_wpa_scan(out, ssids, maxn)
			: parse_iw_scan(out, ssids, maxn);
}

/* Join a network: write the wpa_supplicant config and reload it. */
static const char *wpa_conf_path(void)
{
	const char *p = getenv("MMB_WPA_CONF");

	return (p && p[0]) ? p : "/etc/wpa_supplicant/wpa_supplicant.conf";
}

static void fput_quoted(FILE *f, const char *s)
{
	fputc('"', f);
	for (; s && *s; s++)
	{
		if (*s == '"' || *s == '\\')
			fputc('\\', f);
		fputc(*s, f);
	}
	fputc('"', f);
}

static int write_wpa_conf(const char *ssid, const char *psk)
{
	FILE *f = fopen(wpa_conf_path(), "w");

	if (!f)
		return -1;
	fprintf(f, "ctrl_interface=/var/run/wpa_supplicant\n");
	fprintf(f, "update_config=1\n\n");
	fprintf(f, "network={\n\tssid=");
	fput_quoted(f, ssid);
	fprintf(f, "\n");
	if (psk && psk[0])
	{
		fprintf(f, "\tpsk=");
		fput_quoted(f, psk);
		fprintf(f, "\n");
	}
	else
		fprintf(f, "\tkey_mgmt=NONE\n");
	fprintf(f, "}\n");
	fclose(f);
	return 0;
}

static void service_restart(const char *service)
{
	char cmd[160];

	snprintf(cmd, sizeof cmd, "rc-service %s restart", service);
	run_capture(cmd, 0, 0, 8000);
}

/* Request a DHCP lease on `iface` synchronously (wired bring-up). */
static void dhcp_get(const char *iface)
{
	char cmd[200];

	if (!iface)
		return;
	snprintf(cmd, sizeof cmd, "udhcpc -i %s -n -q -t 4 -T 2", iface);
	run_capture(cmd, 0, 0, 12000);
}

static pid_t spawn_bg(const char *cmd)
{
	char full[512];
	const char *dir = getenv("MMB_NET_CMD_DIR");
	pid_t pid;

	if (dir && dir[0])
		snprintf(full, sizeof full, "%s/%s", dir, cmd);
	else
		snprintf(full, sizeof full, "%s", cmd);
	pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0)
	{
		int devnull, fd;

		setpgid(0, 0);
		devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0)
		{
			dup2(devnull, 0);
			dup2(devnull, 1);
			dup2(devnull, 2);
			if (devnull > 2)
				close(devnull);
		}
		for (fd = 3; fd < 256; fd++)
			close(fd);
		execl("/bin/sh", "sh", "-c", full, (char *)0);
		_exit(127);
	}
	setpgid(pid, pid);
	return pid;
}

static void dhcp_kill_bg(void)
{
	int status;

	if (s_wlan_dhcp_pid <= 0)
		return;
	kill(-s_wlan_dhcp_pid, SIGKILL);
	kill(s_wlan_dhcp_pid, SIGKILL);
	waitpid(s_wlan_dhcp_pid, &status, 0);
	s_wlan_dhcp_pid = -1;
}

static void dhcp_reap(void)
{
	int status;
	pid_t w;

	if (s_wlan_dhcp_pid <= 0)
		return;
	w = waitpid(s_wlan_dhcp_pid, &status, WNOHANG);
	if (w == s_wlan_dhcp_pid)
	{
		s_wlan_dhcp_pid = -1;
		s_wlan_dhcp_exited = 1;
		return;
	}
	if (w < 0 && errno != EINTR)
	{
		s_wlan_dhcp_pid = -1;
		s_wlan_dhcp_exited = 1;
		return;
	}
	if (now_ms() > s_wlan_dhcp_deadline)
	{
		dhcp_kill_bg();
		s_wlan_dhcp_exited = 1;
	}
}

/* Start udhcpc in the background; later polls reap it with WNOHANG. */
static void dhcp_start_bg(const char *iface)
{
	char cmd[200];

	if (!iface)
		return;
	dhcp_reap();
	if (s_wlan_dhcp_pid > 0)
		return;
	snprintf(cmd, sizeof cmd, "udhcpc -i %s -n -q -t 4 -T 2", iface);
	s_wlan_dhcp_pid = spawn_bg(cmd);
	s_wlan_dhcp_deadline = now_ms() +
			       (long long)cmd_budget_ms(WLAN_DHCP_MS);
	s_wlan_dhcp_exited = 0;
}

/* Time left in this mmb_wlan_start() call, capped by `want`. 0 means the call
 * budget is used up and the caller must return and resume on a later poll. */
static unsigned wlan_helper_budget(unsigned want)
{
	long long left = s_wlan_call_deadline - now_ms();

	if (left <= 20)
		return 0;
	if ((long long)want > left)
		return (unsigned)left;
	return want;
}

static unsigned wlan_interval_ms(void)
{
	return wlan_env_ms("MMB_NET_WLAN_INTERVAL_MS", WLAN_ATTEMPT_MS);
}

/* 0.7 s -> 2 s -> 5 s -> 10 s, or the test override. */
static unsigned wlan_backoff_ms(void)
{
	static const unsigned table[] = {
		WLAN_ATTEMPT_MS, 2000u, 5000u, 10000u
	};
	const char *e = getenv("MMB_NET_WLAN_INTERVAL_MS");
	unsigned v;

	if (e && e[0])
	{
		v = (unsigned)atoi(e);
		if (v)
			return v;
	}
	if (s_wlan_attempt >= sizeof table / sizeof table[0])
		return table[sizeof table / sizeof table[0] - 1];
	return table[s_wlan_attempt];
}

static void wlan_schedule_retry(int backoff)
{
	s_wlan_next_try = now_ms() +
			  (long long)(backoff ? wlan_backoff_ms()
					      : wlan_interval_ms());
	if (backoff && s_wlan_attempt < 1000u)
		s_wlan_attempt++;
}

/* Open a fresh association window for `ssid`/`psk`. */
static void wlan_begin_window(const char *ssid, const char *psk)
{
	dhcp_kill_bg();
	snprintf(s_wlan_ssid, sizeof s_wlan_ssid, "%s", ssid);
	snprintf(s_wlan_psk, sizeof s_wlan_psk, "%s", psk ? psk : "");
	s_wlan_conf = 0;
	s_wlan_modprobe = 0;
	s_wlan_step = WLAN_STEP_CONF;
	s_wlan_attempt = 0;
	s_wlan_next_try = 0;
	s_wlan_dhcp_exited = 0;
	s_wlan_window = 1;
	s_wlan_deadline = now_ms() +
			  (long long)wlan_env_ms("MMB_NET_WLAN_BUDGET_MS",
						 WLAN_BOOT_BUDGET_MS);
}

/* Advance resumable interface/supplicant setup. Returns 0 when setup is done,
 * 1 when the call budget ran out or a helper timed out and a later poll should
 * resume. At most the remaining call budget is spent here. */
static int wlan_setup_step(const char *ssid, const char *psk)
{
	char cmd[320];
	int timed = 0, rc;

	while (s_wlan_step != WLAN_STEP_DONE)
	{
		const char *iface = wlan_iface();
		unsigned b;

		switch (s_wlan_step)
		{
		case WLAN_STEP_CONF:
			if (!s_wlan_conf)
			{
				if (write_wpa_conf(ssid, psk) != 0)
					return 1;
				s_wlan_conf = 1;
			}
			s_wlan_step = (!iface && !s_wlan_modprobe)
					      ? WLAN_STEP_MODPROBE
					      : WLAN_STEP_LINKUP;
			continue;
		case WLAN_STEP_MODPROBE:
			if (iface)
			{
				s_wlan_step = WLAN_STEP_LINKUP;
				continue;
			}
			b = wlan_helper_budget(WLAN_HELPER_MS);
			if (!b)
				return 1;
			run_capture_ex("modprobe iwlwifi", 0, 0, b, &timed);
			s_wlan_modprobe = 1;
			s_wlan_step = WLAN_STEP_LINKUP;
			if (timed)
			{
				wlan_schedule_retry(1);
				return 1;
			}
			continue;
		case WLAN_STEP_LINKUP:
			if (!iface)
				return 1;
			b = wlan_helper_budget(WLAN_HELPER_MS);
			if (!b)
				return 1;
			snprintf(cmd, sizeof cmd, "ip link set %s up", iface);
			run_capture_ex(cmd, 0, 0, b, &timed);
			if (timed)
			{
				wlan_schedule_retry(1);
				return 1;
			}
			s_wlan_step = WLAN_STEP_RFKILL;
			continue;
		case WLAN_STEP_RFKILL:
			b = wlan_helper_budget(WLAN_HELPER_MS);
			if (!b)
				return 1;
			run_capture_ex("rfkill unblock wifi", 0, 0, b, &timed);
			if (timed)
			{
				wlan_schedule_retry(1);
				return 1;
			}
			s_wlan_step = WLAN_STEP_RECONF;
			continue;
		case WLAN_STEP_RECONF:
			if (!iface)
				return 1;
			b = wlan_helper_budget(WLAN_HELPER_MS);
			if (!b)
				return 1;
			snprintf(cmd, sizeof cmd, "wpa_cli -i %s reconfigure",
				 iface);
			rc = run_capture_ex(cmd, 0, 0, b, &timed);
			if (rc == 0)
				s_wlan_step = WLAN_STEP_DONE;
			else
				s_wlan_step = WLAN_STEP_RESTART;
			if (timed)
			{
				wlan_schedule_retry(1);
				return 1;
			}
			continue;
		case WLAN_STEP_RESTART:
			b = wlan_helper_budget(WLAN_HELPER_MS);
			if (!b)
				return 1;
			rc = run_capture_ex("rc-service wpa_supplicant restart",
					    0, 0, b, &timed);
			if (rc == 0)
				s_wlan_step = WLAN_STEP_DONE;
			else
				s_wlan_step = WLAN_STEP_SUPPLICANT;
			if (timed)
			{
				wlan_schedule_retry(1);
				return 1;
			}
			continue;
		case WLAN_STEP_SUPPLICANT:
			if (!iface)
				return 1;
			b = wlan_helper_budget(WLAN_HELPER_MS);
			if (!b)
				return 1;
			snprintf(cmd, sizeof cmd,
				 "wpa_supplicant -B -i %s -c %s",
				 iface, wpa_conf_path());
			rc = run_capture_ex(cmd, 0, 0, b, &timed);
			if (rc == 0)
			{
				s_wlan_step = WLAN_STEP_DONE;
				continue;
			}
			s_wlan_step = WLAN_STEP_LINKUP;
			wlan_schedule_retry(1);
			return 1;
		default:
			s_wlan_step = WLAN_STEP_DONE;
			break;
		}
	}
	return 0;
}

/* Is the link associated? wpa_cli status first, then iw link as a fallback.
 * `blocked` is set when a probe hit its timeout, so the caller backs off
 * instead of hammering the next helper. */
static int wlan_probe_associated(const char *iface, int *blocked)
{
	char cmd[160], out[CMD_OUT];
	unsigned b;
	int rc, timed = 0;

	*blocked = 0;
	b = wlan_helper_budget(WLAN_HELPER_MS);
	if (!b)
	{
		*blocked = 1;
		return 0;
	}
	snprintf(cmd, sizeof cmd, "wpa_cli -i %s status", iface);
	rc = run_capture_ex(cmd, out, sizeof out, b, &timed);
	if (!timed && rc == 0)
	{
		if (strstr(out, "wpa_state=COMPLETED"))
			return 1;
		if (strstr(out, "wpa_state="))
			return 0;
	}
	b = wlan_helper_budget(WLAN_HELPER_MS);
	if (!b)
	{
		*blocked = 1;
		return 0;
	}
	snprintf(cmd, sizeof cmd, "iw dev %s link", iface);
	rc = run_capture_ex(cmd, out, sizeof out, b, &timed);
	if (rc == 0 && strstr(out, "Connected to"))
		return 1;
	if (timed)
		*blocked = 1;
	return 0;
}

int mmb_wlan_start(const char *ssid, const char *psk)
{
	long long now;
	char ip[40];
	const char *iface;
	int blocked, associated;

	if (!ssid || !ssid[0])
	{
		s_wlan_window = 0;
		dhcp_kill_bg();
		return -1;
	}
	if (!s_wlan_window || strcmp(ssid, s_wlan_ssid) != 0 ||
	    strcmp(psk ? psk : "", s_wlan_psk) != 0)
		wlan_begin_window(ssid, psk);
	now = now_ms();
	if (now >= s_wlan_deadline)
		return -1;
	if (now < s_wlan_next_try)
		return -1;
	s_wlan_call_deadline = now_ms() + (long long)WLAN_CALL_BUDGET_MS;
	dhcp_reap();
	if (s_wlan_step != WLAN_STEP_DONE)
	{
		if (wlan_setup_step(ssid, psk) != 0)
			return -1;
	}
	iface = wlan_iface();
	{
		unsigned b = wlan_helper_budget(WLAN_HELPER_MS);

		if (iface && b && iface_ipv4_b(iface, ip, sizeof ip, b))
		{
			s_wlan_window = 0;
			return 0;
		}
		if (iface && !b)
			return -1;
	}
	/* Wait for the background DHCP client instead of running it inline. */
	if (s_wlan_dhcp_pid > 0)
	{
		wlan_schedule_retry(0);
		return -1;
	}
	if (s_wlan_dhcp_exited)
	{
		s_wlan_dhcp_exited = 0;
		wlan_schedule_retry(1);
		return -1;
	}
	if (!iface)
	{
		wlan_schedule_retry(1);
		return -1;
	}
	associated = wlan_probe_associated(iface, &blocked);
	if (blocked || !associated)
	{
		wlan_schedule_retry(1);
		return -1;
	}
	/* Only ask for a lease once association completed. */
	dhcp_start_bg(iface);
	wlan_schedule_retry(0);
	return -1;
}

int mmb_wlan_connect(const char *ssid, const char *psk)
{
	long long start, deadline;
	unsigned budget;

	if (!ssid || !ssid[0])
		return -1;
	/* A manual join gets a fresh window even if a boot attempt already
	 * exhausted its budget and mmb_poll latched. */
	wlan_begin_window(ssid, psk);
	budget = wlan_env_ms("MMB_NET_WLAN_BUDGET_MS", WLAN_BOOT_BUDGET_MS);
	if (budget > 20000u)
		budget = 20000u;
	start = now_ms();
	deadline = start + (long long)budget;
	while (now_ms() < deadline)
	{
		if (mmb_wlan_start(ssid, psk) == 0)
			return 0;
		if (!mmb_wlan_radio_pending())
			return -1;
		/* Keep the console alive while waiting for association/DHCP. */
		mmb_poll();
		usleep(10000);
	}
	return mmb_wlan_start(ssid, psk) == 0 ? 0 : -1;
}

int mmb_wlan_status(void)
{
	char ip[40];

	return iface_ipv4(wlan_iface(), ip, sizeof ip);
}

int mmb_wlan_ip(char *buf, int bufsize)
{
	if (!buf || bufsize < 8)
		return -1;
	if (!iface_ipv4(wlan_iface(), buf, (size_t)bufsize))
		buf[0] = 0;
	return 0;
}

int mmb_wlan_ipconfig(char *buf, int bufsize)
{
	char ip[40];

	if (!buf || bufsize < 32)
		return -1;
	if (!mmb_wlan_available())
		snprintf(buf, (size_t)bufsize, "Interface: Wi-Fi\nWi-Fi not available\n");
	else if (iface_ipv4(wlan_iface(), ip, sizeof ip))
		snprintf(buf, (size_t)bufsize,
			 "Interface: Wi-Fi\nIP Address: %s\nDHCP: yes\n", ip);
	else
		snprintf(buf, (size_t)bufsize, "Interface: Wi-Fi\nNot connected\n");
	return 0;
}

void mmb_wlan_poll(void)
{
	dhcp_reap();
}
void mmb_wlan_apply_country(void) {}

int mmb_eth_available(void)
{
	return eth_iface() != 0;
}

int mmb_eth_start(void)
{
	if (!eth_iface())
		return -1;
	service_restart("networking");
	dhcp_get(eth_iface());
	return 0;
}

int mmb_eth_status(void)
{
	char ip[40];

	return iface_ipv4(eth_iface(), ip, sizeof ip);
}

int mmb_eth_wait_dhcp(unsigned ms)
{
	char ip[40];
	unsigned waited = 0;

	if (ms == 0)
		ms = 1;
	while (waited < ms)
	{
		if (iface_ipv4(eth_iface(), ip, sizeof ip))
			return 1;
		usleep(100000);
		waited += 100;
	}
	return iface_ipv4(eth_iface(), ip, sizeof ip) ? 1 : 0;
}

int mmb_eth_ip(char *buf, int bufsize)
{
	if (!buf || bufsize < 8)
		return -1;
	if (!iface_ipv4(eth_iface(), buf, (size_t)bufsize))
		buf[0] = 0;
	return 0;
}

int mmb_eth_ipconfig(char *buf, int bufsize)
{
	char ip[40];

	if (!buf || bufsize < 32)
		return -1;
	if (iface_ipv4(eth_iface(), ip, sizeof ip))
		snprintf(buf, (size_t)bufsize,
			 "Interface: Ethernet\nIP Address: %s\nDHCP: yes\n", ip);
	else
		snprintf(buf, (size_t)bufsize, "Interface: Ethernet\nNot connected\n");
	return 0;
}

int mmb_net_kind(void)
{
	/* Native Linux always has both stacks present, so presence alone cannot
	 * tell which one OPTION configured. Honour the saved Ethernet option
	 * first: parse_ethernet() sets it before asking, so a dual-interface host
	 * no longer refuses "OPTION ETHERNET ON" because a wireless interface
	 * happens to exist. With no configured Ethernet, report by presence, not
	 * by lease: a Wi-Fi-only device that is still associating has a wireless
	 * interface but no lease yet, and must not be reported as wired (#1194).
	 * This mirrors Circle's s_net_kind, which reflects the opened interface. */
	if (G.opt.ethernet_enabled && mmb_eth_available())
		return MMB_NET_ETH;
	if (mmb_wlan_available())
		return MMB_NET_WIFI;
	if (mmb_eth_available())
		return MMB_NET_ETH;
	return MMB_NET_NONE;
}

/* #1187: the Linux build must report a real link, not a constant 1. A lease
 * (non-loopback IPv4) on the wired or wireless interface means connectivity.
 * Probing shells out to `ip`, which is too heavy for the poll loop, so the
 * result is cached for a short TTL. MMB_NET_AVAIL_TTL_MS overrides the TTL
 * (tests; 0 disables the cache and re-probes every call). */
#define NET_AVAIL_TTL_MS 2000u

static unsigned net_avail_ttl_ms(void)
{
	const char *e = getenv("MMB_NET_AVAIL_TTL_MS");

	if (!e || !e[0])
		return NET_AVAIL_TTL_MS;
	return (unsigned)atoi(e);
}

int mmb_net_available(void)
{
	static int cached;
	static int have;
	static long long checked;
	long long now = now_ms();
	unsigned ttl = net_avail_ttl_ms();

	if (have && ttl && now - checked < (long long)ttl)
		return cached;
	/* A wired lease is the common case; only probe Wi-Fi when it is absent.
	 * Start the TTL after the probes finish, not before: on a slow helper the
	 * cache would otherwise already be stale when the call returns. */
	cached = mmb_eth_status() || mmb_wlan_status();
	checked = now_ms();
	have = 1;
	return cached;
}
