#include <memory>
#include "CExportXshellDlg.h"
#include "util.h"
#include <openssl/rc4.h>
#include "hash.h"
#include "afxdlgs.h"
#include <shlobj.h>
#include "util.h"
#include "CPasswordView.h"
#include <afxcontrolbars.h>
#include "PasswordManage.h"

extern CTabView* g_pTabView;

IMPLEMENT_DYNAMIC(CExportXshell, CDialogEx)

CExportXshell::CExportXshell() : CDialogEx(CExportXshell::IDD)
{
	CPasswordManageApp* pApp = (CPasswordManageApp*)AfxGetApp();
	m_strKey = pApp->m_strKey.substr(7);
}

CExportXshell::~CExportXshell()
{
}

void CExportXshell::DoDataExchange(CDataExchange* pDX)
{

	CDialogEx::DoDataExchange(pDX);

	DDX_Text(pDX, IDC_EDIT_EXPORTXSHELL, m_strXshellPath);
	DDX_Text(pDX, IDC_COMBO_EXPORTXSHELL, m_strXshellVersion); 
	DDX_Text(pDX, IDC_COMBO_EXPORTGROUP, m_strExportGroup);

	DDX_Control(pDX, IDC_COMBO_EXPORTXSHELL, m_combVersionComboBox);
	DDX_Control(pDX, IDC_COMBO_EXPORTGROUP, m_combExportGroupComboBox);
}

BEGIN_MESSAGE_MAP(CExportXshell, CDialogEx)

	ON_BN_CLICKED(IDC_BUTTON_VIEWS, &CExportXshell::OnBnClicked)
	ON_BN_CLICKED(IDOK, &CExportXshell::OnBnClickedOk)
END_MESSAGE_MAP()

BOOL CExportXshell::OnInitDialog()
{
	CDialogEx::OnInitDialog();
	m_combVersionComboBox.SetCurSel(0);

	std::vector<std::string> vecInfo;
	SqliteDatabase::GetDBController().GetGroupInfoList(vecInfo);
	int iIndex = 0;
	if (!vecInfo.size())
	{
		m_combExportGroupComboBox.InsertString(iIndex++, "default");
	}
	else
	{
		for each (auto strGroupName in vecInfo)
		{
			m_combExportGroupComboBox.InsertString(iIndex++, strGroupName.c_str());
		}
	}

	CString strTmpGroupName;
	int nIndex = g_pTabView->GetTabControl().GetActiveTab();
	g_pTabView->GetTabControl().GetTabLabel(nIndex, strTmpGroupName);
	int ntab = m_combExportGroupComboBox.FindString(0, strTmpGroupName);
	m_combExportGroupComboBox.SetCurSel(ntab);

	return TRUE;
}

void CExportXshell::OnBnClicked()
{
	UpdateData();
	TCHAR szFolderPath[MAX_PATH] = { 0 };
	BROWSEINFO sInfo;
	ZeroMemory(&sInfo, sizeof(BROWSEINFO));

	sInfo.pidlRoot = 0;
	sInfo.lpszTitle = _T("请选择一个文件夹：");
	sInfo.ulFlags = BIF_DONTGOBELOWDOMAIN | BIF_RETURNONLYFSDIRS | BIF_EDITBOX;
	sInfo.lpfn = NULL;

	// 显示文件夹选择对话框
	LPITEMIDLIST lpidlBrowse = SHBrowseForFolder(&sInfo);
	if (lpidlBrowse != NULL)
	{
		// 取得文件夹名
		if (SHGetPathFromIDList(lpidlBrowse, szFolderPath))
		{
			m_strXshellPath = szFolderPath;
		}
	}
	if (lpidlBrowse != NULL)
	{
		CoTaskMemFree(lpidlBrowse);
	}
	UpdateData(FALSE);

}

