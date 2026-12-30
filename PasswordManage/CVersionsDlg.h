#pragma once
#include <afxwin.h>
#include <afxcmn.h>
#include <afxdialogex.h>
#include "SqliteDatabase.h"
#include "resource.h"

class CVersionsDlg : public CDialogEx
{
public:
    CVersionsDlg(bool history, std::string key, std::string recordId = "", CWnd* parent = nullptr);
    bool Changed() const { return m_changed; }
protected:
    void DoDataExchange(CDataExchange* dx) override;
    BOOL OnInitDialog() override;
    void OnOK() override;
    afx_msg void OnRefresh();
    afx_msg void OnLocal();
    afx_msg void OnRemote();
    afx_msg void OnBoth();
    afx_msg void OnShowPassword();
    afx_msg void OnSelection(NMHDR*, LRESULT* result);
    afx_msg void OnTimer(UINT_PTR timer);
    DECLARE_MESSAGE_MAP()
private:
    void Reload();
    void ShowSelection();
    void Resolve(ConflictChoice choice);
    CString Preview(const std::string& snapshot);
    void UpdateButtons();
    bool m_history, m_ready = false, m_changed = false;
    std::string m_key, m_recordId;
    CListCtrl m_list;
    std::vector<RecordVersionInfo> m_versions;
    std::vector<SyncConflictInfo> m_conflicts;
};
