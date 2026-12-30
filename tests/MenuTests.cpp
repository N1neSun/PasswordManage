#include <afxwin.h>
#include <afxcontrolbars.h>
#include <afxpriv.h>
#include "../PasswordManage/MainFrm.h"
#include "../PasswordManage/resource.h"
#include "../PasswordManage/CSetSysncDlg.h"
#include "../PasswordManage/CVersionsDlg.h"
#include "../PasswordManage/util.h"
#include <stdexcept>

extern void Check(bool condition, const char* message);
// This hidden frame has no documents, vault, credentials or synchronization task.
CTabView* g_pTabView = nullptr;

namespace
{
class MenuFrame : public CMainFrame
{
public:
    void PostNcDestroy() override {} // Fixture owns the frame on the stack.
    bool TrackingMatches() const { return m_nIDTracking == m_nIDLastMessage; }
    void ExpectCommand(UINT command) { m_nIDTracking = command; }
    UINT LastMessage() const { return m_nIDLastMessage; }
    void Stage(SyncStage stage)
    {
        SyncEvent event;
        event.stage = stage;
        event.error = "simulated connection failure";
        SetSyncStatus(event);
    }
    bool StatusMatches() const { return m_wndStatusBar.GetPaneText(0) == m_syncStatus; }
};

class FrameCleanup
{
public:
    explicit FrameCleanup(MenuFrame& frame) : m_frame(frame), m_previous(AfxGetApp()->m_pMainWnd)
    {
        AfxGetApp()->m_pMainWnd = &frame;
    }
    ~FrameCleanup()
    {
        AfxGetApp()->m_pMainWnd = m_previous;
        if (m_frame.GetSafeHwnd())
            m_frame.DestroyWindow();
    }
private:
    MenuFrame& m_frame;
    CWnd* m_previous;
};
}

void CheckMenuStatus()
{
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_WIN95_CLASSES};
    Check(InitCommonControlsEx(&controls) != FALSE, "Cannot initialize menu test controls");
    MenuFrame frame;
    FrameCleanup cleanup(frame);
    Check(frame.LoadFrame(IDR_MAINFRAME, WS_OVERLAPPEDWINDOW | FWS_ADDTOTITLE) != FALSE,
          "Cannot create hidden production frame for menu regression");
    frame.KillTimer(1);
    frame.KillTimer(2);
    Check(!frame.IsWindowVisible(), "Menu regression fixture must stay hidden");

    // Check framework bookkeeping before entering the assertion path. This fails
    // cleanly with the old handler instead of displaying a runtime assertion box.
    frame.ExpectCommand(ID_EDIT_FIND);
    frame.SendMessage(WM_SETMESSAGESTRING, ID_EDIT_FIND, 0);
    Check(frame.TrackingMatches() && frame.LastMessage() == ID_EDIT_FIND,
          "Menu prompt did not update MFC tracking state (winfrm.cpp:1707 regression)");
    Check(frame.StatusMatches(), "Menu prompt replaced the synchronization status");

    {
        CSetSysnc settings(std::string(32, 'k'));
        Check(settings.Create(IDD_DIALOG_SYSNC, &frame) != FALSE, "Cannot create hidden synchronization settings");
        auto* type = static_cast<CComboBox*>(settings.GetDlgItem(IDC_COMBO_SYNC_TYPE));
        CString option;
        Check(type->GetCount() == 2, "Synchronization backend list contains missing or duplicate options");
        type->GetLBText(0, option); Check(option == "WebDAV", "WebDAV option is missing");
        type->GetLBText(1, option); Check(option == "AWS-S3", "AWS-S3 option is missing");
        auto select = [&](int index) {
            type->SetCurSel(index);
            settings.SendMessage(WM_COMMAND, MAKEWPARAM(IDC_COMBO_SYNC_TYPE, CBN_SELCHANGE), reinterpret_cast<LPARAM>(type->GetSafeHwnd()));
        };
        select(1);
        Check((settings.GetDlgItem(IDC_EDIT_S3_BUCKET)->GetStyle() & WS_VISIBLE) != 0, "S3 configuration fields are hidden");
        settings.SetDlgItemText(IDC_EDIT_WEBDAVUSER, "fictional-S3-access");
        settings.SetDlgItemText(IDC_EDIT_S3_BUCKET, "test-bucket");
        select(0);
        Check((settings.GetDlgItem(IDC_EDIT_S3_BUCKET)->GetStyle() & WS_VISIBLE) == 0, "WebDAV shows S3-only fields");
        settings.SetDlgItemText(IDC_EDIT_WEBDAVUSER, "fictional-DAV-user");
        select(1);
        settings.GetDlgItemText(IDC_EDIT_WEBDAVUSER, option);
        Check(option == "fictional-S3-access", "Switching backends lost the S3 credentials draft");
        settings.GetDlgItemText(IDC_EDIT_S3_BUCKET, option);
        Check(option == "test-bucket", "Switching backends lost the bucket draft");
        for (int id : {IDC_EDIT_WEBDAVPASSWORD, IDC_EDIT_S3_TOKEN, IDC_EDIT_SYNC_PASSPHRASE, IDC_EDIT_PREVIOUS_PASSPHRASE})
            Check((settings.GetDlgItem(id)->GetStyle() & ES_PASSWORD) != 0, "A credential edit is not masked");
        settings.DestroyWindow();
    }

    CMenu* menu = frame.GetMenu();
    Check(menu != nullptr, "Production menu resource was not loaded");
    for (const auto stage : {SyncStage::Idle, SyncStage::Downloading, SyncStage::Uploading,
                             SyncStage::Succeeded, SyncStage::Failed})
    {
        frame.Stage(stage);
        for (int popup = 0; popup < menu->GetMenuItemCount(); ++popup)
        {
            frame.SendMessage(WM_MENUSELECT, MAKEWPARAM(popup, MF_POPUP),
                              reinterpret_cast<LPARAM>(menu->GetSafeHmenu()));
            frame.SendMessage(WM_ENTERIDLE, MSGF_MENU, 0);
            Check(frame.TrackingMatches() && frame.StatusMatches(),
                  "Opening a top-level menu broke framework tracking or synchronization status");
        }
        for (UINT command : {ID_EDIT_FIND, ID_Menu_SYSNC, ID_VIEW_TOOLBAR, ID_APP_ABOUT, ID_SYNC_CONFLICTS, ID_RECORD_HISTORY})
        {
            frame.SendMessage(WM_MENUSELECT, MAKEWPARAM(command, 0),
                              reinterpret_cast<LPARAM>(menu->GetSafeHmenu()));
            frame.SendMessage(WM_ENTERIDLE, MSGF_MENU, 0);
            Check(frame.TrackingMatches() && frame.StatusMatches(),
                  "Selecting a menu command broke framework tracking or synchronization status");
        }
        const UINT previousId = frame.LastMessage();
        const char prompt[] = "temporary toolbar prompt";
        Check(frame.SendMessage(WM_SETMESSAGESTRING, 0, reinterpret_cast<LPARAM>(prompt)) == previousId,
              "Status handler did not preserve the framework return value");
        Check(frame.TrackingMatches() && frame.LastMessage() == 0 && frame.StatusMatches(),
              "Explicit toolbar text broke tracking or synchronization status");
        frame.SendMessage(WM_MENUSELECT, MAKEWPARAM(0, 0xffff), 0);
        Check(frame.TrackingMatches() && frame.StatusMatches(),
              "Closing a menu broke tracking or synchronization status");
    }
}

