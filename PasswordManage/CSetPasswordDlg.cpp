#include "CSetPasswordDlg.h"
#include "util.h"
#include "hash.h"


IMPLEMENT_DYNAMIC(CSetPassword, CDialogEx)

CSetPassword::CSetPassword() : CDialogEx(CSetPassword::IDD)
{

}

CSetPassword::~CSetPassword()
{

}

void CSetPassword::DoDataExchange(CDataExchange* pDX)
{
	CDialogEx::DoDataExchange(pDX);

	DDX_Control(pDX, IDC_EDIT_SETPASSWORD, m_SetPasswordEdit);
	DDX_Control(pDX, IDC_EDIT_CONFIRMPASSWORD, m_ConfirmPasswordEdit);

	DDX_Text(pDX, IDC_EDIT_SETPASSWORD, m_strPassword);
	DDX_Text(pDX, IDC_EDIT_CONFIRMPASSWORD, m_strConfirmPassword);
}


BEGIN_MESSAGE_MAP(CSetPassword, CDialogEx)
	ON_COMMAND(IDOK, OnOK)
	ON_BN_CLICKED(IDCANCEL, &CSetPassword::OnBnClickedCancel)
END_MESSAGE_MAP()

BOOL CSetPassword::OnInitDialog() { return CDialogEx::OnInitDialog(); }

void CSetPassword::OnOK()
{
	RunWithErrorDialog([&]() {

	if(!UpdateData(TRUE)) return;

	if (m_strPassword.IsEmpty() || m_strConfirmPassword.IsEmpty())
	{
		return;
	}

	if (m_strPassword != m_strConfirmPassword)
	{
		AfxMessageBox(_T("密码不一致！"));
		return;
	}
	if (SaveDecryptKey(m_strPassword.GetString(), std::string(SIGN) + GenerateEncryptionKey()))
	{
		AfxMessageBox(_T("key创建成功！"));
		this->EndDialog(0);
	}
	else
	{
		AfxMessageBox(_T("key创建失败！"));
		return;
	}

	});
}

void CSetPassword::OnBnClickedCancel() { CDialogEx::OnCancel(); }