void CExportXshell::OnBnClickedOk()
{
	RunWithErrorDialog([&]() {

	// TODO: 在此添加控件通知处理程序代码
	UpdateData();
	if(m_strXshellPath.GetLength() == 0){
		AfxMessageBox(_T("请先选择导入xhell配置文件的目录!"));
		return;
	}
	//C:\Users\N1neSun\Documents\NetSarang Computer\7\Xshell\Sessions\1
	std::vector<std::string> vFileFullPath;
	readFileNameInDir(m_strXshellPath.GetBuffer(0),vFileFullPath);
	int nTabs = g_pTabView->GetTabControl().GetTabsNum();
	CPasswordView* pView = NULL;
	std::vector<std::shared_ptr<PasswordColumnInfo>> vecPasswordInfolList;
	for (int nIndex = 0; nIndex < nTabs; nIndex++)
	{
		CString strTmpGroupName;
		g_pTabView->GetTabControl().GetTabLabel(nIndex, strTmpGroupName);
		if (strTmpGroupName == m_strExportGroup)
		{
			pView = DYNAMIC_DOWNCAST(CPasswordView, g_pTabView->GetTabControl().GetTabWnd(nIndex));
		}
	}
	if (pView == NULL)
	{
		g_pTabView->AddView(RUNTIME_CLASS(CPasswordView), m_strExportGroup);
		pView = DYNAMIC_DOWNCAST(CPasswordView, g_pTabView->GetTabControl().GetTabWnd(nTabs));
		pView->OnInitialUpdate();
	}
	int nInsert=0, nUpdate=0;
	for each(auto strFilename in vFileFullPath){
		std::string strTmpSlash = "\\";
		std::string strTempPath = m_strXshellPath.GetBuffer(0) + strTmpSlash + strFilename;
		TCHAR szHost[200] = { 0 };
		TCHAR szPort[200] = { 0 };
		TCHAR szPassword[200] = { 0 };
		TCHAR szUserName[200] = { 0 };
		TCHAR szUrl[200] = { 0 };
		bool bReverse = false;
		//GetPrivateProfileSection(_T(""), buf, 200, m_strXshellPath);
		GetPrivateProfileString(CONNECTION, HOST, _T(""), szHost, 200, strTempPath.c_str());
		GetPrivateProfileString(CONNECTION, PORT, _T(""), szPort, 200, strTempPath.c_str());
		GetPrivateProfileString(AUTHENTICATION, USERNAME, _T(""), szUserName, 200, strTempPath.c_str());
		GetPrivateProfileString(AUTHENTICATION, PASSWORD, _T(""), szPassword, 200, strTempPath.c_str());
		if (m_strXshellVersion == XSHELL7)
		{
			bReverse = true;
		}
		std::string key = GetUsernameAndSid(bReverse);
		std::string password = szPassword;
		std::string base64Decode = base64_decode(password);
		unsigned char szBytesSha256[32] = { 0 };
		sha256_buffer_byte((unsigned char*)key.c_str(), key.length(), szBytesSha256, 32);
		if(!base64Decode.empty() && base64Decode.size()<32) throw std::runtime_error("Invalid Xshell password data.");
        std::string strData=base64Decode.empty()?std::string():base64Decode.substr(0,base64Decode.size()-32);
        std::string decrypted(strData.size(),'\0');
        RC4_KEY rc4; RC4_set_key(&rc4,32,szBytesSha256);
        if(!strData.empty()) RC4(&rc4,strData.size(),reinterpret_cast<const unsigned char*>(strData.data()),reinterpret_cast<unsigned char*>(&decrypted[0]));

		PasswordColumnInfo passwordInfo;
		passwordInfo.Name = szHost;
		passwordInfo.Username = szUserName;
		passwordInfo.Password = EncryptPassword(m_strKey, decrypted);
		passwordInfo.Url = std::string(szHost) + ":" + szPort;
		passwordInfo.GroupName = m_strExportGroup;
        if (SqliteDatabase::GetDBController().UpdateControlInfoForXshell(passwordInfo)) ++nUpdate;
        else ++nInsert;
	}
	SqliteDatabase::GetDBController().GetGroupListInfo(vecPasswordInfolList, m_strExportGroup.GetBuffer(0));
	pView->ShowList(vecPasswordInfolList);
	pView->SetVersion();
	TCHAR szResult[200] = { 0 };
	sprintf(szResult, "导入xhsell总数%d,插入%d,更新%d", static_cast<int>(vFileFullPath.size()), nInsert,nUpdate);
	AfxMessageBox(szResult);

	});
}
