#include "pch.h"
#include "MainFrm.h"
#include "PasswordManage.h"
#include "CPasswordView.h"
#include "SyncPassword.h"
#include "S3Support.h"
#include "util.h"
#include <afxpriv.h>

extern CTabView* g_pTabView;
namespace
{
constexpr UINT_PTR AutoSyncTimer = 1;
constexpr UINT_PTR SyncPollTimer = 2;
}

bool CMainFrame::StartManualSync(std::map<std::string, std::string> options,
                                const std::string& key, bool testOnly, const std::string& previousPassphrase)
{
    return StartBackgroundSync(false, std::move(options), key, testOnly, previousPassphrase);
}

bool CMainFrame::StartBackgroundSync(bool automatic, std::map<std::string, std::string> options,
                                    const std::string& key, bool testOnly, const std::string& previousPassphrase)
{
    OnSyncEvent(0, 0);
    if (m_closing || m_syncWorker.IsRunning())
        return false;
    try
    {
        // Initialize/migrate the vault on its owning UI thread, never in the worker.
        SqliteDatabase::GetDBController();
        const HWND window = m_hWnd;
        const bool started = m_syncWorker.Start(
            [automatic, options = std::move(options), key, testOnly, previousPassphrase](
                const std::shared_ptr<SyncControl>& control, const BackgroundSync::Progress& progress) {
                SyncPassword sync(options, Option(options, "auto_sync") == "1" ? 1 : 0, key);
                SyncEvent result;
                try
                {
                    control->Check();
                    if (automatic)
                    {
                        progress(SyncStage::LoadingSettings);
                        if (!sync.ReadSysncConfig())
                        {
                            result.stage = SyncStage::NotConfigured;
                            return result;
                        }
                        control->Check();
                        if (!sync.m_bAutoSync)
                        {
                            result.stage = SyncStage::Disabled;
                            return result;
                        }
                    }
                    if (!previousPassphrase.empty())
                    {
                        sync.RotatePassphrase(previousPassphrase, control, progress);
                        result.stage = SyncStage::MigrationSucceeded;
                    }
                    else if (testOnly)
                    {
                        progress(SyncStage::TestingConnection);
                        if (!sync.TestConnection(control))
                            throw std::runtime_error("Sync server rejected the connection test. Check the endpoint, credentials and permissions.");
                        result.stage = SyncStage::ConnectionSucceeded;
                    }
                    else
                    {
                        sync.RunSync(control, progress);
                        result.stage = sync.HasPendingLocalChanges() ? SyncStage::LocalChangesPending
                                                                    : SyncStage::Succeeded;
                    }
                }
                catch (const std::exception& error)
                {
                    result.stage = SyncStage::Failed;
                    result.error = error.what();
                    if (sync.HasConflicts()) result.stage = SyncStage::Conflicts;
                    try { control->Check(); }
                    catch (const SyncCancelled&) { result.stage = SyncStage::Cancelled; result.error.clear(); }
                }
                result.refreshViews = sync.LocalDatabaseChanged();
                return result;
            },
            [window]() { ::PostMessage(window, WM_SYNC_EVENT, 0, 0); });
        if (started)
        {
            SyncEvent initial;
            initial.stage = automatic ? SyncStage::LoadingSettings :
                            (testOnly ? SyncStage::TestingConnection : SyncStage::Merging);
            SetSyncStatus(initial);
            SetTimer(SyncPollTimer, 200, nullptr);
            NotifySyncDialog();
        }
        return started;
    }
    catch (const std::exception& error)
    {
        SyncEvent failure;
        failure.stage = SyncStage::Failed;
        failure.error = error.what();
        SetSyncStatus(failure);
        NotifySyncDialog();
        return false;
    }
}

void CMainFrame::SetSyncStatus(const SyncEvent& event)
{
    UINT textId = IDS_SYNC_IDLE;
    switch (event.stage)
    {
    case SyncStage::LoadingSettings: textId = IDS_SYNC_LOADING; break;
    case SyncStage::TestingConnection: textId = IDS_SYNC_TESTING; break;
    case SyncStage::Downloading: textId = IDS_SYNC_DOWNLOADING; break;
    case SyncStage::Merging: textId = IDS_SYNC_MERGING; break;
    case SyncStage::BackingUp: textId = IDS_SYNC_BACKING_UP; break;
    case SyncStage::Uploading: textId = IDS_SYNC_UPLOADING; break;
    case SyncStage::Applying: textId = IDS_SYNC_APPLYING; break;
    case SyncStage::SavingSnapshot: textId = IDS_SYNC_SNAPSHOT; break;
    case SyncStage::Succeeded: textId = IDS_SYNC_SUCCEEDED; break;
    case SyncStage::ConnectionSucceeded: textId = IDS_SYNC_CONNECTION_OK; break;
    case SyncStage::LocalChangesPending: textId = IDS_SYNC_LOCAL_PENDING; break;
    case SyncStage::Failed: textId = IDS_SYNC_FAILED; break;
    case SyncStage::Cancelled: textId = IDS_SYNC_CANCELLED; break;
    case SyncStage::Disabled: textId = IDS_SYNC_DISABLED; break;
    case SyncStage::NotConfigured: textId = IDS_SYNC_NOT_CONFIGURED; break;
    case SyncStage::Conflicts: textId = IDS_SYNC_CONFLICTS; break;
    case SyncStage::MigrationSucceeded: textId = IDS_SYNC_MIGRATED; break;
    default: break;
    }
    CString text;
    text.LoadString(textId);
    if (event.stage == SyncStage::Failed)
        m_syncStatus.Format(text.GetString(), event.error.c_str());
    else if (event.stage == SyncStage::Succeeded || event.stage == SyncStage::ConnectionSucceeded ||
             event.stage == SyncStage::LocalChangesPending)
        m_syncStatus.Format(text.GetString(), CTime::GetCurrentTime().Format("%H:%M:%S").GetString());
    else
        m_syncStatus = text;
    if (m_closing)
        m_syncStatus.LoadString(IDS_SYNC_CLOSING);
    if (m_wndStatusBar.GetSafeHwnd())
    {
        m_wndStatusBar.SetPaneText(0, m_syncStatus);
        m_wndStatusBar.SetTipText(0, m_syncStatus);
    }
}

