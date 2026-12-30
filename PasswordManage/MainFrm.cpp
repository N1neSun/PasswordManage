
// MainFrm.cpp: CMainFrame 类的实现
//

#include "pch.h"
#include "framework.h"
#include "PasswordManage.h"
#include "CSetSysncDlg.h"
#include "CExportXshellDlg.h"
#include "util.h"
#include "CSetRandomPasswordDlg.h"

#include "MainFrm.h"
#include <afxpriv.h>
#include "CSearchDlg.h"
#include "CVersionsDlg.h"
#include "SyncPassword.h"
#include "CPasswordView.h"
#include <afxcontrolbars.h>

extern CTabView* g_pTabView;
namespace { constexpr UINT_PTR AutoSyncTimer = 1; }

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

// CMainFrame

IMPLEMENT_DYNAMIC(CMainFrame, CMDIFrameWnd)

BEGIN_MESSAGE_MAP(CMainFrame, CMDIFrameWnd)
	ON_WM_CREATE()
	ON_WM_TIMER()
	ON_WM_CLOSE()
	ON_MESSAGE(WM_SYNC_EVENT, &CMainFrame::OnSyncEvent)
	ON_MESSAGE(WM_SETMESSAGESTRING, &CMainFrame::OnSetMessageString)
	ON_UPDATE_COMMAND_UI(ID_INDICATOR_SYNC, &CMainFrame::OnUpdateSyncStatus)
	ON_COMMAND(ID_EDIT_FIND, &CMainFrame::OnFind)
	ON_COMMAND(ID_SYNC_CONFLICTS, &CMainFrame::OnSyncConflicts)
	ON_COMMAND(ID_RECORD_HISTORY, &CMainFrame::OnRecordHistory)
	ON_UPDATE_COMMAND_UI(ID_EDIT_FIND, &CMainFrame::OnUpdateFind)
	ON_COMMAND(ID_RANDPASSWORD, OnRandPassword)
	ON_COMMAND(ID_Menu_SYSNC, OnSyncSettings)
	ON_COMMAND(ID_EXPORTXSHELL, OnExportXshell)
END_MESSAGE_MAP()

static UINT indicators[] =
{
	ID_INDICATOR_SYNC,           // 状态行指示器
	ID_INDICATOR_CAPS,
	ID_INDICATOR_NUM,
	ID_INDICATOR_SCRL,
};

// CMainFrame 构造/析构

CMainFrame::CMainFrame() noexcept
{
	// TODO: 在此添加成员初始化代码
}

CMainFrame::~CMainFrame()
{
}

int CMainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
	if (CMDIFrameWnd::OnCreate(lpCreateStruct) == -1)
		return -1;

	CMFCToolBar::EnableQuickCustomization();

	CMFCVisualManager::SetDefaultManager(RUNTIME_CLASS(CMFCVisualManagerOfficeXP));

	if (!m_wndToolBar.CreateEx(this, TBSTYLE_FLAT, WS_CHILD | WS_VISIBLE | CBRS_TOP | CBRS_GRIPPER | CBRS_TOOLTIPS | CBRS_FLYBY | CBRS_SIZE_DYNAMIC) ||
		!m_wndToolBar.LoadToolBar(IDR_MAINFRAME))
	{
		TRACE0("未能创建工具栏\n");
		return -1;      // 未能创建
	}

	if (!m_wndStatusBar.Create(this))
	{
		TRACE0("未能创建状态栏\n");
		return -1;      // 未能创建
	}
	m_wndStatusBar.SetIndicators(indicators, sizeof(indicators) / sizeof(UINT));
	m_wndStatusBar.SetPaneInfo(0, ID_INDICATOR_SYNC, SBPS_STRETCH | SBPS_NOBORDERS, 0);
	m_syncStatus.LoadString(IDS_SYNC_IDLE);
	m_wndStatusBar.SetPaneText(0, m_syncStatus);
	m_wndStatusBar.SetTipText(0, m_syncStatus);

	// TODO: 如果不需要可停靠工具栏，则删除这三行
	m_wndToolBar.EnableDocking(CBRS_ALIGN_ANY);
	EnableDocking(CBRS_ALIGN_ANY);
	DockPane(&m_wndToolBar);
	SetTimer(AutoSyncTimer, 1000, nullptr);


	return 0;
}

BOOL CMainFrame::PreCreateWindow(CREATESTRUCT& cs)
{
	if (!CMDIFrameWnd::PreCreateWindow(cs))
		return FALSE;
	// TODO: 在此处通过修改
	//  CREATESTRUCT cs 来修改窗口类或样式
	cs.cx = 1000;
	cs.cy = 564;
	return TRUE;
}

// CMainFrame 诊断

#ifdef _DEBUG
void CMainFrame::AssertValid() const
{
	CMDIFrameWnd::AssertValid();
}

void CMainFrame::Dump(CDumpContext& dc) const
{
	CMDIFrameWnd::Dump(dc);
}
#endif //_DEBUG


// CMainFrame 消息处理程序

void CMainFrame::OnRandPassword()
{
	RunWithErrorDialog([&]() {

	CSetRandomPassword randPassword;
	randPassword.DoModal();

	});
}

void CMainFrame::OnSyncSettings()
{
	RunWithErrorDialog([&]() {

	CSetSysnc syncSetting;
	syncSetting.DoModal();
	SetTimer(AutoSyncTimer, 1000, nullptr);

	});
}

void CMainFrame::OnExportXshell()
{
	RunWithErrorDialog([&]() {

	CExportXshell exportxshell;
	exportxshell.DoModal();

	});
}
void CMainFrame::OnFind()
{
    if (!g_pTabView || g_pTabView->GetTabControl().GetTabsNum() == 0)
        return;
    RunWithErrorDialog([&]() {
        CSearchDlg dialog(m_searchKeyword, this);
        dialog.DoModal();
        m_searchKeyword = dialog.GetKeyword();
    });
}

void CMainFrame::OnUpdateFind(CCmdUI* command)
{
    command->Enable(g_pTabView && g_pTabView->GetTabControl().GetTabsNum() > 0);
}

void CMainFrame::OnSyncConflicts()
{
    RunWithErrorDialog([&]() {
        CVersionsDlg dialog(false, static_cast<CPasswordManageApp*>(AfxGetApp())->m_strKey.substr(strlen(SIGN)), "", this);
        dialog.DoModal();
        if (dialog.Changed()) RequestRecordRefresh();
    });
}
void CMainFrame::OnRecordHistory()
{
    RunWithErrorDialog([&]() {
        CVersionsDlg dialog(true, static_cast<CPasswordManageApp*>(AfxGetApp())->m_strKey.substr(strlen(SIGN)), "", this);
        dialog.DoModal();
        if (dialog.Changed()) RequestRecordRefresh();
    });
}