#include <memory>
#include "CPasswordView.h"
#include <afxcontrolbars.h>
#include "PasswordManage.h"
#include "CSetInfoDlg.h"
#include "CSetRandomPasswordDlg.h"
#include "CVersionsDlg.h"


#include "util.h"

extern CTabView* g_pTabView;

IMPLEMENT_DYNAMIC(CSetInfo, CDialogEx)

CSetInfo::CSetInfo(PasswordColumnInfo* info) : CDialogEx(CSetInfo::IDD)
{
	CPasswordManageApp* pApp = (CPasswordManageApp*)AfxGetApp();
	m_strKey = pApp->m_strKey.substr(strlen(SIGN));
	if (info == NULL)
		return;
	if (info->id == -1)
		return;
	m_originalModifiedAt = info->ModifiedAt;
	m_strPasswordID = info->PasswordId.c_str();
	m_strName = info->Name.c_str();
	m_strUsername = info->Username.c_str();
	m_strPassword = DecryptPassword(m_strKey, info->Password).c_str();
	m_strUrl = info->Url.c_str();
	m_strNotes = info->Notes.c_str();
	m_strGroup = info->GroupName.c_str();

}

CSetInfo::~CSetInfo()
{
	if (m_RandPassIcon)
		DestroyIcon(m_RandPassIcon);
}

void CSetInfo::DoDataExchange(CDataExchange* pDX)
{
	CDialogEx::DoDataExchange(pDX);

	DDX_Control(pDX, IDC_BUTTON_RAND_PASS, m_RandPassButton);
	DDX_Control(pDX, IDC_EDIT_NAME, m_NameEdit);
	DDX_Control(pDX, IDC_EDIT_USERNAME, m_UsernameEdit);
	DDX_Control(pDX, IDC_EDIT_PASSWORD, m_PasswordEdit);
	DDX_Control(pDX, IDC_EDIT_URL, m_URLEdit);
	DDX_Control(pDX, IDC_EDIT_NOTES, m_NotesEdit);
	DDX_Control(pDX, IDC_COMBO_GROUP, m_GroupComboBox);
	DDX_Text(pDX, IDC_EDIT_NAME, m_strName);
	DDX_Text(pDX, IDC_EDIT_USERNAME, m_strUsername);
	DDX_Text(pDX, IDC_EDIT_PASSWORD, m_strPassword);
	DDX_Text(pDX, IDC_EDIT_URL, m_strUrl);
	DDX_Text(pDX, IDC_EDIT_NOTES, m_strNotes);
	DDX_Text(pDX, IDC_COMBO_GROUP, m_strGroup);
}


BEGIN_MESSAGE_MAP(CSetInfo, CDialogEx)
	ON_COMMAND(IDOK, OnOK)
	ON_BN_CLICKED(IDC_BUTTON_HISTORY, &CSetInfo::OnHistory)
	ON_BN_CLICKED(IDC_BUTTON_RAND_PASS, &CSetInfo::OnBnClickedButtonRandPass)
END_MESSAGE_MAP()

BOOL CSetInfo::OnInitDialog()
{
	try {

	CDialogEx::OnInitDialog();

	CClientDC dc(this);
	const int iconSize = MulDiv(16, dc.GetDeviceCaps(LOGPIXELSX), 96);
	m_RandPassIcon = static_cast<HICON>(::LoadImage(AfxGetResourceHandle(),
		MAKEINTRESOURCE(IDI_GENERATE_PASSWORD), IMAGE_ICON, iconSize, iconSize, LR_DEFAULTCOLOR));
	if (!m_RandPassIcon)
		throw std::runtime_error("Cannot load the random password icon.");
	m_RandPassButton.SetIcon(m_RandPassIcon);
	if (m_RandPassToolTip.Create(this))
	{
		m_RandPassToolTip.AddTool(&m_RandPassButton, IDS_GENERATE_PASSWORD);
		m_RandPassToolTip.Activate(TRUE);
	}

	GetDlgItem(IDC_BUTTON_HISTORY)->EnableWindow(!m_strPasswordID.IsEmpty());
	SetGroupComboBox();

	CString strTmpGroupName=m_strGroup;
	int nIndex = g_pTabView->GetTabControl().GetActiveTab();
	if(strTmpGroupName.IsEmpty() && nIndex>=0) g_pTabView->GetTabControl().GetTabLabel(nIndex, strTmpGroupName);
	int ntab = m_GroupComboBox.FindString(0, strTmpGroupName);
	m_GroupComboBox.SetCurSel(ntab);
	
	return TRUE;

	} catch(const std::exception& error) { ::MessageBoxA(nullptr,error.what(),"PasswordManage",MB_OK|MB_ICONERROR); EndDialog(IDCANCEL); return FALSE; }
}

