#include "mmbasic.h"

/*
 * TCP platform layer used by CONNECT and TERM.
 *
 * Every image defines MMB_CIRCLE_NET and constructs CNetSubSystem here
 * (Wi-Fi or Ethernet, one at a time). QEMU uses USB CDC ethernet
 * (-device usb-net); without that gadget GetNetDevice() is empty.
 *
 * Circle's CSocket::Connect waits until SYN completes or TCP retransmits
 * give up (~90s). That must not run on the interpreter task: TERM/CONNECT
 * would freeze the UI. Open runs on a CTask; the caller polls with a short
 * timeout. Circle patch circle-wifi-149.patch wakes Connect() on abort.
 *
 * CSocket::Receive copies min(buflen, segment) then frees the rest of that
 * TCP buffer, so dest must be at least FRAME_BUFFER_SIZE (1600). This layer
 * only holds one frame leftover. TERM owns the 512KB interpret ring.
 */

#ifdef MMB_CIRCLE_NET
#include <circle/net/netsubsystem.h>
#include <circle/net/socket.h>
#include <circle/net/in.h>
#include <circle/net/dnsclient.h>
#include <circle/net/ipaddress.h>
#include <circle/net/error.h>
#include <circle/net/networklayer.h>
#include <circle/net/checksumcalculator.h>
#include <circle/net/icmphandler.h>
#include <circle/net/transportlayer.h>
#include <circle/netdevice.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/task.h>
#include <circle/string.h>
#include <circle/timer.h>
#include <circle/util.h>
#include <circle/macros.h>
#include <circle/new.h>
#endif

#ifdef MMB_CIRCLE_NET

#define MMB_NET_CONNECT_MS  25000
#define MMB_NET_GW_PROBE_MS 2000

static CScheduler *s_net_sched;
static CNetSubSystem *s_stack;
static int s_net_kind;

CNetSubSystem *mmb_circle_net(void)
{
	return s_stack;
}

extern "C" int mmb_net_kind(void)
{
	return s_net_kind;
}

extern "C" void mmb_net_pump(void);

extern "C" int mmb_net_open(int kind)
{
	TNetDeviceType type;

	if (kind != MMB_NET_WIFI && kind != MMB_NET_ETH)
		return -1;
	if (s_stack)
	{
		if (s_net_kind == kind)
			return 0;
		return -1;
	}
	if (!CScheduler::IsActive())
		s_net_sched = new CScheduler();
	type = (kind == MMB_NET_ETH) ? NetDeviceTypeEthernet : NetDeviceTypeWLAN;
	s_stack = new CNetSubSystem(0, 0, 0, 0, "mmbasic", type);
	if (!s_stack)
		return -1;
	if (!s_stack->Initialize(FALSE))
	{
		delete s_stack;
		s_stack = 0;
		s_net_kind = MMB_NET_NONE;
		return -1;
	}
	s_net_kind = kind;
	return 0;
}

static CNetSubSystem *net_sys(void)
{
	return s_stack;
}

/* The raw TCP socket is a single machine resource shared by every virtual
 * console, like JUKE/audio: only the active console drives it, but opening it
 * on one console is visible to all. Per-console TERM state (#767) must not
 * duplicate it. */
static CSocket *s_sock;
static u8 s_rx[FRAME_BUFFER_SIZE];
static unsigned s_rxn;
static unsigned s_rxoff;

static char s_open_host[80];
static int s_open_port;
static volatile unsigned s_gen;
static volatile int s_open_done;
static volatile int s_open_result;
static volatile int s_abandon;
static volatile int s_task_busy;
static volatile int s_open_error;
static char s_pending_host[80];
static int s_pending_port;
static volatile int s_pending;
static int s_peer_closed;
static int s_rx_error;

static unsigned s_dbg_bytes;
static unsigned s_dbg_zero;
static unsigned s_dbg_err;
static unsigned s_dbg_ok;
static unsigned s_dbg_send;
static int s_dbg_last;
static unsigned s_dbg_at;

static unsigned s_gw_at;
static int s_gw_cached;

static void tcp_stats_reset(void)
{
	s_dbg_bytes = 0;
	s_dbg_zero = 0;
	s_dbg_err = 0;
	s_dbg_ok = 0;
	s_dbg_send = 0;
	s_dbg_last = 0;
	s_dbg_at = 0;
}

static void set_error(int err)
{
	s_open_error = err;
}

