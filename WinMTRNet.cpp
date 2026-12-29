//*****************************************************************************
// FILE:            WinMTRNet.cpp
//
// DESCRIPTION:     Network core for the MTR trace. The legacy ICMP.DLL
//                  interface has been replaced with the documented IP
//                  Helper API, which also brings IPv6 support:
//                  - IPv4 echo requests go through IcmpSendEcho2
//                  - IPv6 echo requests go through Icmp6SendEcho2
//                  - reverse DNS uses GetNameInfoW (both families)
//                  - address formatting uses InetNtopW
//*****************************************************************************

#include "WinMTRGlobal.h"
#include "WinMTRNet.h"
#include "WinMTRDialog.h"
#include <iostream>
#include <sstream>

#ifdef _DEBUG
#define TRACE_MSG(msg)										\
	{														\
	std::wostringstream dbg_msg(std::wostringstream::out);	\
	dbg_msg << msg << std::endl;							\
	OutputDebugString(dbg_msg.str().c_str());				\
	}
#else
#define TRACE_MSG(msg)
#endif

#define MAX_HOPS				30

struct trace_thread {
	sockaddr_storage	address;
	int					address_len;
	WinMTRNet			*winmtr;
	int					ttl;
};

struct dns_resolver_thread {
	int			index;
	WinMTRNet	*winmtr;
};

void TraceThread(void *p);
void DnsResolverThread(void *p);

static bool SameAddress(const sockaddr_storage *a, const sockaddr_storage *b);
static bool IsZeroAddress(const sockaddr_storage *a);

WinMTRNet::WinMTRNet(WinMTRDialog *wp) {

	ghMutex = CreateMutex(NULL, FALSE, NULL);
	tracing=false;
	initialized = false;
	wmtrdlg = wp;
	memset(&last_remote_addr, 0, sizeof(last_remote_addr));
	last_remote_len = 0;
	memset(&v6_source, 0, sizeof(v6_source));
	WSADATA wsaData;

    if( WSAStartup(MAKEWORD(2, 2), &wsaData) ) {
        AfxMessageBox(_T("Failed initializing windows sockets library!"));
		return;
    }

	ResetHops();

	initialized = true;
	return;
}

WinMTRNet::~WinMTRNet()
{
	if(initialized) {
		// Shut down...
		WSACleanup();

		CloseHandle(ghMutex);
	}
}

void WinMTRNet::ResetHops()
{
	for(int i = 0; i < MaxHost;i++) {
		memset(&host[i].addr, 0, sizeof(host[i].addr));
		host[i].addrlen = 0;
		host[i].xmit = 0;
		host[i].returned = 0;
		host[i].total = 0;
		host[i].last = 0;
		// INT_MAX marks "no reply recorded yet" so that SetBest can pick up
		// the first reply even when the very first packet was lost (the old
		// xmit==1 probe missed that case and best stayed 0 forever).
		host[i].best = INT_MAX;
		host[i].worst = 0;
		memset(host[i].name,0,sizeof(host[i].name));
	}
}

//*****************************************************************************
// WinMTRNet::DetermineV6Source
//
// Icmp6SendEcho2 wants the local IPv6 source address to send from. A UDP
// connect() to the destination makes the stack pick the route (and thus
// the source) without sending any packet; getsockname then reveals it.
//*****************************************************************************
bool WinMTRNet::DetermineV6Source(const sockaddr_in6 *dest, sockaddr_in6 *src)
{
	memset(src, 0, sizeof(*src));
	src->sin6_family = AF_INET6;

	SOCKET s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET)
		return false;

	bool ok = false;
	if (connect(s, (const SOCKADDR *)dest, sizeof(*dest)) == 0) {
		sockaddr_in6 local;
		int locallen = sizeof(local);
		if (getsockname(s, (SOCKADDR *)&local, &locallen) == 0) {
			*src = local;
			src->sin6_family = AF_INET6;
			src->sin6_port = 0;
			ok = true;
		}
	}
	closesocket(s);
	return ok;
}