BOOL CSetInfo::PreTranslateMessage(MSG* pMsg)
{
	if (m_RandPassToolTip.GetSafeHwnd())
		m_RandPassToolTip.RelayEvent(pMsg);
	//全选 ctrl+A
	if (pMsg->message == WM_KEYDOWN && pMsg->wParam == 'A' && GetAsyncKeyState(VK_CONTROL))
	{
		m_NameEdit.SetSel(0, -1);
		m_UsernameEdit.SetSel(0, -1);
		m_PasswordEdit.SetSel(0, -1);
		m_URLEdit.SetSel(0, -1);
		m_NotesEdit.SetSel(0, -1);
	}

	return CDialog::PreTranslateMessage(pMsg);
}

void CSetInfo::OnOK()
{
	RunWithErrorDialog([&]() {

	if(!UpdateData(TRUE)) return;
	if(m_strName.IsEmpty()) { AfxMessageBox("Enter a record name."); return; }
	if(m_strGroup.IsEmpty()) m_strGroup="default";
	m_PasswordInfo.PasswordId = m_strPasswordID.GetBuffer();
	m_PasswordInfo.Name = m_strName.GetBuffer();
	m_PasswordInfo.Username = m_strUsername.GetBuffer();
	m_PasswordInfo.Password = EncryptPassword(m_strKey, m_strPassword.GetString());
	m_PasswordInfo.Url = m_strUrl.GetBuffer();
	m_PasswordInfo.Notes = m_strNotes.GetBuffer();
	m_PasswordInfo.GroupName = m_strGroup.GetBuffer();
	int nTabs = g_pTabView->GetTabControl().GetTabsNum();
	CPasswordView* pView = NULL;
	std::vector<std::shared_ptr<PasswordColumnInfo>> vecPasswordInfolList;
	for (int nIndex = 0; nIndex < nTabs; nIndex++)
	{
		CString strTmpGroupName;
		g_pTabView->GetTabControl().GetTabLabel(nIndex, strTmpGroupName);
		if (strTmpGroupName == m_PasswordInfo.GroupName.c_str())
		{
			pView = DYNAMIC_DOWNCAST(CPasswordView, g_pTabView->GetTabControl().GetTabWnd(nIndex));
		}
	}
	if (pView == NULL)
	{
		g_pTabView->AddView(RUNTIME_CLASS(CPasswordView), m_PasswordInfo.GroupName.c_str());
		pView = DYNAMIC_DOWNCAST(CPasswordView, g_pTabView->GetTabControl().GetTabWnd(nTabs));
		pView->OnInitialUpdate();
	}
	if (SqliteDatabase::GetDBController().IsExist(m_strPasswordID.GetBuffer()))
	{
		SqliteDatabase::GetDBController().UpdateControlInfo(m_PasswordInfo, false, m_originalModifiedAt);
	}
	else
	{
		SqliteDatabase::GetDBController().InsertPasswordInfo(m_PasswordInfo);
	}
	SqliteDatabase::GetDBController().GetGroupListInfo(vecPasswordInfolList, m_PasswordInfo.GroupName);
	// Rebuild all groups so moving a record also removes its old row.
	pView->DeleteALLPasswordInfo();
	pView->LoadPasswordInfo();
	pView->SetVersion();
	EndDialog(IDOK);

	});
}

void CSetInfo::SetGroupComboBox()
{
	std::vector<std::string> vecInfo;
	SqliteDatabase::GetDBController().GetGroupInfoList(vecInfo);
	int iIndex = 0;
	if (!vecInfo.size())
	{
		m_GroupComboBox.InsertString(iIndex++, "default");
	}
	else
	{
		for each (auto strGroupName in vecInfo)
		{
			m_GroupComboBox.InsertString(iIndex++, strGroupName.c_str());
		}
	}
}

void CSetInfo::OnBnClickedButtonRandPass()
{
	// TODO: 在此添加控件通知处理程序代码
	UpdateData(TRUE);
	CSetRandomPassword dlg;
	int nRet = dlg.DoModal();
	if (nRet == 0)
	{
		m_strPassword = dlg.getPassword();
		UpdateData(FALSE);
	}
	else
	{
		return;
	}
}
void CSetInfo::OnHistory()
{
    RunWithErrorDialog([&]() {
        if (m_strPasswordID.IsEmpty()) return;
        CVersionsDlg dialog(true, m_strKey, m_strPasswordID.GetString(), this);
        dialog.DoModal();
        if (dialog.Changed()) EndDialog(IDCANCEL);
    });
}