static const char *err_text(int err)
{
	switch (err)
	{
	case 1:
		return "Network not available";
	case 2:
		return "DNS failed";
	case 3:
		return "TCP timeout";
	case 4:
		return "TCP refused";
	default:
		return "Connect failed";
	}
}

static const char *close_text(int err)
{
	switch (err)
	{
	case -NET_ERROR_NOT_CONNECTED:
		return "closed by remote host";
	case -NET_ERROR_CONNECTION_RESET:
		return "reset by peer";
	case -NET_ERROR_CONNECTION_TIMED_OUT:
		return "timed out (no ACK from peer)";
	case -NET_ERROR_CONNECTION_REFUSED:
		return "refused";
	case -NET_ERROR_DESTINATION_UNREACHABLE:
		return "host unreachable";
	case -NET_ERROR_PROTOCOL_ERROR:
		return "protocol error";
	case 0:
		return "";
	default:
		return "network error";
	}
}

static void note_rx_error(int n)
{
	s_peer_closed = 1;
	if (!s_rx_error)
		s_rx_error = n;
}

static void abort_inflight(void)
{
	CNetSubSystem *net = net_sys();

	if (net && net->GetTransportLayer())
		net->GetTransportLayer()->AbortConnecting();
}

static int wait_net(unsigned ms)
{
	CNetSubSystem *net = net_sys();
	unsigned start, limit;

	if (!net)
		return 0;
	if (net->IsRunning())
		return 1;
	start = CTimer::GetClockTicks();
	limit = ms * 1000u;
	while (CTimer::GetClockTicks() - start < limit)
	{
		if (net->IsRunning())
			return 1;
		if (CScheduler::IsActive())
			CScheduler::Get()->MsSleep(50);
		else
			CTimer::SimpleMsDelay(50);
	}
	return net->IsRunning() ? 1 : 0;
}

static int gateway_probe(int force)
{
	CNetSubSystem *net = net_sys();
	CNetConfig *cfg;
	CNetworkLayer *nl;
	const CIPAddress *gw;
	const CIPAddress *own;
	unsigned start, now;
	u8 pkt[12];
	u8 rx[FRAME_BUFFER_SIZE];
	unsigned rxn;
	CIPAddress sender, recv;
	static u16 s_seq;

	now = CTimer::GetClockTicks();
	if (!force && s_gw_at && now - s_gw_at < 2000u * 1000u)
		return s_gw_cached;

	s_gw_cached = 0;
	s_gw_at = now;
	if (!net)
		return 0;
	cfg = net->GetConfig();
	nl = net->GetNetworkLayer();
	if (!cfg || !nl)
		return 0;
	gw = cfg->GetDefaultGateway();
	own = cfg->GetIPAddress();
	if (!gw || !gw->IsSet() || gw->IsNull() || !own || !own->IsSet() || own->IsNull())
		return 0;

	memset(pkt, 0, sizeof pkt);
	pkt[0] = ICMP_TYPE_ECHO;
	pkt[1] = ICMP_CODE_ECHO;
	s_seq++;
	pkt[4] = (u8)(0x4D);
	pkt[5] = (u8)(0x4D);
	pkt[6] = (u8)(s_seq >> 8);
	pkt[7] = (u8)(s_seq & 0xFF);
	pkt[8] = 'm';
	pkt[9] = 'm';
	pkt[10] = 'b';
	pkt[11] = 0;
	{
		u16 csum = CChecksumCalculator::SimpleCalculate(pkt, sizeof pkt);
		memcpy(pkt + 2, &csum, sizeof csum);
	}

	nl->EnableReceiveICMP(TRUE);
	if (!nl->Send(*gw, pkt, sizeof pkt, IPPROTO_ICMP))
	{
		nl->EnableReceiveICMP(FALSE);
		return 0;
	}

	start = CTimer::GetClockTicks();
	while (CTimer::GetClockTicks() - start < MMB_NET_GW_PROBE_MS * 1000u)
	{
		rxn = 0;
		if (nl->ReceiveICMP(rx, &rxn, &sender, &recv) && rxn >= 8)
		{
			if (rx[0] == ICMP_TYPE_ECHO_REPLY &&
			    rx[4] == pkt[4] && rx[5] == pkt[5])
			{
				s_gw_cached = 1;
				s_gw_at = CTimer::GetClockTicks();
				nl->EnableReceiveICMP(FALSE);
				return 1;
			}
		}
		if (CScheduler::IsActive())
			CScheduler::Get()->MsSleep(50);
		else
			CTimer::SimpleMsDelay(50);
	}
	nl->EnableReceiveICMP(FALSE);
	return 0;
}