void WinMTRNet::DoTrace(const sockaddr_storage &address, int address_len)
{
	HANDLE hThreads[MAX_HOPS];
	tracing = true;

	ResetHops();

	last_remote_addr = address;
	last_remote_len = address_len;

	if (address.ss_family == AF_INET) {
		// probe that the IPv4 echo API is available
		HANDLE probe = IcmpCreateFile();
		if (probe == INVALID_HANDLE_VALUE) {
			tracing = false;
			return;
		}
		IcmpCloseHandle(probe);
	} else if (address.ss_family == AF_INET6) {
		// probe that the IPv6 echo API is available
		HANDLE probe = Icmp6CreateFile();
		if (probe == INVALID_HANDLE_VALUE) {
			tracing = false;
			return;
		}
		IcmpCloseHandle(probe);
		// Find the local source address the OS would use for this target;
		// fall back to the unspecified address if the probe fails.
		if (!DetermineV6Source((const sockaddr_in6 *)&address, &v6_source)) {
			memset(&v6_source, 0, sizeof(v6_source));
			v6_source.sin6_family = AF_INET6;
		}
	} else {
		tracing = false;
		return;
	}

	// one thread per TTL value. Each thread owns its private ICMP handle:
	// iphlpapi does not isolate concurrent IcmpSendEcho2 calls made on one
	// shared handle, and replies get cross-delivered between them (the
	// legacy ICMP.DLL tolerated this pattern, the replacement does not).
	for(int i = 0; i < MAX_HOPS; i++) {
		trace_thread *current = new trace_thread;
		current->address = address;
		current->address_len = address_len;
		current->winmtr = this;
		current->ttl = i + 1;
		hThreads[i] = (HANDLE)_beginthread(TraceThread, 0 , current);
	}

	WaitForMultipleObjects(MAX_HOPS, hThreads, TRUE, INFINITE);
}

void WinMTRNet::StopTrace()
{
	tracing = false;
}

