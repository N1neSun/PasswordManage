
// MainFrm.h: CMainFrame 类的接口
//

#pragma once
#include "BackgroundSync.h"
#include <map>

constexpr UINT WM_SYNC_EVENT = WM_APP + 0x141;
constexpr UINT WM_SYNC_STATE = WM_APP + 0x142;

#define CMDIFrameWnd CMDIFrameWndEx

class CMainFrame : public CMDIFrameWnd
{
	DECLARE_DYNAMIC(CMainFrame)
public:
	CMainFrame() noexcept;

	// 特性
public:

	// 操作
public:

	// 重写
public:
	virtual BOOL PreCreateWindow(CREATESTRUCT& cs);

	// 实现
public:
	virtual ~CMainFrame();
	bool StartManualSync(std::map<std::string, std::string> options, const std::string& key, bool testOnly = false, const std::string& previousPassphrase = "" );
	void RequestRecordRefresh();
	bool IsSyncRunning() const { return m_syncWorker.IsRunning(); }
	void AttachSyncDialog(HWND window);
	void DetachSyncDialog(HWND window);
#ifdef _DEBUG
	virtual void AssertValid() const;
	virtual void Dump(CDumpContext& dc) const;
#endif

protected:  // 控件条嵌入成员
	CMFCMenuBar	m_wndMenuBar;
	CMFCStatusBar	m_wndStatusBar;
	CMFCToolBar	m_wndToolBar;

	// 生成的消息映射函数
protected:
	afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
	afx_msg void OnRandPassword();
	afx_msg void OnSyncSettings();
	afx_msg void OnFind();
	afx_msg void OnSyncConflicts();
	afx_msg void OnRecordHistory();
	afx_msg void OnUpdateFind(CCmdUI* command);
	CString m_searchKeyword;
	afx_msg void OnExportXshell();
	afx_msg void OnTimer(UINT_PTR timerId);
	bool StartBackgroundSync(bool automatic, std::map<std::string, std::string> options, const std::string& key, bool testOnly, const std::string& previousPassphrase = "");
    void SetSyncStatus(const SyncEvent& event);
    void RefreshAfterSync();
    void NotifySyncDialog();
    afx_msg LRESULT OnSyncEvent(WPARAM, LPARAM);
    afx_msg LRESULT OnSetMessageString(WPARAM, LPARAM);
    afx_msg void OnUpdateSyncStatus(CCmdUI* command);
    afx_msg void OnClose();
    BackgroundSync m_syncWorker;
    CString m_syncStatus;
    HWND m_syncDialogWindow = nullptr;
    bool m_closing = false;
    bool m_refreshPending = false;
	DECLARE_MESSAGE_MAP()

};


