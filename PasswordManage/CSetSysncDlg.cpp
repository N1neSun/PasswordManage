#include "CSetSysncDlg.h"
#include "CPasswordView.h"
#include <afxcontrolbars.h>
#include "PasswordManage.h"
#include "JsonObject.h"
#include "SqliteDatabase.h"
#include "util.h"

#include <webdav/client.hpp>
#include "SyncPassword.h"

extern CTabView* g_pTabView;

IMPLEMENT_DYNAMIC(CSetSysnc, CDialogEx)

CSetSysnc::CSetSysnc() : CDialogEx(CSetSysnc::IDD)
{
	CPasswordManageApp* pApp = (CPasswordManageApp*)AfxGetApp();
	m_strAppKey = pApp->m_strKey.substr(strlen(SIGN));
	m_bAutoSync = FALSE;
	if (!SqliteDatabase::GetDBController().SyncInfoIsExist())
	{
		SqliteDatabase::GetDBController().InitSyncInfo();
	}
}

CSetSysnc::~CSetSysnc()
{

}

void CSetSysnc::DoDataExchange(CDataExchange* pDX)
{
	CDialogEx::DoDataExchange(pDX);

	DDX_Control(pDX, IDC_EDIT_WEBDAVURL, m_WebDavUrlEdit);
	DDX_Control(pDX, IDC_EDIT_WEBDAVUSER, m_WebDavUserEdit);
	DDX_Control(pDX, IDC_EDIT_WEBDAVPASSWORD, m_WebDavPasswordEdit);
	DDX_Control(pDX, IDC_BUTTON_TESTURL, m_CheckTestButton);
	DDX_Control(pDX, IDC_CHECK_AUTOSYSNC, m_CheckAutoButton);
	DDX_Control(pDX, IDC_BUTTON_SYSNC, m_SysncButton);
	DDX_Control(pDX, IDC_BUTTON_APPLY, m_ApplyButton);

	DDX_Text(pDX, IDC_EDIT_WEBDAVURL, m_strWebDavUrl);
	DDX_Text(pDX, IDC_EDIT_WEBDAVUSER, m_strWebDavUser);
	DDX_Text(pDX, IDC_EDIT_WEBDAVPASSWORD, m_strWebDavPassword);
}


BEGIN_MESSAGE_MAP(CSetSysnc, CDialogEx)
	ON_COMMAND(IDOK, OnOK)
	ON_BN_CLICKED(IDC_BUTTON_TESTURL, &CSetSysnc::OnBnClickedButtonTesturl)
	ON_BN_CLICKED(IDC_BUTTON_APPLY, &CSetSysnc::OnBnClickedButtonApply)
	ON_BN_CLICKED(IDC_BUTTON_SYSNC, &CSetSysnc::OnBnClickedButtonSysnc)
END_MESSAGE_MAP()

BOOL CSetSysnc::OnInitDialog()
{
    try
    {
        CDialogEx::OnInitDialog();
        auto* type = static_cast<CComboBox*>(GetDlgItem(IDC_COMBO_SYNC_TYPE));
        type->ResetContent();
        type->AddString("WebDAV");
        type->SetCurSel(0);
        SyncPassword settings({}, 0, m_strAppKey);
        if (settings.ReadSysncConfig())
        {
            m_strWebDavUrl = settings.m_WebDavOptions.at("webdav_hostname").c_str();
            m_strWebDavUser = settings.m_WebDavOptions.at("webdav_username").c_str();
            m_strWebDavPassword = settings.m_WebDavOptions.at("webdav_password").c_str();
            m_bAutoSync = settings.m_bAutoSync;
            m_CheckAutoButton.SetCheck(m_bAutoSync ? BST_CHECKED : BST_UNCHECKED);
            UpdateData(FALSE);
        }
        return TRUE;
    }
    catch (const std::exception& error)
    {
        ::MessageBoxA(m_hWnd, error.what(), "PasswordManage", MB_OK | MB_ICONERROR);
        EndDialog(IDCANCEL);
        return FALSE;
    }
}

void CSetSysnc::OnBnClickedButtonTesturl() {
	RunWithErrorDialog([&]() {

    if(!UpdateData(TRUE)) return;
    std::map<std::string,std::string> options={{"webdav_hostname",m_strWebDavUrl.GetString()},{"webdav_username",m_strWebDavUser.GetString()},{"webdav_password",m_strWebDavPassword.GetString()}};
    SyncPassword sync(options,0,m_strAppKey);
    AfxMessageBox(sync.TestConnection()?"Connection successful.":"Connection failed.");

	});
}


bool CSetSysnc::SaveSettings()
{
    if (!UpdateData(TRUE))
        return false;
    if (m_strWebDavUrl.IsEmpty() || m_strWebDavUser.IsEmpty() || m_strWebDavPassword.IsEmpty())
    {
        AfxMessageBox("Complete the WebDAV settings first.");
        return false;
    }
    std::map<std::string, std::string> options = {
        {"webdav_hostname", m_strWebDavUrl.GetString()},
        {"webdav_username", m_strWebDavUser.GetString()},
        {"webdav_password", m_strWebDavPassword.GetString()}};
    m_bAutoSync = m_CheckAutoButton.GetCheck() == BST_CHECKED;
    SyncPassword settings(options, m_bAutoSync, m_strAppKey);
    settings.SaveConfig();
    return true;
}

void CSetSysnc::OnOK()
{
    RunWithErrorDialog([&]() {
        if (SaveSettings())
            EndDialog(IDOK);
    });
}

void CSetSysnc::OnBnClickedButtonApply()
{
    RunWithErrorDialog([&]() {
        if (SaveSettings())
            AfxMessageBox("Settings saved.");
    });
}

void CSetSysnc::OnBnClickedButtonSysnc() {
	RunWithErrorDialog([&]() {

    if(!UpdateData(TRUE)) return;
    if(m_strWebDavUrl.IsEmpty() || m_strWebDavUser.IsEmpty() || m_strWebDavPassword.IsEmpty()) { AfxMessageBox("Complete the WebDAV settings first."); return; }
    std::map<std::string,std::string> options={{"webdav_hostname",m_strWebDavUrl.GetString()},{"webdav_username",m_strWebDavUser.GetString()},{"webdav_password",m_strWebDavPassword.GetString()}};
    SyncPassword sync(options,m_CheckAutoButton.GetCheck(),m_strAppKey);
    CWaitCursor wait;
    m_SysncButton.EnableWindow(FALSE);
    try { sync.RunSync(); } catch(...) { m_SysncButton.EnableWindow(TRUE); throw; }
    m_SysncButton.EnableWindow(TRUE);
    if(g_pTabView->GetTabControl().GetTabsNum()>0) {
        auto* view=DYNAMIC_DOWNCAST(CPasswordView,g_pTabView->GetTabControl().GetTabWnd(0));
        if(view) { view->DeleteALLPasswordInfo(); view->LoadPasswordInfo(); }
    }
    AfxMessageBox("Sync completed.");

	});
}