static int live_net(void)
{
	CNetSubSystem *net = net_sys();

	if (!net || !net->IsRunning())
		return 0;
	return 1;
}

static int map_connect_rc(int rc)
{
	if (rc == 0)
		return 0;
	if (s_abandon)
	{
		set_error(3);
		return -1;
	}
	if (rc == -NET_ERROR_CONNECTION_REFUSED)
	{
		set_error(4);
		return -1;
	}
	if (rc == -NET_ERROR_CONNECTION_TIMED_OUT)
	{
		set_error(3);
		return -1;
	}
	set_error(5);
	return -1;
}

static int tcp_connect_once(CSocket **out_sock)
{
	CNetSubSystem *net = net_sys();
	CSocket *sock;
	CIPAddress ip;
	int rc;

	*out_sock = 0;
	if (!net)
	{
		set_error(1);
		return -1;
	}
	if (!wait_net(3000) || !live_net())
	{
		set_error(1);
		return -1;
	}
	if (s_abandon)
		return -1;
	{
		CDNSClient dns(net);
		if (!dns.Resolve(s_open_host, &ip))
		{
			set_error(2);
			return -1;
		}
	}
	if (s_abandon)
		return -1;
	sock = new CSocket(net, IPPROTO_TCP);
	if (!sock)
	{
		set_error(5);
		return -1;
	}
	rc = sock->Connect(ip, (u16)s_open_port);
	if (s_abandon || rc < 0)
	{
		delete sock;
		return map_connect_rc(rc);
	}
	*out_sock = sock;
	set_error(0);
	return 0;
}

class CTcpOpenTask : public CTask
{
public:
	CTcpOpenTask(unsigned gen)
	: CTask(TASK_STACK_SIZE),
	  m_gen(gen)
	{
	}

	void Run(void)
	{
		CSocket *sock = 0;
		int rc;

		s_task_busy = 1;
		rc = tcp_connect_once(&sock);

		if (m_gen != s_gen || s_abandon)
		{
			if (sock)
				delete sock;
			s_task_busy = 0;
			return;
		}
		if (rc == 0)
		{
			s_sock = sock;
			s_open_result = 0;
		}
		else
		{
			s_open_result = -1;
		}
		s_open_done = 1;
		s_task_busy = 0;
	}

private:
	unsigned m_gen;
};

static void start_open_task(void)
{
	s_open_done = 0;
	s_open_result = -1;
	s_abandon = 0;
	s_gen++;
	new CTcpOpenTask(s_gen);
}