LRESULT CMainFrame::OnSyncEvent(WPARAM, LPARAM)
{
    SyncEvent event;
    if (m_syncWorker.TakeEvent(event))
    {
        SetSyncStatus(event);
        m_refreshPending = m_refreshPending || event.refreshViews;
        if (event.completed)
        {
            m_syncWorker.JoinCompleted();
            NotifySyncDialog();
            if (m_closing)
                PostMessage(WM_CLOSE);
        }
    }
    RefreshAfterSync();
    return 0;
}

void CMainFrame::RefreshAfterSync()
{
    // Modal editors may still hold list item pointers. Keep them alive until they close.
    if (!m_refreshPending || m_closing || !IsWindowEnabled())
        return;
    GUITHREADINFO gui = {sizeof(gui)};
    if (GetGUIThreadInfo(GetCurrentThreadId(), &gui) &&
        (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)))
        return;
    if (!g_pTabView || g_pTabView->GetTabControl().GetTabsNum() == 0)
    {
        m_refreshPending = false;
        return;
    }
    try
    {
        auto* view = DYNAMIC_DOWNCAST(CPasswordView, g_pTabView->GetTabControl().GetTabWnd(0));
        if (view)
        {
            view->DeleteALLPasswordInfo();
            view->LoadPasswordInfo();
        }
        m_refreshPending = false;
    }
    catch (const std::exception& error)
    {
        m_refreshPending = false;
        SyncEvent failure;
        failure.stage = SyncStage::Failed;
        failure.error = std::string("Cannot refresh the password list: ") + error.what();
        SetSyncStatus(failure);
    }
}

void CMainFrame::OnTimer(UINT_PTR timerId)
{
    if (timerId == SyncPollTimer)
    {
        OnSyncEvent(0, 0);
        if (m_closing && !m_syncWorker.IsRunning())
            PostMessage(WM_CLOSE);
        else if (!m_syncWorker.IsRunning() && !m_refreshPending)
            KillTimer(SyncPollTimer);
        return;
    }
    if (timerId != AutoSyncTimer)
    {
        CMDIFrameWnd::OnTimer(timerId);
        return;
    }
    SetTimer(AutoSyncTimer, 5 * 60 * 1000, nullptr);
    if (m_closing || m_syncWorker.IsRunning())
        return;
    if (!IsWindowEnabled())
    {
        SetTimer(AutoSyncTimer, 5000, nullptr);
        return;
    }
    const auto* app = static_cast<CPasswordManageApp*>(AfxGetApp());
    StartBackgroundSync(true, {}, app->m_strKey.substr(strlen(SIGN)), false);
}

void CMainFrame::AttachSyncDialog(HWND window)
{
    m_syncDialogWindow = window;
    NotifySyncDialog();
}

void CMainFrame::RequestRecordRefresh()
{
    m_refreshPending = true;
    RefreshAfterSync();
    if (m_refreshPending) SetTimer(SyncPollTimer, 200, nullptr);
}

void CMainFrame::DetachSyncDialog(HWND window)
{
    if (m_syncDialogWindow == window)
        m_syncDialogWindow = nullptr;
}

void CMainFrame::NotifySyncDialog()
{
    if (::IsWindow(m_syncDialogWindow))
        ::PostMessage(m_syncDialogWindow, WM_SYNC_STATE, 0, 0);
}

void CMainFrame::OnUpdateSyncStatus(CCmdUI* command)
{
    command->Enable(TRUE);
    command->SetText(m_syncStatus);
}

LRESULT CMainFrame::OnSetMessageString(WPARAM wParam, LPARAM lParam)
{
    // MFC must update its menu tracking IDs and WF_NOPOPMSG bookkeeping first.
    const LRESULT previousId = CMDIFrameWnd::OnSetMessageString(wParam, lParam);
    // Then restore the dedicated synchronization text in the left status pane.
    if (m_wndStatusBar.GetSafeHwnd())
        m_wndStatusBar.SetPaneText(0, m_syncStatus);
    return previousId;
}

void CMainFrame::OnClose()
{
    KillTimer(AutoSyncTimer);
    if (m_syncWorker.IsRunning())
    {
        m_closing = true;
        m_syncWorker.Cancel();
        SyncEvent status;
        SetSyncStatus(status);
        NotifySyncDialog();
        SetTimer(SyncPollTimer, 100, nullptr);
        return;
    }
    m_syncWorker.JoinCompleted();
    CMDIFrameWnd::OnClose();
}
