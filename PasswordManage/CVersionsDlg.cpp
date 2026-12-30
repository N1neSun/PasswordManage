#include <afxcontrolbars.h>
#include "CVersionsDlg.h"
#include "RecordVersions.h"
#include "MainFrm.h"
#include "util.h"

namespace
{
CString Text(UINT id) { CString text; text.LoadString(id); return text; }
CString DisplayTime(long long milliseconds)
{
    return CTime(static_cast<time_t>(milliseconds / 1000)).Format("%Y-%m-%d %H:%M:%S");
}
CString Reason(const std::string& reason)
{
    if (reason == "created") return Text(IDS_HISTORY_CREATED);
    if (reason == "edited") return Text(IDS_HISTORY_EDITED);
    if (reason == "deleted") return Text(IDS_HISTORY_DELETED);
    if (reason == "previous-version") return Text(IDS_HISTORY_PREVIOUS);
    if (reason == "conflict-local") return Text(IDS_VERSION_LOCAL);
    if (reason == "conflict-remote") return Text(IDS_VERSION_REMOTE);
    return Text(IDS_HISTORY_SYNC);
}
}

CVersionsDlg::CVersionsDlg(bool history, std::string key, std::string recordId, CWnd* parent)
    : CDialogEx(IDD_VERSIONS, parent), m_history(history), m_key(std::move(key)), m_recordId(std::move(recordId)) {}

BEGIN_MESSAGE_MAP(CVersionsDlg, CDialogEx)
    ON_BN_CLICKED(IDC_BUTTON_VERSION_REFRESH, &CVersionsDlg::OnRefresh)
    ON_BN_CLICKED(IDC_BUTTON_VERSION_LOCAL, &CVersionsDlg::OnLocal)
    ON_BN_CLICKED(IDC_BUTTON_VERSION_REMOTE, &CVersionsDlg::OnRemote)
    ON_BN_CLICKED(IDC_BUTTON_VERSION_BOTH, &CVersionsDlg::OnBoth)
    ON_BN_CLICKED(IDC_CHECK_VERSION_PASSWORD, &CVersionsDlg::OnShowPassword)
    ON_NOTIFY(LVN_ITEMCHANGED, IDC_LIST_VERSIONS, &CVersionsDlg::OnSelection)
    ON_WM_TIMER()
END_MESSAGE_MAP()

void CVersionsDlg::DoDataExchange(CDataExchange* dx)
{
    CDialogEx::DoDataExchange(dx);
    DDX_Control(dx, IDC_LIST_VERSIONS, m_list);
}
BOOL CVersionsDlg::OnInitDialog()
{
    try
    {
        CDialogEx::OnInitDialog();
        SetWindowText(Text(m_history ? IDS_VERSION_HISTORY : IDS_VERSION_CONFLICTS));
        m_list.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
        CClientDC dc(this); const int dpi = dc.GetDeviceCaps(LOGPIXELSX);
        m_list.InsertColumn(0, Text(IDS_VERSION_NAME), LVCFMT_LEFT, MulDiv(180, dpi, 96));
        m_list.InsertColumn(1, Text(IDS_VERSION_TIME), LVCFMT_LEFT, MulDiv(170, dpi, 96));
        m_list.InsertColumn(2, Text(m_history ? IDS_VERSION_ACTION : IDS_VERSION_RECORD), LVCFMT_LEFT, MulDiv(260, dpi, 96));
        if (m_history)
        {
            SetDlgItemText(IDC_BUTTON_VERSION_LOCAL, Text(IDS_VERSION_RESTORE_BUTTON));
            SetDlgItemText(IDC_STATIC_VERSION_LOCAL, Text(IDS_VERSION_HISTORY));
            for (int id : {IDC_BUTTON_VERSION_REMOTE, IDC_BUTTON_VERSION_BOTH, IDC_EDIT_VERSION_REMOTE, IDC_STATIC_VERSION_REMOTE})
                GetDlgItem(id)->ShowWindow(SW_HIDE);
            CRect left, right;
            GetDlgItem(IDC_EDIT_VERSION_LOCAL)->GetWindowRect(left); ScreenToClient(left);
            GetDlgItem(IDC_EDIT_VERSION_REMOTE)->GetWindowRect(right); ScreenToClient(right);
            left.right = right.right; GetDlgItem(IDC_EDIT_VERSION_LOCAL)->MoveWindow(left);
        }
        auto& db = SqliteDatabase::GetDBController(); db.ConfigureHistoryKey(m_key);
        Reload(); SetTimer(1, 500, nullptr);
        return TRUE;
    }
    catch (const std::exception& error)
    {
        ::MessageBoxA(m_hWnd, error.what(), "PasswordManage", MB_OK | MB_ICONERROR);
        EndDialog(IDCANCEL); return FALSE;
    }
}