extern "C" {

int mmb_net_gateway_ok(int force)
{
	CNetSubSystem *net = net_sys();

	if (!net || !net->IsRunning())
		return 0;
	return gateway_probe(force ? 1 : 0);
}

void mmb_net_tcp_close(void)
{
	s_abandon = 1;
	s_pending = 0;
	s_peer_closed = 0;
	s_gen++;
	s_rxn = 0;
	s_rxoff = 0;
	tcp_stats_reset();
	abort_inflight();
	if (s_sock)
	{
		delete s_sock;
		s_sock = 0;
	}
}

int mmb_net_available(void)
{
	return live_net() ? 1 : 0;
}

/* One UDP request/response round trip (NTP). A fresh datagram socket per
 * call keeps this independent of the TCP client state. */
int mmb_net_udp_roundtrip(const char *host, int port,
			  const void *tx, unsigned txlen,
			  void *rx, unsigned rxcap, int timeout_ms)
{
	CNetSubSystem *net = net_sys();
	CIPAddress ip;
	CIPAddress from;
	CSocket *sock;
	u16 fport = 0;
	unsigned start;
	int rc;

	if (!host || !host[0] || port < 1 || port > 65535 || !tx || !rx ||
	    !txlen || !rxcap)
		return -2;
	if (!net || !live_net())
		return -1;
	{
		CDNSClient dns(net);
		if (!dns.Resolve(host, &ip))
			return -2;
	}
	sock = new CSocket(net, IPPROTO_UDP);
	if (!sock)
		return -2;
	sock->Bind(0);
	rc = sock->SendTo(tx, txlen, MSG_DONTWAIT, ip, (u16)port);
	if (rc < 0)
	{
		delete sock;
		return -2;
	}
	start = CTimer::GetClockTicks();
	for (;;)
	{
		rc = sock->ReceiveFrom(rx, rxcap, MSG_DONTWAIT, &from, &fport);
		if (rc > 0)
			break;
		if (rc < 0)
		{
			rc = -2;
			break;
		}
		if (CTimer::GetClockTicks() - start >= (unsigned)timeout_ms * 1000u)
		{
			rc = 0;
			break;
		}
		if (CScheduler::IsActive())
			CScheduler::Get()->MsSleep(20);
		else
			CTimer::SimpleMsDelay(20);
	}
	delete sock;
	return rc;
}

const char *mmb_net_tcp_errmsg(void)
{
	return err_text(s_open_error);
}

const char *mmb_net_tcp_close_reason(void)
{
	return close_text(s_rx_error);
}

int mmb_net_tcp_cancelling(void)
{
	return (s_pending && s_task_busy) ? 1 : 0;
}

int mmb_net_tcp_begin(const char *host, int port)
{
	unsigned n;

	if (!host || !host[0] || port < 1 || port > 65535)
	{
		set_error(5);
		return -1;
	}
	if (!net_sys())
	{
		set_error(1);
		return -1;
	}
	if (!CScheduler::IsActive())
	{
		set_error(1);
		return -1;
	}

	s_abandon = 1;
	s_gen++;
	abort_inflight();
	if (s_sock)
	{
		delete s_sock;
		s_sock = 0;
	}
	s_rxn = 0;
	s_rxoff = 0;
	s_peer_closed = 0;
	s_rx_error = 0;

	n = 0;
	while (host[n] && n + 1 < sizeof s_open_host)
	{
		s_open_host[n] = host[n];
		n++;
	}
	s_open_host[n] = 0;
	s_open_port = port;
	set_error(0);

	if (s_task_busy)
	{
		n = 0;
		while (host[n] && n + 1 < sizeof s_pending_host)
		{
			s_pending_host[n] = host[n];
			n++;
		}
		s_pending_host[n] = 0;
		s_pending_port = port;
		s_pending = 1;
		return 0;
	}

	s_pending = 0;
	start_open_task();
	return 0;
}

int mmb_net_tcp_status(void)
{
	if (s_sock)
		return 1;
	if (s_pending && !s_task_busy)
	{
		unsigned n = 0;

		while (s_pending_host[n] && n + 1 < sizeof s_open_host)
		{
			s_open_host[n] = s_pending_host[n];
			n++;
		}
		s_open_host[n] = 0;
		s_open_port = s_pending_port;
		s_pending = 0;
		start_open_task();
		return 0;
	}
	if (s_pending)
		return 0;
	if (s_abandon && !s_task_busy && !s_open_done)
		return -1;
	if (s_open_done)
		return s_open_result == 0 ? 1 : -1;
	return 0;
}

/* Hand the connected socket to another transport (TLS), which then owns it.
 * The TCP statics are cleared so mmb_net_tcp_close() does not delete it. */
extern "C" CSocket *mmb_net_tcp_take_socket(void)
{
	CSocket *sock = s_sock;

	s_sock = 0;
	s_rxn = 0;
	s_rxoff = 0;
	return sock;
}

int mmb_net_tcp_open(const char *host, int port)
{
	unsigned start;

	if (mmb_net_tcp_begin(host, port) != 0)
		return -1;
	start = CTimer::GetClockTicks();
	for (;;)
	{
		int st = mmb_net_tcp_status();
		if (st == 1)
			return 0;
		if (st < 0)
			return -1;
		if (CTimer::GetClockTicks() - start > MMB_NET_CONNECT_MS * 1000u)
		{
			set_error(3);
			mmb_net_tcp_close();
			return -1;
		}
		mmb_net_pump();
		if (CScheduler::IsActive())
			CScheduler::Get()->MsSleep(5);
		else
			CTimer::SimpleMsDelay(5);
	}
}

int mmb_net_tcp_send(const void *data, unsigned n)
{
	int rc;

	if (!s_sock || !data || !n)
		return -1;
	rc = s_sock->Send(data, n, MSG_DONTWAIT);
	if (CScheduler::IsActive())
		CScheduler::Get()->Yield();
	if (rc > 0)
		s_dbg_send += (unsigned)rc;
	return rc;
}

int mmb_net_tcp_recv(void *data, unsigned maxn)
{
	unsigned char *dst;
	unsigned out = 0;

	if (!s_sock)
		return -1;
	if (!data || !maxn)
		return 0;
	dst = (unsigned char *)data;
	for (;;)
	{
		if (s_rxoff < s_rxn)
		{
			unsigned n = s_rxn - s_rxoff;
			if (n > maxn - out)
				n = maxn - out;
			memcpy(dst + out, s_rx + s_rxoff, n);
			s_rxoff += n;
			out += n;
			if (out == maxn)
				return (int)out;
			continue;
		}
		s_rxn = 0;
		s_rxoff = 0;
		{
			int n = s_sock->Receive(s_rx, FRAME_BUFFER_SIZE, MSG_DONTWAIT);
			if (CScheduler::IsActive())
				CScheduler::Get()->Yield();
			if (n < 0)
			{
				s_dbg_err++;
				s_dbg_last = n;
				s_dbg_at = 0;
				note_rx_error(n);
				return out ? (int)out : n;
			}
			if (n == 0)
			{
				s_dbg_zero++;
				s_dbg_last = 0;
				if (CScheduler::IsActive())
					CScheduler::Get()->MsSleep(1);
				return (int)out;
			}
			s_dbg_ok++;
			s_dbg_bytes += (unsigned)n;
			s_dbg_last = n;
			s_rxn = (unsigned)n;
			s_rxoff = 0;
		}
	}
}

int mmb_net_tcp_rx_avail(void)
{
	if (!s_sock || s_peer_closed)
		return 0;
	if (s_rxoff < s_rxn)
		return (int)(s_rxn - s_rxoff);
	{
		int n = s_sock->Receive(s_rx, FRAME_BUFFER_SIZE, MSG_DONTWAIT);
		if (CScheduler::IsActive())
			CScheduler::Get()->Yield();
		if (n < 0)
		{
			s_dbg_err++;
			s_dbg_last = n;
			s_dbg_at = 0;
			note_rx_error(n);
			return 0;
		}
		if (n <= 0)
		{
			s_dbg_zero++;
			s_dbg_last = 0;
			if (CScheduler::IsActive())
				CScheduler::Get()->MsSleep(1);
			return 0;
		}
		s_dbg_ok++;
		s_dbg_bytes += (unsigned)n;
		s_dbg_last = n;
		s_rxn = (unsigned)n;
		s_rxoff = 0;
		return n;
	}
}

int mmb_net_tcp_peer_closed(void)
{
	return s_peer_closed;
}

void mmb_net_tcp_debug_poll(void)
{
	CSocket::TStatus st;
	CString line;
	unsigned now, left;

	if (!mmb_opt_wifi_debug() || !mmb_opt_console_serial())
		return;
	if (!s_sock)
		return;
	now = CTimer::GetClockTicks();
	if (s_dbg_at != 0 && now - s_dbg_at < 500000u)
		return;
	s_dbg_at = now;
	st = s_sock->GetStatus();
	left = (s_rxoff < s_rxn) ? (s_rxn - s_rxoff) : 0;
	line.Format(
		"!TCP bytes=%u zero=%u err=%u last=%d left=%u ok=%u send=%u conn=%u rxrdy=%u txrdy=%u peer=%u\r\n",
		s_dbg_bytes, s_dbg_zero, s_dbg_err, s_dbg_last, left, s_dbg_ok,
		s_dbg_send, st.bConnected ? 1u : 0u, st.bRxReady ? 1u : 0u,
		st.bTxReady ? 1u : 0u, s_peer_closed ? 1u : 0u);
	mmb_serial_write((const char *)line);
}

void mmb_net_yield(void)
{
	if (CScheduler::IsActive())
		CScheduler::Get()->Yield();
}

/*
 * Server-side sockets (FTP). Circle's CSocket::Accept blocks in
 * m_Event.Wait() while the connection is only listening, and Close() does
 * not wake it, so a listener task cannot be stopped cleanly. This layer
 * therefore drives CTransportLayer directly: it polls IsConnected() first
 * and only calls Accept() once a peer has completed the handshake, which
 * never blocks. Accepted connections are referenced by small integer ids.
 */

#define SRV_MAX_LISTEN 2
#define SRV_MAX_CONN   4

struct srv_listen
{
	int used;
	int h;			/* CTransportLayer listen handle */
	unsigned short port;
};

struct srv_conn
{
	int used;
	int h;			/* CTransportLayer connection handle */
	int closed;
	unsigned char rx[FRAME_BUFFER_SIZE];
	unsigned rxn;
	unsigned rxoff;
};

static struct srv_listen s_srv_lsn[SRV_MAX_LISTEN];
static struct srv_conn s_srv_con[SRV_MAX_CONN];

static CTransportLayer *srv_tl(void)
{
	CNetSubSystem *net = net_sys();

	if (!net)
		return 0;
	return net->GetTransportLayer();
}

int mmb_net_srv_listen(int port)
{
	CTransportLayer *tl;
	int i, h;

	if (port < 1 || port > 65535)
		return -1;
	tl = srv_tl();
	if (!tl || !live_net())
		return -1;
	for (i = 0; i < SRV_MAX_LISTEN; i++)
		if (!s_srv_lsn[i].used)
			break;
	if (i == SRV_MAX_LISTEN)
		return -1;
	h = tl->Listen((u16)port, IPPROTO_TCP);
	if (h < 0)
		return -1;
	s_srv_lsn[i].used = 1;
	s_srv_lsn[i].h = h;
	s_srv_lsn[i].port = (unsigned short)port;
	return i;
}

int mmb_net_srv_port(int lsn)
{
	if (lsn < 0 || lsn >= SRV_MAX_LISTEN || !s_srv_lsn[lsn].used)
		return 0;
	return (int)s_srv_lsn[lsn].port;
}

void mmb_net_srv_listen_close(int lsn)
{
	CTransportLayer *tl = srv_tl();

	if (lsn < 0 || lsn >= SRV_MAX_LISTEN || !s_srv_lsn[lsn].used)
		return;
	if (tl && s_srv_lsn[lsn].h >= 0)
		tl->Disconnect(s_srv_lsn[lsn].h);
	s_srv_lsn[lsn].used = 0;
	s_srv_lsn[lsn].h = -1;
}

static int srv_alloc_conn(int h)
{
	int i;

	for (i = 0; i < SRV_MAX_CONN; i++)
	{
		if (!s_srv_con[i].used)
		{
			s_srv_con[i].used = 1;
			s_srv_con[i].h = h;
			s_srv_con[i].closed = 0;
			s_srv_con[i].rxn = 0;
			s_srv_con[i].rxoff = 0;
			return i;
		}
	}
	return -1;
}

int mmb_net_srv_accept(int lsn)
{
	CTransportLayer *tl = srv_tl();
	int h, nh, c;
	CIPAddress foreign;
	u16 foreign_port;

	if (!tl || lsn < 0 || lsn >= SRV_MAX_LISTEN || !s_srv_lsn[lsn].used)
		return -1;
	h = s_srv_lsn[lsn].h;
	if (h < 0 || !tl->IsConnected(h))
		return -1;
	if (tl->Accept(&foreign, &foreign_port, h) < 0)
	{
		tl->Disconnect(h);
		s_srv_lsn[lsn].h = tl->Listen(s_srv_lsn[lsn].port, IPPROTO_TCP);
		if (s_srv_lsn[lsn].h < 0)
			s_srv_lsn[lsn].used = 0;
		return -1;
	}
	nh = tl->Listen(s_srv_lsn[lsn].port, IPPROTO_TCP);
	if (nh < 0)
	{
		tl->Disconnect(h);
		s_srv_lsn[lsn].used = 0;
		return -1;
	}
	s_srv_lsn[lsn].h = nh;
	c = srv_alloc_conn(h);
	if (c < 0)
		tl->Disconnect(h);
	return c;
}

int mmb_net_srv_recv(int conn, void *data, unsigned maxn)
{
	struct srv_conn *c;
	CTransportLayer *tl = srv_tl();
	unsigned char *dst = (unsigned char *)data;
	unsigned out = 0;

	if (!tl || conn < 0 || conn >= SRV_MAX_CONN || !s_srv_con[conn].used)
		return -1;
	c = &s_srv_con[conn];
	if (!data || !maxn)
		return 0;
	if (c->rxoff < c->rxn)
	{
		unsigned n = c->rxn - c->rxoff;
		if (n > maxn)
			n = maxn;
		memcpy(dst, c->rx + c->rxoff, n);
		c->rxoff += n;
		return (int)n;
	}
	c->rxn = 0;
	c->rxoff = 0;
	{
		CNetBuffer *pb = 0;
		int n = tl->Receive(&pb, MSG_DONTWAIT, c->h);

		if (n < 0)
		{
			delete pb;
			c->closed = 1;
			return n;
		}
		if (n == 0)
		{
			delete pb;
			return 0;
		}
		{
			unsigned total = (unsigned)n;
			unsigned copy = total > maxn ? maxn : total;

			memcpy(dst, pb->GetPtr(), copy);
			if (copy < total)
			{
				unsigned rest = total - copy;
				if (rest > sizeof c->rx)
					rest = sizeof c->rx;
				memcpy(c->rx, (const unsigned char *)pb->GetPtr() + copy, rest);
				c->rxn = rest;
				c->rxoff = 0;
			}
			out = copy;
		}
		delete pb;
	}
	return (int)out;
}

/* True when a negative mmb_net_srv_recv() result is an orderly peer FIN (the
 * normal end of an FTP STOR), not a reset or timeout. */
int mmb_net_srv_eof(int err)
{
	return err == -NET_ERROR_NOT_CONNECTED;
}

const char *mmb_net_srv_reason(int err)
{
	return close_text(err);
}

int mmb_net_srv_send(int conn, const void *data, unsigned n)
{
	struct srv_conn *c;
	CTransportLayer *tl = srv_tl();
	u16 mss;
	unsigned chunk;
	int flags, rc;
	CNetBuffer *pb;

	if (!tl || conn < 0 || conn >= SRV_MAX_CONN || !s_srv_con[conn].used)
		return -1;
	c = &s_srv_con[conn];
	if (c->closed)
		return -1;
	if (!data || !n)
		return 0;
	/* MSG_DONTWAIT bypasses CTCPConnection's own TX threshold, so apply the
	 * backpressure here: report "no progress" instead of queueing without
	 * bound when the peer is not reading. */
	if (!tl->GetStatus(c->h).bTxReady)
		return 0;
	mss = tl->GetMSS(c->h);
	if (mss == 0)
		mss = 536;
	/*
	 * CNetBuffer::TCPSend reserves the link/IP/TCP headers in a fixed
	 * FRAME_BUFFER_SIZE frame, so never ask it for more than it can hold even
	 * if a peer advertises an oversized MSS.
	 */
	if (mss > FRAME_BUFFER_SIZE - 128)
		mss = FRAME_BUFFER_SIZE - 128;
	chunk = n > mss ? mss : n;
	flags = MSG_DONTWAIT;
	if (chunk < n)
		flags |= MSG_MORE;
	pb = new CNetBuffer(CNetBuffer::TCPSend, chunk, data);
	if (!pb)
		return -1;
	/*
	 * CTCPConnection::Send() takes ownership of the buffer by queueing it for
	 * transmission (same contract as CSocket::Send). Only free it ourselves
	 * when Send() rejects it; freeing a queued buffer is a double free that
	 * corrupts the TX queue and halts the kernel.
	 */
	rc = tl->Send(pb, flags, c->h);
	if (rc < 0)
	{
		delete pb;
		c->closed = 1;
		return rc;
	}
	return (int)chunk;
}

int mmb_net_srv_closed(int conn)
{
	if (conn < 0 || conn >= SRV_MAX_CONN || !s_srv_con[conn].used)
		return 1;
	return s_srv_con[conn].closed;
}

void mmb_net_srv_close(int conn)
{
	CTransportLayer *tl = srv_tl();

	if (conn < 0 || conn >= SRV_MAX_CONN || !s_srv_con[conn].used)
		return;
	if (tl && s_srv_con[conn].h >= 0)
		tl->Disconnect(s_srv_con[conn].h);
	s_srv_con[conn].used = 0;
	s_srv_con[conn].h = -1;
	s_srv_con[conn].closed = 0;
}

int mmb_net_srv_ip(char *buf, int bufsize)
{
	CNetSubSystem *net = net_sys();
	CNetConfig *cfg;
	const CIPAddress *ip;
	const u8 *b;
	int i, p = 0;

	if (!buf || bufsize < 16)
		return -1;
	buf[0] = 0;
	if (!net)
		return -1;
	cfg = net->GetConfig();
	ip = cfg ? cfg->GetIPAddress() : 0;
	if (!ip || !ip->IsSet() || ip->IsNull())
		return -1;
	b = ip->Get();
	for (i = 0; i < 4; i++)
	{
		unsigned v = b[i];
		char t[4];
		int k = 0;

		if (v >= 100)
			t[k++] = (char)('0' + v / 100);
		if (v >= 10)
			t[k++] = (char)('0' + (v / 10) % 10);
		t[k++] = (char)('0' + v % 10);
		if (p + k + (i < 3 ? 1 : 0) >= bufsize)
			return -1;
		memcpy(buf + p, t, (unsigned)k);
		p += k;
		if (i < 3)
			buf[p++] = '.';
	}
	buf[p] = 0;
	return 0;
}

}

