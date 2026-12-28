//*****************************************************************************
// FILE:            WinMTRMain.cpp
//
//
// HISTORY:
//
//
//    -- versions 0.8
//
// - 01.18.2002 - Store LRU hosts in registry (v0.8)
// - 05.08.2001 - Replace edit box with combo box which hold last entered hostnames.
//				  Fixed a memory leak which caused program to crash after a long 
//				  time running. (v0.7)
// - 11.27.2000 - Added resizing support and flat buttons. (v0.6) 
// - 11.26.2000 - Added copy data to clipboard and posibility to save data to file as text or HTML.(v0.5) 
// - 08.03.2000 - added double-click on hostname for detailed information (v0.4)
// - 08.02.2000 - fix icmp error codes handling. (v0.3)
// - 08.01.2000 - support for full command-line parameter specification (v0.2) 
// - 07.30.2000 - support for command-line host specification 
//					by Silviu Simen (ssimen@ubisoft.ro) (v0.1b)
// - 07.28.2000 - first release (v0.1)
//*****************************************************************************

#include "WinMTRGlobal.h"
#include "WinMTRMain.h"
#include "WinMTRDialog.h"
#include "WinMTRHelp.h"
#include <algorithm>
#include <iostream>

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

WinMTRMain WinMTR;

//*****************************************************************************
// BEGIN_MESSAGE_MAP
//
// 
//*****************************************************************************
BEGIN_MESSAGE_MAP(WinMTRMain, CWinApp)
	ON_COMMAND(ID_HELP, CWinApp::OnHelp)
END_MESSAGE_MAP()

//*****************************************************************************
// WinMTRMain::WinMTRMain
//
// 
//*****************************************************************************
WinMTRMain::WinMTRMain()
{
}

//*****************************************************************************
// WinMTRMain::InitInstance
//
// 
//*****************************************************************************
BOOL WinMTRMain::InitInstance()
{
	if (!AfxSocketInit())
	{
		AfxMessageBox(IDP_SOCKETS_INIT_FAILED);
		return FALSE;
	}

	AfxEnableControlContainer();
	
#ifdef _AFXDLL
	Enable3dControls();			// Call this when using MFC in a shared DLL
#endif


	WinMTRDialog mtrDialog;
	m_pMainWnd = &mtrDialog;

	if (m_lpCmdLine != NULL && _tcslen(m_lpCmdLine)) {
		// m_lpCmdLine is MFC's own buffer sized exactly to the command line;
		// the parser wants a trailing blank, so work on a padded copy
		// instead of writing past the original.
		size_t len = _tcslen(m_lpCmdLine);
		TCHAR *cmd = new TCHAR[len + 2];
		memcpy(cmd, m_lpCmdLine, (len + 1) * sizeof(TCHAR));
		cmd[len] = _T(' ');
		cmd[len + 1] = _T('\0');
		ParseCommandLineParams(cmd, &mtrDialog);
		delete[] cmd;
	}

	int nResponse = mtrDialog.DoModal();


	return FALSE;
}


//*****************************************************************************
// WinMTRMain::ParseCommandLineParams
//
// 
//*****************************************************************************
void WinMTRMain::ParseCommandLineParams(LPTSTR cmd, WinMTRDialog *wmtrdlg)
{
	TCHAR value[1024];
	tstring host_name = _T("");

	if(GetParamValue(cmd, _T("help"), _T('h'), value)) {
		WinMTRHelp mtrHelp;
		m_pMainWnd = &mtrHelp;
		mtrHelp.DoModal();
		exit(0);
	}

	if(GetHostNameParamValue(cmd, host_name)) {
		wmtrdlg->SetHostName(host_name.c_str());
	}
	if(GetParamValue(cmd, _T("interval"), _T('i'), value)) {
		wmtrdlg->SetInterval((float)_tstof(value));
		wmtrdlg->hasIntervalFromCmdLine = true;
	}
	if(GetParamValue(cmd, _T("size"), _T('s'), value)) {
		wmtrdlg->SetPingSize(_ttoi(value));
		wmtrdlg->hasPingsizeFromCmdLine = true;
	}
	if(GetParamValue(cmd, _T("maxLRU"), _T('m'), value)) {
		wmtrdlg->SetMaxLRU(_ttoi(value));
		wmtrdlg->hasMaxLRUFromCmdLine = true;
	}
	if(GetParamValue(cmd, _T("numeric"), _T('n'), value)) {
		wmtrdlg->SetUseDNS(FALSE);
		wmtrdlg->hasUseDNSFromCmdLine = true;
	}
}

//*****************************************************************************
// WinMTRMain::GetParamValue
//
//
//*****************************************************************************
int WinMTRMain::GetParamValue(LPTSTR cmd, const TCHAR * param, TCHAR sparam, TCHAR *value)
{
	TCHAR *p;

	TCHAR p_long[1024];
	TCHAR p_short[1024];

	_stprintf(p_long,_T("--%s "), param);
	_stprintf(p_short,_T("-%c "), sparam);

	if( (p=(TCHAR*)_tcsstr(cmd, p_long)) ) ;
	else
		p=(TCHAR*)_tcsstr(cmd, p_short);

	if(p == NULL)
		return 0;

	if(_tcscmp(param,_T("numeric"))==0)
		return 1;

	while(*p && *p!=_T(' '))
		p++;
	while(*p==_T(' ')) p++;

	int i = 0;
	while(*p && *p!=_T(' ') && i < 1023)
		value[i++] = *p++;
	value[i]=_T('\0');

	return 1;
}

//*****************************************************************************
// WinMTRMain::GetHostNameParamValue
//
//
//*****************************************************************************
int WinMTRMain::GetHostNameParamValue(LPTSTR cmd, tstring& host_name)
{
// WinMTR -h -i 1 -n google.com
	int size = (int)_tcslen(cmd);
	tstring name = _T("");
	if(size == 0)
		return 0;
	// strip trailing blanks; if the line is all blanks there is no target.
	// size ends up as the trimmed length, so the scan below starts on the
	// last non-blank character (cmd[size-1]).
	while(size > 0 && cmd[size - 1] == _T(' '))
		size--;
	if(size == 0)
		return 0;

	while(size-- && cmd[size] != _T(' ') && (cmd[size] != _T('-') || size == 0 || cmd[size - 1] != _T(' '))) {
		name = tstring(1, cmd[size]) + name;
	}

	if(size == -1) {
		if(name.length() == 0) {
			return 0;
		} else {
			host_name = name;
			return 1;
		}
	}
	if(size > 0 && cmd[size] == _T('-') && cmd[size - 1] == _T(' ')) {
		// no target specified
		return 0;
	}

	tstring possible_argument = _T("");

	while(size-- && cmd[size] != _T(' ')) {
		possible_argument = tstring(1, cmd[size]) + possible_argument;
	}

	if(possible_argument.length() && (possible_argument[0] != _T('-') || possible_argument == _T("-n") || possible_argument == _T("--numeric"))) {
		host_name = name;
		return 1;
	}

	return 0;
}