void TraceThread(void *p)
{
	trace_thread* current = (trace_thread*)p;
	WinMTRNet *wmtrnet = current->winmtr;
	TRACE_MSG(_T("Thread with TTL=") << current->ttl << _T(" started."));

	// Private ICMP handle for this thread: concurrent IcmpSendEcho2 calls
	// on a shared handle cross-deliver each other's replies.
	HANDLE hICMP = (current->address.ss_family == AF_INET)
		? IcmpCreateFile() : Icmp6CreateFile();
	if (hICMP == INVALID_HANDLE_VALUE) {
		delete current;
		_endthread();
	}

	char			achReqData[8192];
	int				nDataLen							= wmtrnet->wmtrdlg->pingsize;
	// v4: reply struct + payload + 8 bytes for ICMP errors (per MSDN)
	char			achRepData4[sizeof(ICMP_ECHO_REPLY) + 8192 + 8];
	// v6: additionally reserve space for the IO_STATUS_BLOCK
	char			achRepData6[sizeof(ICMPV6_ECHO_REPLY) + 8192 + 8 + 24];

    IP_OPTION_INFORMATION stIPInfo;

    /*
     * Init IP option information structure
     */
    ZeroMemory(&stIPInfo, sizeof(stIPInfo));
    stIPInfo.Ttl			= (UCHAR)current->ttl;
    stIPInfo.Tos			= 0;
    stIPInfo.Flags			= IP_FLAG_DF;
    stIPInfo.OptionsSize	= 0;
    stIPInfo.OptionsData	= NULL;

    // Defense in depth: pingsize is clamped at every entry point, but never
    // let it grow past the request buffer even if it somehow does.
    if (nDataLen < 0) nDataLen = 0;
    if (nDataLen > (int)sizeof(achReqData)) nDataLen = (int)sizeof(achReqData);

    for (int i=0; i<nDataLen; i++) achReqData[i] = 32; //whitespaces

    while(wmtrnet->tracing) {

		// Check if the current thread should be closed
		if( current->ttl > wmtrnet->GetMax() ) break;

		// NOTE: some servers does not respond back everytime, if TTL expires in transit; e.g. :
		// ping -n 20 -w 5000 -l 64 -i 7 www.chinapost.com.tw  -> less that half of the replies are coming back from 219.80.240.93
		// but if we are pinging ping -n 20 -w 5000 -l 64 219.80.240.93  we have 0% loss
		// A resolution would be:
		// - as soon as we get a hop, we start pinging directly that hop, with a greater TTL
		// - a drawback would be that, some servers are configured to reply for TTL transit expire, but not to ping requests, so,
		// for these servers we'll have 100% loss
		DWORD period_ms = (DWORD)(wmtrnet->wmtrdlg->interval * 1000.0);
		DWORD started = GetTickCount();

		DWORD dwReplyCount = 0;
		ULONG replyStatus = 0;
		ULONG replyRtt = 0;
		sockaddr_storage reply_addr;
		int reply_len = 0;
		memset(&reply_addr, 0, sizeof(reply_addr));

		if (current->address.ss_family == AF_INET) {
			const sockaddr_in *dst = (const sockaddr_in *)&current->address;
			dwReplyCount = IcmpSendEcho2(hICMP, NULL, NULL, NULL,
							dst->sin_addr.s_addr,
							achReqData, (WORD)nDataLen, &stIPInfo,
							achRepData4, sizeof(achRepData4), ECHO_REPLY_TIMEOUT);
			if (dwReplyCount != 0) {
				PICMP_ECHO_REPLY reply = (PICMP_ECHO_REPLY)achRepData4;
				replyStatus = reply->Status;
				replyRtt = reply->RoundTripTime;
				sockaddr_in *a4 = (sockaddr_in *)&reply_addr;
				a4->sin_family = AF_INET;
				a4->sin_addr.s_addr = reply->Address;
				reply_len = sizeof(sockaddr_in);
			}
		} else {
			sockaddr_in6 source = wmtrnet->v6_source;
			dwReplyCount = Icmp6SendEcho2(hICMP, NULL, NULL, NULL,
							&source, (sockaddr_in6 *)&current->address,
							achReqData, (WORD)nDataLen, &stIPInfo,
							achRepData6, sizeof(achRepData6), ECHO_REPLY_TIMEOUT);
			if (dwReplyCount != 0) {
				// The reply address is an IPV6_ADDRESS_EX; convert it field
				// by field into a sockaddr_in6.
				PICMPV6_ECHO_REPLY reply = (PICMPV6_ECHO_REPLY)achRepData6;
				replyStatus = reply->Status;
				replyRtt = reply->RoundTripTime;
				sockaddr_in6 *a6 = (sockaddr_in6 *)&reply_addr;
				a6->sin6_family = AF_INET6;
				a6->sin6_port = 0;
				a6->sin6_flowinfo = 0;
				memcpy(&a6->sin6_addr, reply->Address.sin6_addr, sizeof(a6->sin6_addr));
				a6->sin6_scope_id = reply->Address.sin6_scope_id;
				reply_len = sizeof(sockaddr_in6);
			}
		}

		wmtrnet->AddXmit(current->ttl - 1);
		if (dwReplyCount != 0) {
			TRACE_MSG(_T("TTL ") << current->ttl << _T(" Status ") << replyStatus << _T(" Reply count ") << dwReplyCount);

			switch(replyStatus) {
				case IP_SUCCESS:
				case IP_TTL_EXPIRED_TRANSIT:
					wmtrnet->SetLast(current->ttl - 1, (int)replyRtt);
					wmtrnet->SetBest(current->ttl - 1, (int)replyRtt);
					wmtrnet->SetWorst(current->ttl - 1, (int)replyRtt);
					wmtrnet->AddReturned(current->ttl - 1);
					wmtrnet->SetAddress(current->ttl - 1, &reply_addr, reply_len);
				break;
				// Status texts are informational: they must not clobber a
				// hostname already resolved for this hop, so they go in only
				// while the name slot is still empty.
				case IP_BUF_TOO_SMALL:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Reply buffer too small."));
				break;
				case IP_DEST_NET_UNREACHABLE:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Destination network unreachable."));
				break;
				case IP_DEST_HOST_UNREACHABLE:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Destination host unreachable."));
				break;
				case IP_DEST_PROT_UNREACHABLE:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Destination protocol unreachable."));
				break;
				case IP_DEST_PORT_UNREACHABLE:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Destination port unreachable."));
				break;
				case IP_NO_RESOURCES:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Insufficient IP resources were available."));
				break;
				case IP_BAD_OPTION:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Bad IP option was specified."));
				break;
				case IP_HW_ERROR:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Hardware error occurred."));
				break;
				case IP_PACKET_TOO_BIG:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Packet was too big."));
				break;
				case IP_REQ_TIMED_OUT:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Request timed out."));
				break;
				case IP_BAD_REQ:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Bad request."));
				break;
				case IP_BAD_ROUTE:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Bad route."));
				break;
				case IP_TTL_EXPIRED_REASSEM:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("The time to live expired during fragment reassembly."));
				break;
				case IP_PARAM_PROBLEM:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Parameter problem."));
				break;
				case IP_SOURCE_QUENCH:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Datagrams are arriving too fast to be processed and datagrams may have been discarded."));
				break;
				case IP_OPTION_TOO_BIG:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("An IP option was too big."));
				break;
				case IP_BAD_DESTINATION:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("Bad destination."));
				break;
				case IP_GENERAL_FAILURE:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("General failure."));
				break;
				default:
					wmtrnet->SetNameIfEmpty(current->ttl - 1, _T("General failure."));
			}
		}

		// Pace every cycle by the elapsed wall time, not just by the RTT of
		// successful replies: a hop whose requests time out must not get a
		// higher sending rate than the rest of the trace.
		{
			DWORD elapsed = GetTickCount() - started;
			if (elapsed < period_ms)
				Sleep(period_ms - elapsed);
		}

    } /* end ping loop */

	TRACE_MSG(_T("Thread with TTL=") << current->ttl << _T(" stopped."));

	IcmpCloseHandle(hICMP);
	delete current;
	_endthread();
}