#else /* !MMB_CIRCLE_NET */

extern "C" {

int mmb_net_available(void)
{
	return 0;
}

int mmb_net_gateway_ok(int force)
{
	(void)force;
	return 0;
}

const char *mmb_net_tcp_errmsg(void)
{
	return "Network not available";
}

const char *mmb_net_tcp_close_reason(void)
{
	return "";
}

int mmb_net_tcp_cancelling(void)
{
	return 0;
}

int mmb_net_tcp_begin(const char *host, int port)
{
	(void)host;
	(void)port;
	return -1;
}

int mmb_net_tcp_status(void)
{
	return -1;
}

int mmb_net_tcp_open(const char *host, int port)
{
	(void)host;
	(void)port;
	return -1;
}

int mmb_net_tcp_send(const void *data, unsigned n)
{
	(void)data;
	(void)n;
	return -1;
}

int mmb_net_tcp_recv(void *data, unsigned maxn)
{
	(void)data;
	(void)maxn;
	return 0;
}

int mmb_net_tcp_rx_avail(void)
{
	return 0;
}

int mmb_net_tcp_peer_closed(void)
{
	return 1;
}

void mmb_net_tcp_debug_poll(void)
{
}

void mmb_net_tcp_close(void)
{
}

void mmb_net_yield(void)
{
}

int mmb_net_udp_roundtrip(const char *host, int port,
			  const void *tx, unsigned txlen,
			  void *rx, unsigned rxcap, int timeout_ms)
{
	(void)host;
	(void)port;
	(void)tx;
	(void)txlen;
	(void)rx;
	(void)rxcap;
	(void)timeout_ms;
	return -1;
}

int mmb_net_kind(void)
{
	return MMB_NET_NONE;
}

int mmb_net_open(int kind)
{
	(void)kind;
	return -1;
}

int mmb_net_srv_listen(int port)
{
	(void)port;
	return -1;
}

int mmb_net_srv_port(int lsn)
{
	(void)lsn;
	return 0;
}

void mmb_net_srv_listen_close(int lsn)
{
	(void)lsn;
}

int mmb_net_srv_accept(int lsn)
{
	(void)lsn;
	return -1;
}

int mmb_net_srv_recv(int conn, void *data, unsigned maxn)
{
	(void)conn;
	(void)data;
	(void)maxn;
	return -1;
}

int mmb_net_srv_eof(int err)
{
	(void)err;
	return 0;
}

const char *mmb_net_srv_reason(int err)
{
	(void)err;
	return "Network not available";
}

int mmb_net_srv_send(int conn, const void *data, unsigned n)
{
	(void)conn;
	(void)data;
	(void)n;
	return -1;
}

int mmb_net_srv_closed(int conn)
{
	(void)conn;
	return 1;
}

void mmb_net_srv_close(int conn)
{
	(void)conn;
}

int mmb_net_srv_ip(char *buf, int bufsize)
{
	(void)buf;
	(void)bufsize;
	return -1;
}

}

