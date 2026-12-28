//*****************************************************************************
// FILE:            WinMTRNet.cpp
//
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

#define IPFLAG_DONT_FRAGMENT	0x02
#define MAX_HOPS				30

struct trace_thread {
	int			address;
	WinMTRNet	*winmtr;
	int			ttl;
};

struct dns_resolver_thread {
	int			index;
	WinMTRNet	*winmtr;
};

void TraceThread(void *p);
void DnsResolverThread(void *p);

WinMTRNet::WinMTRNet(WinMTRDialog *wp) {
	
	ghMutex = CreateMutex(NULL, FALSE, NULL);
	tracing=false;
	initialized = false;
	wmtrdlg = wp;
	WSADATA wsaData;

    if( WSAStartup(MAKEWORD(2, 2), &wsaData) ) {
        AfxMessageBox(_T("Failed initializing windows sockets library!"));
		return;
    }

    hICMP_DLL =  LoadLibrary(_T("ICMP.DLL"));
    if (hICMP_DLL == 0) {
        AfxMessageBox(_T("Failed: Unable to locate ICMP.DLL!"));
        return;
    }

    /* 
     * Get pointers to ICMP.DLL functions
     */
    lpfnIcmpCreateFile  = (LPFNICMPCREATEFILE)GetProcAddress(hICMP_DLL,"IcmpCreateFile");
    lpfnIcmpCloseHandle = (LPFNICMPCLOSEHANDLE)GetProcAddress(hICMP_DLL,"IcmpCloseHandle");
    lpfnIcmpSendEcho    = (LPFNICMPSENDECHO)GetProcAddress(hICMP_DLL,"IcmpSendEcho");
    if ((!lpfnIcmpCreateFile) || (!lpfnIcmpCloseHandle) || (!lpfnIcmpSendEcho)) {
        AfxMessageBox(_T("Wrong ICMP.DLL system library !"));
        return;
    }

    /*
     * IcmpCreateFile() - Open the ping service
     */
    hICMP = (HANDLE) lpfnIcmpCreateFile();
    if (hICMP == INVALID_HANDLE_VALUE) {
        AfxMessageBox(_T("Error in ICMP.DLL !"));
        return;
    }

	ResetHops();

	initialized = true;
	return;
}

WinMTRNet::~WinMTRNet()
{
	if(initialized) {
		/*
		 * IcmpCloseHandle - Close the ICMP handle
		 */
		lpfnIcmpCloseHandle(hICMP);

		// Shut down...
		FreeLibrary(hICMP_DLL);

		WSACleanup();
	
		CloseHandle(ghMutex);
	}
}