//*****************************************************************************
// WinMTRNet::GetAddress
//
// Copies the hop address into *out. Returns false when the hop has not
// answered yet (or the index is out of range).
//*****************************************************************************
bool WinMTRNet::GetAddress(int at, sockaddr_storage *out, int *out_len)
{
	if(at < 0 || at >= MaxHost || out == NULL) return false;
	WaitForSingleObject(ghMutex, INFINITE);
	if (IsZeroAddress(&host[at].addr)) {
		ReleaseMutex(ghMutex);
		return false;
	}
	*out = host[at].addr;
	if (out_len != NULL) *out_len = host[at].addrlen;
	ReleaseMutex(ghMutex);
	return true;
}

//*****************************************************************************
// WinMTRNet::GetName
//
// Returns the resolved host name, or the address in textual form when no
// name is available. n must hold at least 255 TCHARs.
//*****************************************************************************
int WinMTRNet::GetName(int at, TCHAR *n)
{
	if(at < 0 || at >= MaxHost || n == NULL) return -1;
	WaitForSingleObject(ghMutex, INFINITE);
	if(host[at].name[0] == _T('\0')) {
		if(!IsZeroAddress(&host[at].addr)) {
			const void *paddr = (host[at].addr.ss_family == AF_INET)
				? (const void *)&((sockaddr_in *)&host[at].addr)->sin_addr
				: (const void *)&((sockaddr_in6 *)&host[at].addr)->sin6_addr;
			WCHAR ipbuf[64];
			if(InetNtopW(host[at].addr.ss_family, (PVOID)paddr, ipbuf, 64) != NULL)
				_stprintf(n, _T("%s"), ipbuf);
			else
				n[0] = _T('\0');
		} else {
			n[0] = _T('\0');
		}
	} else {
		_tcscpy(n, host[at].name);
	}
	ReleaseMutex(ghMutex);
	return 0;
}

