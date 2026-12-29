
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
#include "CSearchDlg.h"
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
	ON_COMMAND(ID_EDIT_FIND, &CMainFrame::OnFind)
	ON_UPDATE_COMMAND_UI(ID_EDIT_FIND, &CMainFrame::OnUpdateFind)
	ON_COMMAND(ID_RANDPASSWORD, OnRandPassword)
	ON_COMMAND(ID_Menu_SYSNC, OnSyncSettings)
	ON_COMMAND(ID_EXPORTXSHELL, OnExportXshell)
END_MESSAGE_MAP()

static UINT indicators[] =
{
	ID_SEPARATOR,           // 状态行指示器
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
void CMainFrame::OnTimer(UINT_PTR timerId)
{
    if (timerId != AutoSyncTimer)
    {
        CMDIFrameWnd::OnTimer(timerId);
        return;
    }
    // A modal editor may still hold a record pointer; reload only after it closes.
    if (!IsWindowEnabled() || m_autoSyncRunning || !g_pTabView ||
        g_pTabView->GetTabControl().GetTabsNum() == 0)
    {
        SetTimer(AutoSyncTimer, 5000, nullptr);
        return;
    }
    SetTimer(AutoSyncTimer, 5 * 60 * 1000, nullptr);
    m_autoSyncRunning = true;
    try
    {
        SyncPassword sync;
        if (sync.m_bAutoSync)
        {
            CWaitCursor wait;
            m_wndStatusBar.SetPaneText(0, "Syncing...");
            sync.RunSync();
            auto* view = DYNAMIC_DOWNCAST(CPasswordView, g_pTabView->GetTabControl().GetTabWnd(0));
            if (view)
            {
                view->DeleteALLPasswordInfo();
                view->LoadPasswordInfo();
            }
            m_wndStatusBar.SetPaneText(0, "Automatic sync completed.");
        }
    }
    catch (const std::exception& error)
    {
        CString message("Automatic sync failed: ");
        message += error.what();
        m_wndStatusBar.SetPaneText(0, message);
    }
    m_autoSyncRunning = false;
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
