//*****************************************************************************
// FILE:            WinMTRDialog.cpp
//
//
//*****************************************************************************

#include "WinMTRGlobal.h"
#include "WinMTRDialog.h"
#include "WinMTROptions.h"
#include "WinMTRProperties.h"
#include "WinMTRNet.h"
#include <iostream>
#include <sstream>
#include "afxlinkctrl.h"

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

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static	 char THIS_FILE[] = __FILE__;
#endif

void PingThread(void *p);

//*****************************************************************************
// BEGIN_MESSAGE_MAP
//
// 
//*****************************************************************************
BEGIN_MESSAGE_MAP(WinMTRDialog, CDialog)
	ON_WM_PAINT()
	ON_WM_SIZE()
	ON_WM_SIZING()
	ON_WM_QUERYDRAGICON()
	ON_BN_CLICKED(ID_RESTART, OnRestart)
	ON_BN_CLICKED(ID_OPTIONS, OnOptions)
	ON_BN_CLICKED(ID_CTTC, OnCTTC)
	ON_BN_CLICKED(ID_CHTC, OnCHTC)
	ON_BN_CLICKED(ID_EXPT, OnEXPT)
	ON_BN_CLICKED(ID_EXPH, OnEXPH)
	ON_BN_CLICKED(ID_EXPC, OnEXPC)
	ON_NOTIFY(NM_DBLCLK, IDC_LIST_MTR, OnDblclkList)
	ON_CBN_SELCHANGE(IDC_COMBO_HOST, &WinMTRDialog::OnCbnSelchangeComboHost)
	ON_CBN_SELENDOK(IDC_COMBO_HOST, &WinMTRDialog::OnCbnSelendokComboHost)
	ON_CBN_CLOSEUP(IDC_COMBO_HOST, &WinMTRDialog::OnCbnCloseupComboHost)
	ON_WM_TIMER()
	ON_WM_CLOSE()
	ON_BN_CLICKED(IDCANCEL, &WinMTRDialog::OnBnClickedCancel)
END_MESSAGE_MAP()


//*****************************************************************************
// WinMTRDialog::WinMTRDialog
//
// 
//*****************************************************************************
WinMTRDialog::WinMTRDialog(CWnd* pParent) 
			: CDialog(WinMTRDialog::IDD, pParent),
			state(IDLE),
			transition(IDLE_TO_IDLE)
{
	m_hIcon = AfxGetApp()->LoadIcon(IDR_MAINFRAME);
	m_autostart = 0;
	memset(&trace_target, 0, sizeof(trace_target));
	trace_target_len = 0;
	useDNS = DEFAULT_DNS;
	interval = DEFAULT_INTERVAL;
	pingsize = DEFAULT_PING_SIZE;
	maxLRU = DEFAULT_MAX_LRU;
	nrLRU = 0;

	hasIntervalFromCmdLine = false;
	hasPingsizeFromCmdLine = false;
	hasMaxLRUFromCmdLine = false;
	hasUseDNSFromCmdLine = false;

	traceThreadMutex = CreateMutex(NULL, FALSE, NULL);
	wmtrnet = new WinMTRNet(this);
}

WinMTRDialog::~WinMTRDialog()
{
	delete wmtrnet;
	CloseHandle(traceThreadMutex);
}

//*****************************************************************************
// WinMTRDialog::DoDataExchange
//
// 
//*****************************************************************************
void WinMTRDialog::DoDataExchange(CDataExchange* pDX)
{
	CDialog::DoDataExchange(pDX);
	DDX_Control(pDX, ID_OPTIONS, m_buttonOptions);
	DDX_Control(pDX, IDCANCEL, m_buttonExit);
	DDX_Control(pDX, ID_RESTART, m_buttonStart);
	DDX_Control(pDX, IDC_COMBO_HOST, m_comboHost);
	DDX_Control(pDX, IDC_LIST_MTR, m_listMTR);
	DDX_Control(pDX, IDC_STATICS, m_staticS);
	DDX_Control(pDX, IDC_STATICJ, m_staticJ);
	DDX_Control(pDX, ID_EXPH, m_buttonExpH);
	DDX_Control(pDX, ID_EXPT, m_buttonExpT);
	DDX_Control(pDX, ID_EXPC, m_buttonExpC);
}


