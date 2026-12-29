
// MainFrm.h: CMainFrame 类的接口
//

#pragma once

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
	afx_msg void OnUpdateFind(CCmdUI* command);
	CString m_searchKeyword;
	afx_msg void OnExportXshell();
	afx_msg void OnTimer(UINT_PTR timerId);
	bool m_autoSyncRunning = false;
	DECLARE_MESSAGE_MAP()

};