int WinMTRNet::GetBest(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = (host[at].best == INT_MAX) ? 0 : host[at].best;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetWorst(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].worst;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetAvg(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].returned == 0 ? 0 : host[at].total / host[at].returned;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetPercent(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	// Round the loss ratio instead of truncating twice: 2/3 lost is 67%,
	// not 66% or 34% depending on the division order.
	int ret = (host[at].xmit == 0) ? 0 : (int)(((host[at].xmit - host[at].returned) * 100.0 / host[at].xmit) + 0.5);
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetLast(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].last;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetReturned(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].returned;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetXmit(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].xmit;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetMax()
{
	WaitForSingleObject(ghMutex, INFINITE);
	int max = MAX_HOPS;

	// first match: traced address responds on ping requests, and the address is in the hosts list
	for(int i = 0; i < MAX_HOPS; i++) {
		if(SameAddress(&host[i].addr, &last_remote_addr)) {
			max = i + 1;
			break;
		}
	}

	// second match:  traced address doesn't respond on ping requests
	if(max == MAX_HOPS) {
		while((max > 1) && !IsZeroAddress(&host[max - 1].addr)
				&& SameAddress(&host[max - 1].addr, &host[max - 2].addr)) max--;
	}

	ReleaseMutex(ghMutex);
	return max;
}

void WinMTRNet::SetAddress(int at, const sockaddr_storage *addr, int len)
{
	if(at < 0 || at >= MaxHost || addr == NULL) return;
	WaitForSingleObject(ghMutex, INFINITE);
	if(IsZeroAddress(&host[at].addr) && !IsZeroAddress(addr)) {
		TRACE_MSG(_T("Start DnsResolverThread for new hop address."));
		host[at].addr = *addr;
		host[at].addrlen = len;
		dns_resolver_thread *dnt = new dns_resolver_thread;
		dnt->index = at;
		dnt->winmtr = this;
		if(wmtrdlg->useDNS) _beginthread(DnsResolverThread, 0, dnt);
		else delete dnt;	// no resolver thread will free it
	}

	ReleaseMutex(ghMutex);
}

void WinMTRNet::SetName(int at, const TCHAR *n)
{
	if(at < 0 || at >= MaxHost || n == NULL) return;
	WaitForSingleObject(ghMutex, INFINITE);
	// n can come straight from a reverse-DNS lookup (a PTR record under an
	// attacker's control), so it must never be copied unbounded.
	_tcsncpy(host[at].name, n, sizeof(host[at].name)/sizeof(TCHAR) - 1);
	host[at].name[sizeof(host[at].name)/sizeof(TCHAR) - 1] = _T('\0');
	ReleaseMutex(ghMutex);
}

void WinMTRNet::SetNameIfEmpty(int at, const TCHAR *n)
{
	if(at < 0 || at >= MaxHost || n == NULL) return;
	WaitForSingleObject(ghMutex, INFINITE);
	if(host[at].name[0] == _T('\0')) {
		_tcsncpy(host[at].name, n, sizeof(host[at].name)/sizeof(TCHAR) - 1);
		host[at].name[sizeof(host[at].name)/sizeof(TCHAR) - 1] = _T('\0');
	}
	ReleaseMutex(ghMutex);
}

void WinMTRNet::SetBest(int at, int current)
{
	if(at < 0 || at >= MaxHost) return;
	WaitForSingleObject(ghMutex, INFINITE);
	if(host[at].best > current) {
		host[at].best = current;
	}
	if(host[at].worst < current) {
		host[at].worst = current;
	}

	ReleaseMutex(ghMutex);
}

void WinMTRNet::SetWorst(int at, int current)
{
	if(at < 0 || at >= MaxHost) return;
	WaitForSingleObject(ghMutex, INFINITE);
	ReleaseMutex(ghMutex);
}

void WinMTRNet::SetLast(int at, int last)
{
	if(at < 0 || at >= MaxHost) return;
	WaitForSingleObject(ghMutex, INFINITE);
	host[at].last = last;
	host[at].total += last;
	ReleaseMutex(ghMutex);
}

void WinMTRNet::AddReturned(int at)
{
	if(at < 0 || at >= MaxHost) return;
	WaitForSingleObject(ghMutex, INFINITE);
	host[at].returned++;
	ReleaseMutex(ghMutex);
}

void WinMTRNet::AddXmit(int at)
{
	if(at < 0 || at >= MaxHost) return;
	WaitForSingleObject(ghMutex, INFINITE);
	host[at].xmit++;
	ReleaseMutex(ghMutex);
}

//*****************************************************************************
// DnsResolverThread
//
// Resolves one hop address to a host name with GetNameInfoW (works for
// IPv4 and IPv6) and falls back to the textual address on failure.
//*****************************************************************************
void DnsResolverThread(void *p)
{
	TRACE_MSG(_T("DNS resolver thread started."));
	dns_resolver_thread *dnt = (dns_resolver_thread*)p;
	WinMTRNet* wn = dnt->winmtr;

	sockaddr_storage ss;
	int len = 0;
	if (wn->GetAddress(dnt->index, &ss, &len) && len > 0) {
		WCHAR namebuf[NI_MAXHOST];
		if (GetNameInfoW((const SOCKADDR *)&ss, len, namebuf, NI_MAXHOST, NULL, 0, 0) == 0) {
			wn->SetName(dnt->index, CString(namebuf));
		} else {
			const void *paddr = (ss.ss_family == AF_INET)
				? (const void *)&((sockaddr_in *)&ss)->sin_addr
				: (const void *)&((sockaddr_in6 *)&ss)->sin6_addr;
			WCHAR ipbuf[64];
			if (InetNtopW(ss.ss_family, (PVOID)paddr, ipbuf, 64) != NULL)
				wn->SetName(dnt->index, CString(ipbuf));
		}
	}

	delete dnt;
	TRACE_MSG(_T("DNS resolver thread stopped."));
	_endthread();
}

//*****************************************************************************
// Address comparison helpers
//*****************************************************************************

static bool SameAddress(const sockaddr_storage *a, const sockaddr_storage *b)
{
	if (a->ss_family != b->ss_family) return false;
	if (a->ss_family == AF_INET) {
		return memcmp(&((const sockaddr_in *)a)->sin_addr,
		              &((const sockaddr_in *)b)->sin_addr, 4) == 0;
	}
	if (a->ss_family == AF_INET6) {
		return memcmp(&((const sockaddr_in6 *)a)->sin6_addr,
		              &((const sockaddr_in6 *)b)->sin6_addr, 16) == 0;
	}
	return false;
}

static bool IsZeroAddress(const sockaddr_storage *a)
{
	if (a->ss_family == AF_INET) {
		return ((const sockaddr_in *)a)->sin_addr.s_addr == 0;
	}
	if (a->ss_family == AF_INET6) {
		const sockaddr_in6 *a6 = (const sockaddr_in6 *)a;
		return memcmp(&a6->sin6_addr, &in6addr_any, sizeof(in6_addr)) == 0;
	}
	return true;	// treat anything unknown as empty
}
