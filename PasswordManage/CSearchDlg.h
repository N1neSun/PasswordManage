#pragma once

#include <afxwin.h>
#include <afxcmn.h>
#include <afxdialogex.h>
#include "PasswordSearch.h"
#include "resource.h"

class CSearchDlg : public CDialogEx
{
public:
    CSearchDlg(const CString& keyword, CWnd* parent);
    const CString& GetKeyword() const { return m_keyword; }

protected:
    void DoDataExchange(CDataExchange* exchange) override;
    BOOL OnInitDialog() override;
    BOOL PreTranslateMessage(MSG* message) override;
    void OnOK() override;
    void OnCancel() override;
    afx_msg void OnKeywordChanged();
    afx_msg void OnClearSearch();
    afx_msg void OnOpenResult();
    afx_msg void OnTimer(UINT_PTR timerId);
    afx_msg void OnResultDoubleClick(NMHDR* header, LRESULT* result);
    afx_msg void OnSelectionChanged(NMHDR* header, LRESULT* result);
    DECLARE_MESSAGE_MAP()

private:
    void RefreshResults();
    CString m_keyword;
    CEdit m_keywordEdit;
    CListCtrl m_resultList;
    bool m_ready = false;
    std::vector<std::shared_ptr<PasswordColumnInfo>> m_results;
};