void CheckVersionWindows(const std::string& key)
{
    MenuFrame frame;
    FrameCleanup cleanup(frame);
    Check(frame.LoadFrame(IDR_MAINFRAME, WS_OVERLAPPEDWINDOW | FWS_ADDTOTITLE) != FALSE,
          "Cannot create hidden version-management frame");
    frame.KillTimer(1); frame.KillTimer(2);
    CVersionsDlg history(true, key, "history-feature", &frame);
    Check(history.Create(IDD_VERSIONS, &frame) != FALSE, "Cannot create editing history dialog");
    auto* list = static_cast<CListCtrl*>(history.GetDlgItem(IDC_LIST_VERSIONS));
    Check(list->GetItemCount() >= 4, "History window omitted stored versions");
    CString details;
    history.GetDlgItemText(IDC_EDIT_VERSION_LOCAL, details);
    Check(details.Find("******") >= 0 && details.Find("first historical password") < 0,
          "History window showed a password by default");
    history.CheckDlgButton(IDC_CHECK_VERSION_PASSWORD, BST_CHECKED);
    history.SendMessage(WM_COMMAND, MAKEWPARAM(IDC_CHECK_VERSION_PASSWORD, BN_CLICKED),
                        reinterpret_cast<LPARAM>(history.GetDlgItem(IDC_CHECK_VERSION_PASSWORD)->GetSafeHwnd()));
    history.GetDlgItemText(IDC_EDIT_VERSION_LOCAL, details);
    Check(details.Find("first historical password") >= 0, "History show-password control failed");
    history.DestroyWindow();
    CVersionsDlg conflicts(false, key, "", &frame);
    Check(conflicts.Create(IDD_VERSIONS, &frame) != FALSE, "Cannot create conflict dialog");
    Check((conflicts.GetDlgItem(IDC_BUTTON_VERSION_REMOTE)->GetStyle() & WS_VISIBLE) != 0 &&
              (conflicts.GetDlgItem(IDC_BUTTON_VERSION_BOTH)->GetStyle() & WS_VISIBLE) != 0,
          "Conflict resolution choices are missing");
    conflicts.DestroyWindow();
}