//*****************************************************************************
// WinMTRDialog::OnInitDialog
//
// 
//*****************************************************************************
BOOL WinMTRDialog::OnInitDialog()
{
	CDialog::OnInitDialog();

	#ifndef  _WIN64
	SetWindowText(_T("WinMTR v0.92 32 bit by Appnor MSP - www.winmtr.net"));
	#else
	SetWindowText(_T("WinMTR v0.92 64 bit by Appnor MSP - www.winmtr.net"));
	#endif

	SetTimer(1, WINMTR_DIALOG_TIMER, NULL);

	SetIcon(m_hIcon, TRUE);			
	SetIcon(m_hIcon, FALSE);
	
	if(!statusBar.Create( this ))
		AfxMessageBox(_T("Error creating status bar"));
	statusBar.GetStatusBarCtrl().SetMinHeight(23);
		
	UINT sbi[1];
	sbi[0] = IDS_STRING_SB_NAME;	
	statusBar.SetIndicators( sbi,1);
	statusBar.SetPaneInfo(0, statusBar.GetItemID(0),SBPS_STRETCH, NULL );
	{ // Add appnor URL
		CMFCLinkCtrl* m_pWndButton = new CMFCLinkCtrl;
		if (!m_pWndButton->Create(_T("www.appnor.com"), WS_CHILD|WS_VISIBLE|WS_TABSTOP, CRect(0,0,0,0), &statusBar, 1234)) {
			TRACE(_T("Failed to create button control.\n"));
			return FALSE;
		}

		m_pWndButton->SetURL(_T("http://www.appnor.com/?utm_source=winmtr&utm_medium=desktop&utm_campaign=software"));
			
		if(!statusBar.AddPane(1234,1)) {
			AfxMessageBox(_T("Pane index out of range\nor pane with same ID already exists in the status bar"), MB_ICONERROR);
			return FALSE;
		}
			
		statusBar.SetPaneWidth(statusBar.CommandToIndex(1234), 100);
		statusBar.AddPaneControl(m_pWndButton, 1234, true);
	}

	for(int i = 0; i< MTR_NR_COLS; i++)
		m_listMTR.InsertColumn(i, MTR_COLS[i], LVCFMT_LEFT, MTR_COL_LENGTH[i] , -1);
   
	m_comboHost.SetFocus();

	// We need to resize the dialog to make room for control bars.
	// First, figure out how big the control bars are.
	CRect rcClientStart;
	CRect rcClientNow;
	GetClientRect(rcClientStart);
	RepositionBars(AFX_IDW_CONTROLBAR_FIRST, AFX_IDW_CONTROLBAR_LAST,
				   0, reposQuery, rcClientNow);

	// Now move all the controls so they are in the same relative
	// position within the remaining client area as they would be
	// with no control bars.
	CPoint ptOffset(rcClientNow.left - rcClientStart.left,
					rcClientNow.top - rcClientStart.top);

	CRect  rcChild;
	CWnd* pwndChild = GetWindow(GW_CHILD);
	while (pwndChild)
	{
		pwndChild->GetWindowRect(rcChild);
		ScreenToClient(rcChild);
		rcChild.OffsetRect(ptOffset);
		pwndChild->MoveWindow(rcChild, FALSE);
		pwndChild = pwndChild->GetNextWindow();
	}

	// Adjust the dialog window dimensions
	CRect rcWindow;
	GetWindowRect(rcWindow);
	rcWindow.right += rcClientStart.Width() - rcClientNow.Width();
	rcWindow.bottom += rcClientStart.Height() - rcClientNow.Height();
	MoveWindow(rcWindow, FALSE);

	// And position the control bars
	RepositionBars(AFX_IDW_CONTROLBAR_FIRST, AFX_IDW_CONTROLBAR_LAST, 0);

	InitRegistry();

	if (m_autostart) {
		m_comboHost.SetWindowText(msz_defaulthostname);
		OnRestart();
	}

	return FALSE;
}

