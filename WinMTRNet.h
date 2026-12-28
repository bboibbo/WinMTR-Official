//*****************************************************************************
// FILE:            WinMTRNet.h
//
// DESCRIPTION:     Network core for the MTR trace. Uses the documented
//                  IP Helper API (IcmpSendEcho2 / Icmp6SendEcho2) instead
//                  of the legacy ICMP.DLL, and stores hop addresses as
//                  sockaddr_storage so IPv4 and IPv6 both fit.
//
// NOTES:           The iphlpapi headers must be included after winsock2
//                  (pulled in through WinMTRGlobal.h / afxsock.h).
//*****************************************************************************

#ifndef WINMTRNET_H_
#define WINMTRNET_H_

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

#define ECHO_REPLY_TIMEOUT 5000

class WinMTRDialog;

struct s_nethost {
  sockaddr_storage	addr;		// hop address (sockaddr_in / sockaddr_in6)
  int				addrlen;	// sizeof(sockaddr_in) or sizeof(sockaddr_in6)
  int				xmit;		// number of PING packets sent
  int				returned;	// number of ICMP echo replies received
  unsigned long	total;		// total time
  int				last;			// last time
  int				best;			// best time (INT_MAX = no reply yet)
  int				worst;			// worst time
  TCHAR				name[255];
};

//*****************************************************************************
// CLASS:  WinMTRNet
//
//*****************************************************************************

class WinMTRNet {

public:

	WinMTRNet(WinMTRDialog *wp);
	~WinMTRNet();
	void	DoTrace(const sockaddr_storage &address, int address_len);
	void	ResetHops();
	void	StopTrace();

	bool	GetAddress(int at, sockaddr_storage *out, int *out_len);
	int		GetName(int at, TCHAR *n);
	int		GetBest(int at);
	int		GetWorst(int at);
	int		GetAvg(int at);
	int		GetPercent(int at);
	int		GetLast(int at);
	int		GetReturned(int at);
	int		GetXmit(int at);
	int		GetMax();

	void	SetAddress(int at, const sockaddr_storage *addr, int len);
	void	SetName(int at, const TCHAR *n);
	void	SetNameIfEmpty(int at, const TCHAR *n);
	void	SetBest(int at, int current);
	void	SetWorst(int at, int current);
	void	SetLast(int at, int last);
	void	AddReturned(int at);
	void	AddXmit(int at);

	WinMTRDialog		*wmtrdlg;
	bool				tracing;
	bool				initialized;
	HANDLE				hICMP;				// per-trace, created in DoTrace
	sockaddr_storage	last_remote_addr;	// traced target address
	int					last_remote_len;
	sockaddr_in6		v6_source;			// source address for Icmp6SendEcho2

private:
	bool	DetermineV6Source(const sockaddr_in6 *dest, sockaddr_in6 *src);

    struct s_nethost	host[MaxHost];
	HANDLE				ghMutex;
};

#endif	// ifndef WINMTRNET_H_