void WinMTRNet::ResetHops()
{
	for(int i = 0; i < MaxHost;i++) {
		host[i].addr = 0;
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

void WinMTRNet::DoTrace(int address)
{
	HANDLE hThreads[MAX_HOPS];
	tracing = true;

	ResetHops();

	last_remote_addr = address;

	// one thread per TTL value
	for(int i = 0; i < MAX_HOPS; i++) {
		trace_thread *current = new trace_thread;
		current->address = address;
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
	TRACE_MSG(_T("Threaad with TTL=") << current->ttl << " started.");

    IPINFO			stIPInfo, *lpstIPInfo;
    DWORD			dwReplyCount;
	char			achReqData[8192];
	int				nDataLen									= wmtrnet->wmtrdlg->pingsize;
	char			achRepData[sizeof(ICMPECHO) + 8192];


    /*
     * Init IPInfo structure
     */
    lpstIPInfo				= &stIPInfo;
    stIPInfo.Ttl			= current->ttl;
    stIPInfo.Tos			= 0;
    stIPInfo.Flags			= IPFLAG_DONT_FRAGMENT;
    stIPInfo.OptionsSize	= 0;
    stIPInfo.OptionsData	= NULL;

    // Defense in depth: pingsize is clamped at every entry point, but never
    // let it grow past the request buffer even if it somehow does.
    if (nDataLen < 0) nDataLen = 0;
    if (nDataLen > (int)sizeof(achReqData)) nDataLen = (int)sizeof(achReqData);

    for (int i=0; i<nDataLen; i++) achReqData[i] = 32; //whitespaces

    while(wmtrnet->tracing) {

		// For some strange reason, ICMP API is not filling the TTL for icmp echo reply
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

		dwReplyCount = wmtrnet->lpfnIcmpSendEcho(wmtrnet->hICMP, current->address, achReqData, nDataLen, lpstIPInfo, achRepData, sizeof(achRepData), ECHO_REPLY_TIMEOUT);

		PICMPECHO icmp_echo_reply = (PICMPECHO)achRepData;

		wmtrnet->AddXmit(current->ttl - 1);
		if (dwReplyCount != 0) {
			TRACE_MSG(_T("TTL ") << current->ttl << _T(" reply TTL ") << icmp_echo_reply->Options.Ttl << _T(" Status ") << icmp_echo_reply->Status << _T(" Reply count ") << dwReplyCount);

			switch(icmp_echo_reply->Status) {
				case IP_SUCCESS:
				case IP_TTL_EXPIRED_TRANSIT:
					wmtrnet->SetLast(current->ttl - 1, icmp_echo_reply->RoundTripTime);
					wmtrnet->SetBest(current->ttl - 1, icmp_echo_reply->RoundTripTime);
					wmtrnet->SetWorst(current->ttl - 1, icmp_echo_reply->RoundTripTime);
					wmtrnet->AddReturned(current->ttl - 1);
					wmtrnet->SetAddr(current->ttl - 1, icmp_echo_reply->Address);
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

	TRACE_MSG(_T("Thread with TTL=") << current->ttl << " stopped.");

	delete current;
	_endthread();
}

int WinMTRNet::GetAddr(int at)
{
	if(at < 0 || at >= MaxHost) return 0;
	WaitForSingleObject(ghMutex, INFINITE);
	int addr = ntohl(host[at].addr);
	ReleaseMutex(ghMutex);
	return addr;
}

int WinMTRNet::GetName(int at, TCHAR *n)
{
	if(at < 0 || at >= MaxHost || n == NULL) return -1;
	WaitForSingleObject(ghMutex, INFINITE);
	if(host[at].name[0] == _T('\0')) {
		int addr = GetAddr(at);
		_stprintf (	n, _T("%d.%d.%d.%d"),
							(addr >> 24) & 0xff,
							(addr >> 16) & 0xff,
							(addr >> 8) & 0xff,
							addr & 0xff
		);
		if(addr==0)
			_tcscpy(n,_T(""));
	} else {
		_tcscpy(n, host[at].name);
	}
	ReleaseMutex(ghMutex);
	return 0;
}

int WinMTRNet::GetBest(int at)
{
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = (host[at].best == INT_MAX) ? 0 : host[at].best;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetWorst(int at)
{
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].worst;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetAvg(int at)
{
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].returned == 0 ? 0 : host[at].total / host[at].returned;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetPercent(int at)
{
	WaitForSingleObject(ghMutex, INFINITE);
	// Round the loss ratio instead of truncating twice: 2/3 lost is 67%,
	// not 66% or 34% depending on the division order.
	int ret = (host[at].xmit == 0) ? 0 : (int)(((host[at].xmit - host[at].returned) * 100.0 / host[at].xmit) + 0.5);
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetLast(int at)
{
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].last;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetReturned(int at)
{ 
	WaitForSingleObject(ghMutex, INFINITE);
	int ret = host[at].returned;
	ReleaseMutex(ghMutex);
	return ret;
}

int WinMTRNet::GetXmit(int at)
{ 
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
		if(host[i].addr == last_remote_addr) {
			max = i + 1;
			break;
		}
	}

	// second match:  traced address doesn't responds on ping requests
	if(max == MAX_HOPS) {
		while((max > 1) && (host[max - 1].addr == host[max - 2].addr) && (host[max - 1].addr != 0) ) max--;
	}

	ReleaseMutex(ghMutex);
	return max;
}

void WinMTRNet::SetAddr(int at, __int32 addr)
{
	if(at < 0 || at >= MaxHost) return;
	WaitForSingleObject(ghMutex, INFINITE);
	if(host[at].addr == 0 && addr != 0) {
		TRACE_MSG(_T("Start DnsResolverThread for new address ") << addr << _T(". Old addr value was ") << host[at].addr);
		host[at].addr = addr;
		dns_resolver_thread *dnt = new dns_resolver_thread;
		dnt->index = at;
		dnt->winmtr = this;
		if(wmtrdlg->useDNS) _beginthread(DnsResolverThread, 0, dnt);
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

void DnsResolverThread(void *p)
{
	TRACE_MSG(_T("DNS resolver thread started."));
	dns_resolver_thread *dnt = (dns_resolver_thread*)p;
	WinMTRNet* wn = dnt->winmtr;

	struct hostent *phent ;

	TCHAR buf[100];
	int addr = wn->GetAddr(dnt->index);
	_stprintf (buf, _T("%d.%d.%d.%d"), (addr >> 24) & 0xff, (addr >> 16) & 0xff, (addr >> 8) & 0xff, addr & 0xff);

	int haddr = htonl(addr);
	phent = gethostbyaddr( (const char*)&haddr, sizeof(int), AF_INET);

	if(phent) {
		wn->SetName(dnt->index, CString(phent->h_name));
	} else {
		wn->SetName(dnt->index, buf);
	}

	delete dnt;
	TRACE_MSG(_T("DNS resolver thread stopped."));
	_endthread();
}