//*****************************************************************************
// WinMTRDialog::InitRegistry
//
// 
//*****************************************************************************
BOOL WinMTRDialog::InitRegistry()
{
	HKEY hKey, hKey_v;
	DWORD res, tmp_dword, value_size;
	LONG r;

	r = RegCreateKeyEx(	HKEY_CURRENT_USER,
					_T("Software\\WinMTR"),
					0,
					NULL,
					REG_OPTION_NON_VOLATILE,
					KEY_ALL_ACCESS,
					NULL,
					&hKey,
					&res);
	if( r != ERROR_SUCCESS)
		return FALSE;

	RegSetValueEx(hKey,_T("Version"), 0, REG_SZ, (const unsigned char *)WINMTR_VERSION, (DWORD)(_tcslen(WINMTR_VERSION)+1)*sizeof(TCHAR));
	RegSetValueEx(hKey,_T("License"), 0, REG_SZ, (const unsigned char *)WINMTR_LICENSE, (DWORD)(_tcslen(WINMTR_LICENSE)+1)*sizeof(TCHAR));
	RegSetValueEx(hKey,_T("HomePage"), 0, REG_SZ, (const unsigned char *)WINMTR_HOMEPAGE, (DWORD)(_tcslen(WINMTR_HOMEPAGE)+1)*sizeof(TCHAR));

	r = RegCreateKeyEx(	HKEY_CURRENT_USER,
					_T("Software\\WinMTR\\Config"),
					0,
					NULL,
					REG_OPTION_NON_VOLATILE,
					KEY_ALL_ACCESS,
					NULL,
					&hKey_v,
					&res);
	if( r != ERROR_SUCCESS) {
		RegCloseKey(hKey);
		return FALSE;
	}

	value_size = sizeof(DWORD);
	if(RegQueryValueEx(hKey_v, _T("PingSize"), 0, NULL, (unsigned char *)&tmp_dword, &value_size) != ERROR_SUCCESS) {
		tmp_dword = pingsize;
		RegSetValueEx(hKey_v,_T("PingSize"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
	} else {
		if(!hasPingsizeFromCmdLine) pingsize = ClampPingSize((int)tmp_dword);
	}

	value_size = sizeof(DWORD);
	if(RegQueryValueEx(hKey_v, _T("MaxLRU"), 0, NULL, (unsigned char *)&tmp_dword, &value_size) != ERROR_SUCCESS) {
		tmp_dword = maxLRU;
		RegSetValueEx(hKey_v,_T("MaxLRU"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
	} else {
		if(!hasMaxLRUFromCmdLine) maxLRU = ClampMaxLRU((int)tmp_dword);
	}

	value_size = sizeof(DWORD);
	if(RegQueryValueEx(hKey_v, _T("UseDNS"), 0, NULL, (unsigned char *)&tmp_dword, &value_size) != ERROR_SUCCESS) {
		tmp_dword = useDNS ? 1 : 0;
		RegSetValueEx(hKey_v,_T("UseDNS"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
	} else {
		if(!hasUseDNSFromCmdLine) useDNS = (BOOL)tmp_dword;
	}

	value_size = sizeof(DWORD);
	if(RegQueryValueEx(hKey_v, _T("Interval"), 0, NULL, (unsigned char *)&tmp_dword, &value_size) != ERROR_SUCCESS) {
		tmp_dword = (DWORD)(interval * 1000);
		RegSetValueEx(hKey_v,_T("Interval"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
	} else {
		if(!hasIntervalFromCmdLine) interval = ClampInterval((float)(tmp_dword / 1000.0));
	}
	RegCloseKey(hKey_v);

	r = RegCreateKeyEx(	HKEY_CURRENT_USER,
					_T("Software\\WinMTR\\LRU"),
					0,
					NULL,
					REG_OPTION_NON_VOLATILE,
					KEY_ALL_ACCESS,
					NULL,
					&hKey_v,
					&res);
	if( r != ERROR_SUCCESS) {
		RegCloseKey(hKey);
		return FALSE;
	}
	value_size = sizeof(DWORD);
	if(RegQueryValueEx(hKey_v, _T("NrLRU"), 0, NULL, (unsigned char *)&tmp_dword, &value_size) != ERROR_SUCCESS) {
		tmp_dword = nrLRU;
		RegSetValueEx(hKey_v,_T("NrLRU"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
	} else {
		TCHAR key_name[20];
		TCHAR str_host[256];
		nrLRU = (int)tmp_dword;
		if(nrLRU < 0 || nrLRU > 1000) nrLRU = 0;
		for(int i=0;i<maxLRU;i++) {
			_stprintf(key_name,_T("Host%d"), i+1);
			value_size = sizeof(str_host) - sizeof(TCHAR);
			if(RegQueryValueEx(hKey_v, key_name, 0, NULL, (LPBYTE)str_host, &value_size) == ERROR_SUCCESS) {
				DWORD nchars = value_size / sizeof(TCHAR);
				if(nchars >= sizeof(str_host)/sizeof(TCHAR)) nchars = sizeof(str_host)/sizeof(TCHAR) - 1;
				str_host[nchars] = _T('\0');
				m_comboHost.AddString((CString)str_host);
			}
		}
	}
	m_comboHost.AddString(CString(MAKEINTRESOURCE(IDS_STRING_CLEAR_HISTORY)));
	RegCloseKey(hKey_v);
	RegCloseKey(hKey);
	return TRUE;
}


//*****************************************************************************
// WinMTRDialog::OnSizing
//
// 
//*****************************************************************************
void WinMTRDialog::OnSizing(UINT fwSide, LPRECT pRect) 
{
	CDialog::OnSizing(fwSide, pRect);

	int iWidth = (pRect->right)-(pRect->left);
	int iHeight = (pRect->bottom)-(pRect->top);

	if (iWidth < 600)
		pRect->right = pRect->left + 600;
	if (iHeight <250)
		pRect->bottom = pRect->top + 250;
}


//*****************************************************************************
// WinMTRDialog::OnSize
//
// 
//*****************************************************************************
void WinMTRDialog::OnSize(UINT nType, int cx, int cy)
{
	CDialog::OnSize(nType, cx, cy);
	CRect r;
	GetClientRect(&r);
	CRect lb;
	
	if (::IsWindow(m_staticS.m_hWnd)) {
		m_staticS.GetWindowRect(&lb);
		ScreenToClient(&lb);
		m_staticS.SetWindowPos(NULL, lb.TopLeft().x, lb.TopLeft().y, r.Width()-lb.TopLeft().x-10, lb.Height() , SWP_NOMOVE | SWP_NOZORDER);
	}

	if (::IsWindow(m_staticJ.m_hWnd)) {
		m_staticJ.GetWindowRect(&lb);
		ScreenToClient(&lb);
		m_staticJ.SetWindowPos(NULL, lb.TopLeft().x, lb.TopLeft().y, r.Width() - 21, lb.Height(), SWP_NOMOVE | SWP_NOZORDER);
	}

	if (::IsWindow(m_buttonExit.m_hWnd)) {
		m_buttonExit.GetWindowRect(&lb);
		ScreenToClient(&lb);
		m_buttonExit.SetWindowPos(NULL, r.Width() - lb.Width()-21, lb.TopLeft().y, lb.Width(), lb.Height() , SWP_NOSIZE | SWP_NOZORDER);
	}
	
	if (::IsWindow(m_buttonExpH.m_hWnd)) {
		m_buttonExpH.GetWindowRect(&lb);
		ScreenToClient(&lb);
		m_buttonExpH.SetWindowPos(NULL, r.Width() - lb.Width()-21, lb.TopLeft().y, lb.Width(), lb.Height() , SWP_NOSIZE | SWP_NOZORDER);
	}
	if (::IsWindow(m_buttonExpT.m_hWnd)) {
		m_buttonExpT.GetWindowRect(&lb);
		ScreenToClient(&lb);
		m_buttonExpT.SetWindowPos(NULL, r.Width() - lb.Width()- 103, lb.TopLeft().y, lb.Width(), lb.Height() , SWP_NOSIZE | SWP_NOZORDER);
	}

	if (::IsWindow(m_listMTR.m_hWnd)) {
		m_listMTR.GetWindowRect(&lb);
		ScreenToClient(&lb);
		m_listMTR.SetWindowPos(NULL, lb.TopLeft().x, lb.TopLeft().y, r.Width() - 21, r.Height() - lb.top - 25, SWP_NOMOVE | SWP_NOZORDER);
	}

	RepositionBars(AFX_IDW_CONTROLBAR_FIRST, AFX_IDW_CONTROLBAR_LAST,
				   0, reposQuery, r);

	RepositionBars(AFX_IDW_CONTROLBAR_FIRST, AFX_IDW_CONTROLBAR_LAST, 0);

}


//*****************************************************************************
// WinMTRDialog::OnPaint
//
// 
//*****************************************************************************
void WinMTRDialog::OnPaint() 
{
	if (IsIconic())
	{
		CPaintDC dc(this);

		SendMessage(WM_ICONERASEBKGND, (WPARAM) dc.GetSafeHdc(), 0);

		int cxIcon = GetSystemMetrics(SM_CXICON);
		int cyIcon = GetSystemMetrics(SM_CYICON);
		CRect rect;
		GetClientRect(&rect);
		int x = (rect.Width() - cxIcon + 1) / 2;
		int y = (rect.Height() - cyIcon + 1) / 2;

		dc.DrawIcon(x, y, m_hIcon);
	}
	else
	{
		CDialog::OnPaint();
	}
}


//*****************************************************************************
// WinMTRDialog::OnQueryDragIcon
//
// 
//*****************************************************************************
HCURSOR WinMTRDialog::OnQueryDragIcon()
{
	return (HCURSOR) m_hIcon;
}


//*****************************************************************************
// WinMTRDialog::OnDblclkList
//
//*****************************************************************************
void WinMTRDialog::OnDblclkList(NMHDR* pNMHDR, LRESULT* pResult)
{
	*pResult = 0;

	if(state == TRACING) {

		POSITION pos = m_listMTR.GetFirstSelectedItemPosition();
		if(pos!=NULL) {
			int nItem = m_listMTR.GetNextSelectedItem(pos);
			WinMTRProperties wmtrprop;

			sockaddr_storage hop_addr;
			if(!wmtrnet->GetAddress(nItem, &hop_addr, NULL)) {
				_tcscpy(wmtrprop.host,_T(""));
				_tcscpy(wmtrprop.ip,_T(""));
				wmtrnet->GetName(nItem, wmtrprop.comment);

				wmtrprop.pck_loss = wmtrprop.pck_sent = wmtrprop.pck_recv = 0;

				wmtrprop.ping_avrg = wmtrprop.ping_last = 0.0;
				wmtrprop.ping_best = wmtrprop.ping_worst = 0.0;
			} else {
				wmtrnet->GetName(nItem, wmtrprop.host);
				const void *paddr = (hop_addr.ss_family == AF_INET)
					? (const void *)&((sockaddr_in *)&hop_addr)->sin_addr
					: (const void *)&((sockaddr_in6 *)&hop_addr)->sin6_addr;
				WCHAR ipbuf[64];
				if(InetNtopW(hop_addr.ss_family, (PVOID)paddr, ipbuf, 64) != NULL)
					_stprintf(wmtrprop.ip, _T("%s"), ipbuf);
				else
					_tcscpy(wmtrprop.ip, _T(""));
				_tcscpy(wmtrprop.comment , _T("Host alive."));

				wmtrprop.ping_avrg = (float)wmtrnet->GetAvg(nItem);
				wmtrprop.ping_last = (float)wmtrnet->GetLast(nItem);
				wmtrprop.ping_best = (float)wmtrnet->GetBest(nItem);
				wmtrprop.ping_worst = (float)wmtrnet->GetWorst(nItem);

				wmtrprop.pck_loss = wmtrnet->GetPercent(nItem);
				wmtrprop.pck_recv = wmtrnet->GetReturned(nItem);
				wmtrprop.pck_sent = wmtrnet->GetXmit(nItem);
			}

			wmtrprop.DoModal();
		}
	}
}


//*****************************************************************************
// WinMTRDialog::SetHostName
//
//*****************************************************************************
void WinMTRDialog::SetHostName(const TCHAR *host)
{
	m_autostart = 1;
	_tcsncpy(msz_defaulthostname,host,sizeof(msz_defaulthostname)/sizeof(TCHAR)-1);
	msz_defaulthostname[sizeof(msz_defaulthostname)/sizeof(TCHAR)-1] = _T('\0');
}


//*****************************************************************************
// WinMTRDialog::SetPingSize
//
//*****************************************************************************
void WinMTRDialog::SetPingSize(int ps)
{
	pingsize = ClampPingSize(ps);
}

//*****************************************************************************
// WinMTRDialog::SetMaxLRU
//
//*****************************************************************************
void WinMTRDialog::SetMaxLRU(int mlru)
{
	maxLRU = ClampMaxLRU(mlru);
}


//*****************************************************************************
// WinMTRDialog::SetInterval
//
//*****************************************************************************
void WinMTRDialog::SetInterval(float i)
{
	interval = ClampInterval(i);
}

//*****************************************************************************
// WinMTRDialog::SetUseDNS
//
//*****************************************************************************
void WinMTRDialog::SetUseDNS(BOOL udns)
{
	useDNS = udns;
}




//*****************************************************************************
// WinMTRDialog::OnRestart
//
// 
//*****************************************************************************
void WinMTRDialog::OnRestart() 
{
	// If clear history is selected, just clear the registry and listbox and return
	if(m_comboHost.GetCurSel() == m_comboHost.GetCount() - 1) {
		ClearHistory();
		return;
	}

	CString sHost;

	if(state == IDLE) {
		m_comboHost.GetWindowText(sHost);
		sHost.TrimLeft();
		sHost.TrimLeft();
      
		if(sHost.IsEmpty()) {
			AfxMessageBox(_T("No host specified!"));
			m_comboHost.SetFocus();
			return ;
		}
		m_listMTR.DeleteAllItems();
	}

	if(state == IDLE) {

		if(InitMTRNet()) {
			if(m_comboHost.FindString(-1, sHost) == CB_ERR) {
				m_comboHost.InsertString(m_comboHost.GetCount() - 1,sHost);

				HKEY hKey;
				DWORD tmp_dword;
				TCHAR key_name[20];

				if(RegOpenKeyEx(HKEY_CURRENT_USER, _T("Software\\WinMTR\\LRU"), 0, KEY_ALL_ACCESS, &hKey) == ERROR_SUCCESS) {
					if(nrLRU >= maxLRU)
						nrLRU = 0;

					nrLRU++;
					_stprintf(key_name, _T("Host%d"), nrLRU);
					RegSetValueEx(hKey,key_name, 0, REG_SZ, (const unsigned char *)(LPCTSTR)sHost, (DWORD)(_tcslen((LPCTSTR)sHost)+1)*sizeof(TCHAR));
					tmp_dword = nrLRU;
					RegSetValueEx(hKey,_T("NrLRU"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
					RegCloseKey(hKey);
				}
			}
			Transit(TRACING);
		}
	} else {
		Transit(STOPPING);
	}
}


//*****************************************************************************
// WinMTRDialog::OnOptions
//
// 
//*****************************************************************************
void WinMTRDialog::OnOptions() 
{
	WinMTROptions optDlg;

	optDlg.SetPingSize(pingsize);
	optDlg.SetInterval(interval);
	optDlg.SetMaxLRU(maxLRU);
	optDlg.SetUseDNS(useDNS);

	if(IDOK == optDlg.DoModal()) {

		pingsize = optDlg.GetPingSize();
		interval = optDlg.GetInterval();
		maxLRU = optDlg.GetMaxLRU();
		useDNS = optDlg.GetUseDNS();

		HKEY hKey;
		DWORD tmp_dword;
		TCHAR key_name[20];

		if(RegOpenKeyEx(HKEY_CURRENT_USER, _T("Software\\WinMTR\\Config"), 0, KEY_ALL_ACCESS, &hKey) == ERROR_SUCCESS) {
			tmp_dword = pingsize;
			RegSetValueEx(hKey,_T("PingSize"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
			tmp_dword = maxLRU;
			RegSetValueEx(hKey,_T("MaxLRU"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
			tmp_dword = useDNS ? 1 : 0;
			RegSetValueEx(hKey,_T("UseDNS"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
			tmp_dword = (DWORD)(interval * 1000);
			RegSetValueEx(hKey,_T("Interval"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
			RegCloseKey(hKey);
		}
		if(maxLRU<nrLRU) {
			if(RegOpenKeyEx(HKEY_CURRENT_USER, _T("Software\\WinMTR\\LRU"), 0, KEY_ALL_ACCESS, &hKey) == ERROR_SUCCESS) {
				for(int i = maxLRU; i<=nrLRU; i++) {
						_stprintf(key_name, _T("Host%d"), i);
						RegDeleteValue(hKey,key_name);
				}
				nrLRU = maxLRU;
				tmp_dword = nrLRU;
				RegSetValueEx(hKey,_T("NrLRU"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
				RegCloseKey(hKey);
			}
		}
	}
}


//*****************************************************************************
// WinMTRDialog::BuildTextReport
//
// Builds the classic WinMTR statistics table as plain text.
//*****************************************************************************
CString WinMTRDialog::BuildTextReport()
{
	CString report;
	TCHAR host_buf[255];
	TCHAR line[1000];

	int nh = wmtrnet->GetMax();

	report += _T("|------------------------------------------------------------------------------------------|\r\n");
	report += _T("|                                      WinMTR statistics                                   |\r\n");
	report += _T("|                       Host              -   %  | Sent | Recv | Best | Avrg | Wrst | Last |\r\n");
	report += _T("|------------------------------------------------|------|------|------|------|------|------|\r\n");

	for(int i=0;i <nh ; i++) {
		wmtrnet->GetName(i, host_buf);
		if(host_buf[0] == _T('\0')) _tcscpy(host_buf, _T("No response from host"));

		_stprintf(line, _T("|%40s - %4d | %4d | %4d | %4d | %4d | %4d | %4d |\r\n"),
					host_buf, wmtrnet->GetPercent(i),
					wmtrnet->GetXmit(i), wmtrnet->GetReturned(i), wmtrnet->GetBest(i),
					wmtrnet->GetAvg(i), wmtrnet->GetWorst(i), wmtrnet->GetLast(i));
		report += line;
	}

	report += _T("|________________________________________________|______|______|______|______|______|______|\r\n");
	report += _T("   ");
	report += CString(MAKEINTRESOURCE(IDS_STRING_SB_NAME));

	return report;
}


//*****************************************************************************
// WinMTRDialog::BuildHTMLReport
//
// Builds the same statistics as a single-table HTML document. Host names
// come from reverse DNS, so they are escaped before being embedded.
//*****************************************************************************
CString WinMTRDialog::BuildHTMLReport()
{
	CString report;
	CString cell;
	TCHAR host_buf[255];
	TCHAR line[1000];

	int nh = wmtrnet->GetMax();

	report += _T("<html><head><title>WinMTR Statistics</title></head><body bgcolor=\"white\">\r\n");
	report += _T("<center><h2>WinMTR statistics</h2></center>\r\n");
	report += _T("<p align=\"center\"> <table border=\"1\" align=\"center\">\r\n");
	report += _T("<tr><td>Host</td> <td>%</td> <td>Sent</td> <td>Recv</td> <td>Best</td> <td>Avrg</td> <td>Wrst</td> <td>Last</td></tr>\r\n");

	for(int i=0;i <nh ; i++) {
		wmtrnet->GetName(i, host_buf);
		if(host_buf[0] == _T('\0')) _tcscpy(host_buf, _T("No response from host"));

		cell.Empty();
		for(LPCTSTR p = host_buf; *p; p++) {
			switch(*p) {
				case _T('<'): cell += _T("&lt;"); break;
				case _T('>'): cell += _T("&gt;"); break;
				case _T('&'): cell += _T("&amp;"); break;
				default: cell += *p;
			}
		}

		_stprintf(line, _T("<tr><td>%s</td> <td>%4d</td> <td>%4d</td> <td>%4d</td> <td>%4d</td> <td>%4d</td> <td>%4d</td> <td>%4d</td></tr>\r\n"),
					(LPCTSTR)cell, wmtrnet->GetPercent(i),
					wmtrnet->GetXmit(i), wmtrnet->GetReturned(i), wmtrnet->GetBest(i),
					wmtrnet->GetAvg(i), wmtrnet->GetWorst(i), wmtrnet->GetLast(i));
		report += line;
	}

	report += _T("</table></body></html>\r\n");

	return report;
}


//*****************************************************************************
// WinMTRDialog::BuildCSVReport
//
// Builds the statistics as CSV (RFC 4180 quoting: fields are wrapped in
// double quotes, embedded quotes are doubled).
//*****************************************************************************
CString WinMTRDialog::BuildCSVReport()
{
	CString report;
	CString field;
	CString line;
	TCHAR host_buf[255];

	int nh = wmtrnet->GetMax();

	report += _T("Hostname,Nr,Loss%,Sent,Recv,Best,Avrg,Worst,Last\r\n");

	for(int i=0;i <nh ; i++) {
		wmtrnet->GetName(i, host_buf);
		if(host_buf[0] == _T('\0')) _tcscpy(host_buf, _T("No response from host"));

		field.Empty();
		for(LPCTSTR p = host_buf; *p; p++) {
			if(*p == _T('"')) field += _T("\"\"");
			else field += *p;
		}

		line.Format(_T("\"%s\",%d,%d,%d,%d,%d,%d,%d,%d\r\n"),
					(LPCTSTR)field, i+1, wmtrnet->GetPercent(i),
					wmtrnet->GetXmit(i), wmtrnet->GetReturned(i), wmtrnet->GetBest(i),
					wmtrnet->GetAvg(i), wmtrnet->GetWorst(i), wmtrnet->GetLast(i));
		report += line;
	}

	return report;
}


//*****************************************************************************
// WinMTRDialog::WriteToClipboard
//
// Places a Unicode string on the clipboard.
//*****************************************************************************
void WinMTRDialog::WriteToClipboard(const CString &text)
{
	if(!OpenClipboard())
		return;

	EmptyClipboard();

	// Length in bytes, including the terminating NUL.
	size_t bytes = ((size_t)_tcslen((LPCTSTR)text) + 1) * sizeof(TCHAR);
	HGLOBAL clipbuffer = GlobalAlloc(GMEM_MOVEABLE, bytes);
	if(clipbuffer == NULL) {
		CloseClipboard();
		return;
	}

	LPTSTR buffer = (LPTSTR)GlobalLock(clipbuffer);
	if(buffer == NULL) {
		GlobalFree(clipbuffer);
		CloseClipboard();
		return;
	}

	memcpy(buffer, (LPCTSTR)text, bytes);
	GlobalUnlock(clipbuffer);

	if(SetClipboardData(CF_UNICODETEXT, clipbuffer) == NULL) {
		// The clipboard refused the data, so the memory is still ours.
		GlobalFree(clipbuffer);
	}
	CloseClipboard();
}


//*****************************************************************************
// WinMTRDialog::WriteReportFile
//
// Saves a report to a file chosen through a save-as dialog. The content
// already contains CRLF line endings, so the file is written in binary
// mode (the old text-mode write turned every \r\n into \r\r\n).
//*****************************************************************************
void WinMTRDialog::WriteReportFile(LPCTSTR filter, LPCTSTR defExt, const CString &content)
{
	CFileDialog dlg(FALSE,
	               defExt,
	               NULL,
	               OFN_HIDEREADONLY | OFN_EXPLORER,
	               filter,
	               this);

	if(dlg.DoModal() == IDOK) {
		FILE *fp = _tfopen(dlg.GetPathName(), _T("wb"));
		if(fp != NULL) {
			fwrite((LPCTSTR)content, sizeof(TCHAR), (size_t)_tcslen((LPCTSTR)content), fp);
			fclose(fp);
		}
	}
}


//*****************************************************************************
// WinMTRDialog::OnCTTC / OnCHTC / OnEXPT / OnEXPH / OnEXPC
//
//*****************************************************************************
void WinMTRDialog::OnCTTC()
{
	WriteToClipboard(BuildTextReport());
}


void WinMTRDialog::OnCHTC()
{
	WriteToClipboard(BuildHTMLReport());
}


void WinMTRDialog::OnEXPT()
{
	WriteReportFile(_T("Text Files (*.txt)|*.txt|All Files (*.*)|*.*||"),
	                _T("TXT"),
	                BuildTextReport());
}


void WinMTRDialog::OnEXPH()
{
	WriteReportFile(_T("HTML Files (*.htm, *.html)|*.htm;*.html|All Files (*.*)|*.*||"),
	                _T("HTML"),
	                BuildHTMLReport());
}


void WinMTRDialog::OnEXPC()
{
	WriteReportFile(_T("CSV Files (*.csv)|*.csv|All Files (*.*)|*.*||"),
	                _T("CSV"),
	                BuildCSVReport());
}


//*****************************************************************************
// WinMTRDialog::WinMTRDialog
//
// 
//*****************************************************************************
void WinMTRDialog::OnCancel() 
{
}


//*****************************************************************************
// WinMTRDialog::DisplayRedraw
//
// 
//*****************************************************************************
int WinMTRDialog::DisplayRedraw()
{
	TCHAR buf[255], nr_crt[255];
	int nh = wmtrnet->GetMax();
	while( m_listMTR.GetItemCount() > nh ) m_listMTR.DeleteItem(m_listMTR.GetItemCount() - 1);

	for(int i=0;i <nh ; i++) {

		wmtrnet->GetName(i, buf);
		if( buf[0] == _T('\0') ) _tcscpy(buf, _T("No response from host"));

		_stprintf(nr_crt, _T("%d"), i+1);
		if(m_listMTR.GetItemCount() <= i )
			m_listMTR.InsertItem(i, buf);
		else
			m_listMTR.SetItem(i, 0, LVIF_TEXT, buf, 0, 0, 0, 0);

		m_listMTR.SetItem(i, 1, LVIF_TEXT, nr_crt, 0, 0, 0, 0);

		_stprintf(buf, _T("%d"), wmtrnet->GetPercent(i));
		m_listMTR.SetItem(i, 2, LVIF_TEXT, buf, 0, 0, 0, 0);

		_stprintf(buf, _T("%d"), wmtrnet->GetXmit(i));
		m_listMTR.SetItem(i, 3, LVIF_TEXT, buf, 0, 0, 0, 0);

		_stprintf(buf, _T("%d"), wmtrnet->GetReturned(i));
		m_listMTR.SetItem(i, 4, LVIF_TEXT, buf, 0, 0, 0, 0);

		_stprintf(buf, _T("%d"), wmtrnet->GetBest(i));
		m_listMTR.SetItem(i, 5, LVIF_TEXT, buf, 0, 0, 0, 0);

		_stprintf(buf, _T("%d"), wmtrnet->GetAvg(i));
		m_listMTR.SetItem(i, 6, LVIF_TEXT, buf, 0, 0, 0, 0);

		_stprintf(buf, _T("%d"), wmtrnet->GetWorst(i));
		m_listMTR.SetItem(i, 7, LVIF_TEXT, buf, 0, 0, 0, 0);

		_stprintf(buf, _T("%d"), wmtrnet->GetLast(i));
		m_listMTR.SetItem(i, 8, LVIF_TEXT, buf, 0, 0, 0, 0);


	}

	return 0;
}


//*****************************************************************************
// WinMTRDialog::InitMTRNet
//
// Resolves the host entered in the combo box (name or IPv4/IPv6 literal)
// with GetAddrInfoW and stores the result in trace_target. Runs once on
// the UI thread before the ping thread is started; the worker thread uses
// trace_target directly, so the address is resolved exactly once and
// never dereferenced unchecked on a background thread.
//*****************************************************************************
int WinMTRDialog::InitMTRNet()
{
	TCHAR strtmp[255];
	TCHAR buf[255];
	m_comboHost.GetWindowText(strtmp, 255);

	_stprintf(buf, _T("Resolving host %s..."), strtmp);
	statusBar.SetPaneText(0,buf);

	ADDRINFOW hints;
	ZeroMemory(&hints, sizeof(hints));
	hints.ai_family = AF_UNSPEC;			// IPv4 or IPv6, whichever resolves
	hints.ai_socktype = SOCK_STREAM;		// one result per address
	PADDRINFOW result = NULL;
	if (GetAddrInfoW(strtmp, NULL, &hints, &result) != 0 || result == NULL) {
		statusBar.SetPaneText(0, CString(MAKEINTRESOURCE(IDS_STRING_SB_NAME)) );
		AfxMessageBox(_T("Unable to resolve hostname."));
		if (result) FreeAddrInfoW(result);
		return 0;
	}

	ZeroMemory(&trace_target, sizeof(trace_target));
	memcpy(&trace_target, result->ai_addr, result->ai_addrlen);
	trace_target_len = result->ai_addrlen;
	FreeAddrInfoW(result);

	return 1;
}


//*****************************************************************************
// PingThread
//
// Runs the trace against the address resolved by InitMTRNet(). Touches no
// UI controls and performs no DNS of its own.
//*****************************************************************************
void PingThread(void *p)
{
	WinMTRDialog *wmtrdlg = (WinMTRDialog *)p;
	WaitForSingleObject(wmtrdlg->traceThreadMutex, INFINITE);

	wmtrdlg->wmtrnet->DoTrace(wmtrdlg->trace_target, wmtrdlg->trace_target_len);

	ReleaseMutex(wmtrdlg->traceThreadMutex);
   _endthread();
}



void WinMTRDialog::OnCbnSelchangeComboHost()
{
}

void WinMTRDialog::ClearHistory()
{
	HKEY hKey;
	DWORD tmp_dword;
	TCHAR key_name[20];

	if(RegOpenKeyEx(HKEY_CURRENT_USER, _T("Software\\WinMTR\\LRU"), 0, KEY_ALL_ACCESS, &hKey) == ERROR_SUCCESS) {
		for(int i = 0; i<=nrLRU; i++) {
			_stprintf(key_name, _T("Host%d"), i);
			RegDeleteValue(hKey,key_name);
		}
		nrLRU = 0;
		tmp_dword = nrLRU;
		RegSetValueEx(hKey,_T("NrLRU"), 0, REG_DWORD, (const unsigned char *)&tmp_dword, sizeof(DWORD));
		RegCloseKey(hKey);
	}

	m_comboHost.Clear();
	m_comboHost.ResetContent();
	m_comboHost.AddString(CString((LPCSTR)IDS_STRING_CLEAR_HISTORY));
}

void WinMTRDialog::OnCbnSelendokComboHost()
{
}


void WinMTRDialog::OnCbnCloseupComboHost()
{
	if(m_comboHost.GetCurSel() == m_comboHost.GetCount() - 1) {
		ClearHistory();
	}
}

void WinMTRDialog::Transit(STATES new_state)
{
	switch(new_state) {
		case IDLE:
			switch (state) {
				case STOPPING:
					transition = STOPPING_TO_IDLE;
				break;
				case IDLE:
					transition = IDLE_TO_IDLE;
				break;
				default:
					TRACE_MSG("Received state IDLE after " << state);
					return;
			}
			state = IDLE;
		break;
		case TRACING:
			switch (state) {
				case IDLE:
					transition = IDLE_TO_TRACING;
				break;
				case TRACING:
					transition = TRACING_TO_TRACING;
				break;
				default:
					TRACE_MSG("Received state TRACING after " << state);
					return;
			}
			state = TRACING;
		break;
		case STOPPING:
			switch (state) {
				case STOPPING:
					transition = STOPPING_TO_STOPPING;
				break;
				case TRACING:
					transition = TRACING_TO_STOPPING;
				break;
				default:
					TRACE_MSG("Received state STOPPING after " << state);
					return;
			}
			state = STOPPING;
		break;
		case EXIT:
			switch (state) {
				case IDLE:
					transition = IDLE_TO_EXIT;
				break;
				case STOPPING:
					transition = STOPPING_TO_EXIT;
				break;
				case TRACING:
					transition = TRACING_TO_EXIT;
				break;
				case EXIT:
				break;
				default:
					TRACE_MSG("Received state EXIT after " << state);
					return;
			}
			state = EXIT;
		break;
		default:
			TRACE_MSG("Received state " << state);
	}

	// modify controls according to new state
	switch(transition) {
		case IDLE_TO_TRACING:
			m_buttonStart.EnableWindow(FALSE);
			m_buttonStart.SetWindowText(_T("Stop"));
			m_comboHost.EnableWindow(FALSE);
			m_buttonOptions.EnableWindow(FALSE);
			statusBar.SetPaneText(0, _T("Double click on host name for more information."));
			_beginthread(PingThread, 0 , this);
			m_buttonStart.EnableWindow(TRUE);
		break;
		case IDLE_TO_IDLE:
			// nothing to be done
		break;
		case STOPPING_TO_IDLE:
			m_buttonStart.EnableWindow(TRUE);
			statusBar.SetPaneText(0, CString(MAKEINTRESOURCE(IDS_STRING_SB_NAME)) );
			m_buttonStart.SetWindowText(_T("Start"));
			m_comboHost.EnableWindow(TRUE);
			m_buttonOptions.EnableWindow(TRUE);
			m_comboHost.SetFocus();
		break;
		case STOPPING_TO_STOPPING:
			DisplayRedraw();
		break;
		case TRACING_TO_TRACING:
			DisplayRedraw();
		break;
		case TRACING_TO_STOPPING:
			m_buttonStart.EnableWindow(FALSE);
			m_comboHost.EnableWindow(FALSE);
			m_buttonOptions.EnableWindow(FALSE);
			wmtrnet->StopTrace();
			statusBar.SetPaneText(0, _T("Waiting for last packets in order to stop trace ..."));
			DisplayRedraw();
		break;
		case IDLE_TO_EXIT:
			m_buttonStart.EnableWindow(FALSE);
			m_comboHost.EnableWindow(FALSE);
			m_buttonOptions.EnableWindow(FALSE);
		break;
		case TRACING_TO_EXIT:
			m_buttonStart.EnableWindow(FALSE);
			m_comboHost.EnableWindow(FALSE);
			m_buttonOptions.EnableWindow(FALSE);
			wmtrnet->StopTrace();
			statusBar.SetPaneText(0, _T("Waiting for last packets in order to stop trace ..."));
		break;
		case STOPPING_TO_EXIT:
			m_buttonStart.EnableWindow(FALSE);
			m_comboHost.EnableWindow(FALSE);
			m_buttonOptions.EnableWindow(FALSE);
		break;
		default:
			TRACE_MSG("Unknown transition " << transition);
	}
}


void WinMTRDialog::OnTimer(UINT_PTR nIDEvent)
{
	static unsigned int call_count = 0;
	call_count += 1;

	if(state == EXIT && WaitForSingleObject(traceThreadMutex, 0) == WAIT_OBJECT_0) {
		ReleaseMutex(traceThreadMutex);
		OnOK();
	}


	if( WaitForSingleObject(traceThreadMutex, 0) == WAIT_OBJECT_0 ) {
		ReleaseMutex(traceThreadMutex);
		Transit(IDLE);
	} else if( (call_count % 10 == 0) && (WaitForSingleObject(traceThreadMutex, 0) == WAIT_TIMEOUT) ) {
		ReleaseMutex(traceThreadMutex);
		if( state == TRACING) Transit(TRACING);
		else if( state == STOPPING) Transit(STOPPING);
	}

	CDialog::OnTimer(nIDEvent);
}


void WinMTRDialog::OnClose()
{
	Transit(EXIT);
}


void WinMTRDialog::OnBnClickedCancel()
{
	Transit(EXIT);
}
