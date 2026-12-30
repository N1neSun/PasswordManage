#pragma once

#include "resource.h"
#include "afxdialogex.h"
#include <string>
#include<map>



class CSetSysnc : public CDialogEx
{
	DECLARE_DYNAMIC(CSetSysnc)

public:
	CSetSysnc();
	explicit CSetSysnc(const std::string& appKey);
	virtual ~CSetSysnc();

	std::string m_strAppKey;

	std::map<std::string, std::string> m_WebDavOptions;
	BOOL m_bAutoSync;

	enum {
		IDD = IDD_DIALOG_SYSNC
	};
#ifdef AFX_DESIGN_TIME
	enum {
		IDD = IDD_DIALOG_SYSNC
	};
#endif

private:
	bool SaveSettings();
	void CaptureFields();
	void PopulateFields();
	bool ValidateSettings(bool requirePassphrase = true);
	bool ValidateMigrationTarget();
	bool m_ready = false;
	bool m_rotationStarted = false;
	int m_backend = 0;
	std::string m_savedPassphrase, m_savedStorageId;
	CString m_region, m_bucket, m_objectKey, m_sessionToken, m_passphrase, m_previousPassphrase, m_caFile;
	CEdit m_WebDavUrlEdit;
	CEdit m_WebDavUserEdit;
	CEdit m_WebDavPasswordEdit;
	CButton m_CheckTestButton;
	CButton m_CheckAutoButton;
	CButton m_SysncButton;
	CButton m_ApplyButton;

	CString m_strWebDavUrl;
	CString m_strWebDavUser;
	CString m_strWebDavPassword;

protected:
	virtual void DoDataExchange(CDataExchange* pDX);
	virtual BOOL OnInitDialog();
	virtual void OnOK();
	afx_msg void OnDestroy();
	afx_msg LRESULT OnSyncState(WPARAM, LPARAM);
	afx_msg void OnBackendChanged();
	afx_msg void OnRotatePassphrase();

	DECLARE_MESSAGE_MAP()
public:

	afx_msg void OnBnClickedButtonTesturl();
	afx_msg void OnBnClickedButtonApply();
	afx_msg void OnBnClickedButtonSysnc();
};
