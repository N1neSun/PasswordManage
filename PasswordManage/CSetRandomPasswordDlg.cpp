#include "CSetRandomPasswordDlg.h"
#include "util.h"
#include <vector>


IMPLEMENT_DYNAMIC(CSetRandomPassword, CDialogEx)

CSetRandomPassword::CSetRandomPassword() : CDialogEx(CSetRandomPassword::IDD)
{
	m_IsNum=TRUE; m_IsChar=FALSE; m_IsSymbol=FALSE; m_IsLower=FALSE; m_IsUpper=FALSE; m_PasswordCount=20;
}

CSetRandomPassword::~CSetRandomPassword()
{

}

void CSetRandomPassword::DoDataExchange(CDataExchange* pDX)
{
	CDialogEx::DoDataExchange(pDX);

	DDX_Control(pDX, IDC_EDIT_RAN_PASSWORD, m_SetPasswordEdit);
	DDX_Control(pDX, IDC_LIST_PASSWORD, m_PasswordList);
	DDX_Control(pDX, IDC_CHECK_CHAR, m_SetCharCheckBox);
	DDX_Control(pDX, IDC_CHECK_LOWER, m_SetLowerCharCheckBox);
	DDX_Control(pDX, IDC_CHECK_UPPER, m_SetUpperCharCheckBox);

	DDX_Text(pDX, IDC_EDIT_RAN_PASSWORD, m_strPassword);
	DDX_Check(pDX, IDC_CHECK_NUM, m_IsNum);
	DDX_Check(pDX, IDC_CHECK_CHAR, m_IsChar);
	DDX_Check(pDX, IDC_CHECK_SYMBOL, m_IsSymbol);
	DDX_Text(pDX, IDC_EDIT_PASS_NUM, m_PasswordCount);
	DDX_Check(pDX, IDC_CHECK_LOWER, m_IsLower);
	DDX_Check(pDX, IDC_CHECK_UPPER, m_IsUpper);
}


BEGIN_MESSAGE_MAP(CSetRandomPassword, CDialogEx)
	ON_COMMAND(IDOK, OnOK)
	ON_NOTIFY(LVN_ITEMCHANGED, IDC_LIST_PASSWORD, OnSelchanged)
	ON_BN_CLICKED(IDC_BUTTON_RANDOM, &CSetRandomPassword::OnBnClickedButtonRandom)
	ON_BN_CLICKED(IDC_CHECK_CHAR, &CSetRandomPassword::OnBnClickedCheckChar)
END_MESSAGE_MAP()

BOOL CSetRandomPassword::OnInitDialog()
{
	CDialogEx::OnInitDialog();
	m_PasswordList.SetExtendedStyle(LVS_EX_FULLROWSELECT /*| LVS_EX_FLATSB*/ |
		LVS_EX_ONECLICKACTIVATE | LVS_EX_UNDERLINEHOT | LVS_EX_SUBITEMIMAGES | LVS_EX_GRIDLINES);
	m_PasswordList.InsertColumn(0, _T("密码"), LVCFMT_LEFT, 200);
	m_SetLowerCharCheckBox.EnableWindow(FALSE);
	m_SetUpperCharCheckBox.EnableWindow(FALSE);
	return TRUE;
}

BOOL CSetRandomPassword::PreTranslateMessage(MSG* pMsg)
{
	//全选 ctrl+A
	if (pMsg->message == WM_KEYDOWN && pMsg->wParam == 'A' && GetAsyncKeyState(VK_CONTROL))
	{
		m_SetPasswordEdit.SetSel(0, -1);
	}

	return CDialog::PreTranslateMessage(pMsg);
}

void CSetRandomPassword::OnOK()
{
	this->EndDialog(0);
}

void CSetRandomPassword::OnBnClickedButtonRandom() {
	RunWithErrorDialog([&]() {

    if(!UpdateData(TRUE)) return;
    std::vector<std::string> alphabets;
    if(m_IsNum) alphabets.push_back("0123456789");
    if(m_IsChar && m_IsLower) alphabets.push_back("abcdefghijklmnopqrstuvwxyz");
    if(m_IsChar && m_IsUpper) alphabets.push_back("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    if(m_IsSymbol) alphabets.push_back("`~!@#$%^&*()_-+={}|[]:;,.<>?");
    std::vector<std::string> results;
    for(int i=0;i<10;++i) results.push_back(GeneratePassword(alphabets,m_PasswordCount));
    m_PasswordList.DeleteAllItems();
    for(int i=0;i<10;++i) m_PasswordList.InsertItem(i,results[i].c_str());
    m_strPassword=results.front().c_str(); UpdateData(FALSE);

	});
}


void CSetRandomPassword::OnBnClickedCheckChar()
{
	// TODO: 在此添加控件通知处理程序代码
	if (m_SetCharCheckBox.GetCheck())
	{
		m_SetLowerCharCheckBox.EnableWindow(TRUE);
		m_SetUpperCharCheckBox.EnableWindow(TRUE);
		m_SetLowerCharCheckBox.SetCheck(TRUE);
	}
	else
	{
		m_SetLowerCharCheckBox.EnableWindow(FALSE);
		m_SetUpperCharCheckBox.EnableWindow(FALSE);
		m_SetLowerCharCheckBox.SetCheck(FALSE);
		m_SetUpperCharCheckBox.SetCheck(FALSE);
	}
	
}

void CSetRandomPassword::OnSelchanged(NMHDR* pNMHDR, LRESULT* pResult)
{
	UpdateData(TRUE);
	POSITION pos = m_PasswordList.GetFirstSelectedItemPosition();
	int nIndex = m_PasswordList.GetNextSelectedItem(pos);
	if(nIndex<0) { *pResult=0; return; }
	m_strPassword = m_PasswordList.GetItemText(nIndex, 0);
	*pResult=0;
	UpdateData(FALSE);
}