#endif

/*
 * Without a vendored TLS stack (TLS=0 build) the WEB command family still
 * needs these symbols: report the platform limitation instead of failing to
 * build. With MMB_CIRCLE_TLS they live in console/net_tls.cpp.
 */
#ifndef MMB_CIRCLE_TLS
extern "C" {

int mmb_net_tls_available(void) { return 0; }
void mmb_net_tls_close(void) {}
int mmb_net_tls_set_ca_pem(const char *pem, int len)
{
	(void)pem;
	(void)len;
	return -1;
}
void mmb_net_tls_set_verify(int verify) { (void)verify; }
int mmb_net_tls_open(const char *host, int port, int timeout_ms)
{
	(void)host;
	(void)port;
	(void)timeout_ms;
	return -1;
}
int mmb_net_tls_send(const void *data, unsigned n)
{
	(void)data;
	(void)n;
	return -1;
}
int mmb_net_tls_recv(void *data, unsigned maxn)
{
	(void)data;
	(void)maxn;
	return -1;
}
int mmb_net_tls_rx_avail(void) { return 0; }
int mmb_net_tls_peer_closed(void) { return 1; }
const char *mmb_net_tls_errmsg(void) { return "TLS unavailable"; }

}
#endif /* !MMB_CIRCLE_TLS */