void CVersionsDlg::Reload()
{
    m_ready = false;
    m_list.DeleteAllItems();
    auto& db = SqliteDatabase::GetDBController();
    std::vector<std::shared_ptr<PasswordColumnInfo>> records;
    db.GetPasswordInfoList(records, true);
    std::map<std::string, std::string> names;
    for (const auto& record : records) names[record->PasswordId] = record->Name;
    if (m_history) m_versions = db.ListHistory(m_recordId);
    else m_conflicts = db.ListConflicts();
    const auto count = m_history ? m_versions.size() : m_conflicts.size();
    for (size_t i = 0; i < count; ++i)
    {
        const auto id = m_history ? m_versions[i].passwordId : m_conflicts[i].passwordId;
        const auto time = m_history ? m_versions[i].createdAt : m_conflicts[i].createdAt;
        const auto name = names.count(id) ? names.at(id) : id;
        const int row = m_list.InsertItem(static_cast<int>(i), name.c_str());
        m_list.SetItemText(row, 1, DisplayTime(time));
        m_list.SetItemText(row, 2, m_history ? Reason(m_versions[i].reason) : CString(id.c_str()));
    }
    CString status;
    status.Format(Text(m_history ? IDS_VERSION_HISTORY_COUNT : IDS_VERSION_CONFLICT_COUNT).GetString(), static_cast<unsigned int>(count));
    SetDlgItemText(IDC_STATIC_VERSION_COUNT, status);
    m_ready = true;
    if (count) m_list.SetItemState(0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ShowSelection();
}

CString CVersionsDlg::Preview(const std::string& snapshot)
{
    const auto record = OpenRecordVersion(snapshot, m_key);
    const auto password = IsDlgButtonChecked(IDC_CHECK_VERSION_PASSWORD) == BST_CHECKED ?
                          DecryptPassword(m_key, record.Password) : std::string("******");
    CString result;
    result.Format(Text(IDS_VERSION_DETAILS).GetString(), record.Name.c_str(), record.Username.c_str(), password.c_str(),
        record.GroupName.c_str(), record.Url.c_str(), Text(record.Isdelete ? IDS_VERSION_DELETED : IDS_VERSION_ALIVE).GetString(),
        record.ModifiedAt, record.Notes.c_str());
    return result;
}
void CVersionsDlg::ShowSelection()
{
    if (!m_ready) return;
    const int index = m_list.GetNextItem(-1, LVNI_SELECTED);
    if (index < 0)
    {
        SetDlgItemText(IDC_EDIT_VERSION_LOCAL, Text(IDS_VERSION_NONE));
        SetDlgItemText(IDC_EDIT_VERSION_REMOTE, "");
    }
    else if (m_history)
        SetDlgItemText(IDC_EDIT_VERSION_LOCAL, Preview(m_versions.at(index).snapshot));
    else
    {
        SetDlgItemText(IDC_EDIT_VERSION_LOCAL, Preview(m_conflicts.at(index).localSnapshot));
        SetDlgItemText(IDC_EDIT_VERSION_REMOTE, Preview(m_conflicts.at(index).remoteSnapshot));
    }
    UpdateButtons();
}
void CVersionsDlg::UpdateButtons()
{
    const auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd());
    const BOOL enabled = m_list.GetNextItem(-1, LVNI_SELECTED) >= 0 && (!frame || !frame->IsSyncRunning());
    for (int id : {IDC_BUTTON_VERSION_LOCAL, IDC_BUTTON_VERSION_REMOTE, IDC_BUTTON_VERSION_BOTH}) GetDlgItem(id)->EnableWindow(enabled);
}
void CVersionsDlg::Resolve(ConflictChoice choice)
{
    RunWithErrorDialog([&]() {
        const auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd());
        if (frame && frame->IsSyncRunning()) return;
        const int index = m_list.GetNextItem(-1, LVNI_SELECTED);
        if (index < 0) return;
        auto& db = SqliteDatabase::GetDBController();
        if (m_history)
        {
            if (AfxMessageBox(IDS_VERSION_RESTORE_CONFIRM, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
            db.RestoreHistory(m_versions.at(index).id);
        }
        else db.ResolveConflict(m_conflicts.at(index).id, choice);
        m_changed = true;
        if (auto* owner = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd())) owner->RequestRecordRefresh();
        Reload();
    });
}
void CVersionsDlg::OnRefresh() { RunWithErrorDialog([&]() { Reload(); }); }
void CVersionsDlg::OnLocal() { Resolve(ConflictChoice::Local); }
void CVersionsDlg::OnRemote() { Resolve(ConflictChoice::Remote); }
void CVersionsDlg::OnBoth() { Resolve(ConflictChoice::KeepBoth); }
void CVersionsDlg::OnShowPassword() { RunWithErrorDialog([&]() { ShowSelection(); }); }
void CVersionsDlg::OnSelection(NMHDR*, LRESULT* result) { *result = 0; RunWithErrorDialog([&]() { ShowSelection(); }); }
void CVersionsDlg::OnTimer(UINT_PTR timer) { if (timer == 1) UpdateButtons(); else CDialogEx::OnTimer(timer); }
void CVersionsDlg::OnOK() { OnLocal(); }
