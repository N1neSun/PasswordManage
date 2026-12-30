#include <afxwin.h>
#include <afxcontrolbars.h>
#include "CSetSysncDlg.h"
#include "PasswordManage.h"
#include "MainFrm.h"
#include "SyncPassword.h"
#include "S3Support.h"
#include "util.h"

IMPLEMENT_DYNAMIC(CSetSysnc, CDialogEx)
CSetSysnc::CSetSysnc() : CSetSysnc(static_cast<CPasswordManageApp*>(AfxGetApp())->m_strKey.substr(strlen(SIGN))) {}
CSetSysnc::CSetSysnc(const std::string& appKey) : CDialogEx(IDD_DIALOG_SYSNC)
{
    m_strAppKey = appKey;
    m_bAutoSync = FALSE;
}
CSetSysnc::~CSetSysnc() = default;

BEGIN_MESSAGE_MAP(CSetSysnc, CDialogEx)
    ON_COMMAND(IDOK, OnOK)
    ON_WM_DESTROY()
    ON_MESSAGE(WM_SYNC_STATE, &CSetSysnc::OnSyncState)
    ON_BN_CLICKED(IDC_BUTTON_TESTURL, &CSetSysnc::OnBnClickedButtonTesturl)
    ON_BN_CLICKED(IDC_BUTTON_APPLY, &CSetSysnc::OnBnClickedButtonApply)
    ON_BN_CLICKED(IDC_BUTTON_SYSNC, &CSetSysnc::OnBnClickedButtonSysnc)
    ON_BN_CLICKED(IDC_BUTTON_ROTATE_PASSPHRASE, &CSetSysnc::OnRotatePassphrase)
    ON_CBN_SELCHANGE(IDC_COMBO_SYNC_TYPE, &CSetSysnc::OnBackendChanged)
END_MESSAGE_MAP()

void CSetSysnc::DoDataExchange(CDataExchange* dx)
{
    CDialogEx::DoDataExchange(dx);
    DDX_Control(dx, IDC_EDIT_WEBDAVURL, m_WebDavUrlEdit);
    DDX_Control(dx, IDC_EDIT_WEBDAVUSER, m_WebDavUserEdit);
    DDX_Control(dx, IDC_EDIT_WEBDAVPASSWORD, m_WebDavPasswordEdit);
    DDX_Control(dx, IDC_BUTTON_TESTURL, m_CheckTestButton);
    DDX_Control(dx, IDC_CHECK_AUTOSYSNC, m_CheckAutoButton);
    DDX_Control(dx, IDC_BUTTON_SYSNC, m_SysncButton);
    DDX_Control(dx, IDC_BUTTON_APPLY, m_ApplyButton);
    DDX_Text(dx, IDC_EDIT_WEBDAVURL, m_strWebDavUrl);
    DDX_Text(dx, IDC_EDIT_WEBDAVUSER, m_strWebDavUser);
    DDX_Text(dx, IDC_EDIT_WEBDAVPASSWORD, m_strWebDavPassword);
    DDX_Text(dx, IDC_EDIT_S3_REGION, m_region);
    DDX_Text(dx, IDC_EDIT_S3_BUCKET, m_bucket);
    DDX_Text(dx, IDC_EDIT_S3_KEY, m_objectKey);
    DDX_Text(dx, IDC_EDIT_S3_TOKEN, m_sessionToken);
    DDX_Text(dx, IDC_EDIT_SYNC_PASSPHRASE, m_passphrase);
    DDX_Text(dx, IDC_EDIT_PREVIOUS_PASSPHRASE, m_previousPassphrase);
    DDX_Text(dx, IDC_EDIT_CA_FILE, m_caFile);
}

BOOL CSetSysnc::OnInitDialog()
{
    try
    {
        CDialogEx::OnInitDialog();
        auto* type = static_cast<CComboBox*>(GetDlgItem(IDC_COMBO_SYNC_TYPE));
        type->ResetContent(); type->AddString("WebDAV"); type->AddString("AWS-S3");
        SyncPassword settings({}, 0, m_strAppKey);
        if (settings.ReadSysncConfig())
        {
            m_WebDavOptions = settings.m_WebDavOptions;
            m_bAutoSync = settings.m_bAutoSync;
        }
        m_savedPassphrase = Option(m_WebDavOptions, "sync_passphrase");
        // A malformed saved endpoint must remain editable in the settings dialog.
        try { if (!m_WebDavOptions.empty()) m_savedStorageId = SyncStorageId(m_WebDavOptions); }
        catch (const std::exception&) { m_savedStorageId.clear(); }
        m_backend = IsS3(m_WebDavOptions) ? 1 : 0;
        PopulateFields();
        m_ready = true;
        if (auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd())) frame->AttachSyncDialog(m_hWnd);
        OnSyncState(0, 0);
        return TRUE;
    }
    catch (const std::exception& error)
    {
        ::MessageBoxA(m_hWnd, error.what(), "PasswordManage", MB_OK | MB_ICONERROR);
        EndDialog(IDCANCEL); return FALSE;
    }
}

void CSetSysnc::CaptureFields()
{
    if (!UpdateData(TRUE)) return;
    auto& options = m_WebDavOptions;
    options["backend"] = m_backend ? "s3" : "webdav";
    if (m_backend)
    {
        options["s3_endpoint"] = m_strWebDavUrl.GetString();
        options["s3_access_key"] = m_strWebDavUser.GetString();
        options["s3_secret_key"] = m_strWebDavPassword.GetString();
        options["s3_region"] = m_region.GetString(); options["s3_bucket"] = m_bucket.GetString();
        options["s3_key"] = m_objectKey.GetString(); options["s3_session_token"] = m_sessionToken.GetString();
    }
    else
    {
        options["webdav_hostname"] = m_strWebDavUrl.GetString();
        options["webdav_username"] = m_strWebDavUser.GetString();
        options["webdav_password"] = m_strWebDavPassword.GetString();
    }
    options["sync_passphrase"] = m_passphrase.GetString();
    options["ca_bundle"] = m_caFile.GetString();
    m_bAutoSync = m_CheckAutoButton.GetCheck() == BST_CHECKED;
    options["auto_sync"] = m_bAutoSync ? "1" : "0";
}

void CSetSysnc::PopulateFields()
{
    const bool wasReady = m_ready; m_ready = false;
    m_WebDavOptions["backend"] = m_backend ? "s3" : "webdav";
    const auto& options = m_WebDavOptions;
    m_strWebDavUrl = Option(options, m_backend ? "s3_endpoint" : "webdav_hostname").c_str();
    m_strWebDavUser = Option(options, m_backend ? "s3_access_key" : "webdav_username").c_str();
    m_strWebDavPassword = Option(options, m_backend ? "s3_secret_key" : "webdav_password").c_str();
    m_region = Option(options, "s3_region", "us-east-1").c_str();
    m_bucket = Option(options, "s3_bucket").c_str(); m_objectKey = Option(options, "s3_key", REMOTEFILE).c_str();
    m_sessionToken = Option(options, "s3_session_token").c_str();
    m_passphrase = Option(options, "sync_passphrase").c_str();
    m_previousPassphrase = Option(options, "previous_passphrase").c_str();
    m_caFile = Option(options, "ca_bundle").c_str();
    static_cast<CComboBox*>(GetDlgItem(IDC_COMBO_SYNC_TYPE))->SetCurSel(m_backend);
    m_CheckAutoButton.SetCheck(m_bAutoSync ? BST_CHECKED : BST_UNCHECKED);
    const int controls[] = {IDC_LABEL_ENDPOINT, IDC_LABEL_USERNAME, IDC_LABEL_SECRET};
    const int text[] = {m_backend ? IDS_LABEL_S3_URL : IDS_LABEL_DAV_URL,
                        m_backend ? IDS_LABEL_S3_USER : IDS_LABEL_DAV_USER,
                        m_backend ? IDS_LABEL_S3_SECRET : IDS_LABEL_DAV_SECRET};
    for (int i = 0; i < 3; ++i) { CString label; label.LoadString(text[i]); SetDlgItemText(controls[i], label); }
    for (int id : {IDC_LABEL_S3_REGION, IDC_LABEL_S3_BUCKET, IDC_LABEL_S3_KEY, IDC_LABEL_S3_TOKEN,
                   IDC_EDIT_S3_REGION, IDC_EDIT_S3_BUCKET, IDC_EDIT_S3_KEY, IDC_EDIT_S3_TOKEN})
        GetDlgItem(id)->ShowWindow(m_backend ? SW_SHOW : SW_HIDE);
    UpdateData(FALSE); m_ready = wasReady;
}

void CSetSysnc::OnBackendChanged()
{
    if (!m_ready) return;
    RunWithErrorDialog([&]() {
        const int selected = static_cast<CComboBox*>(GetDlgItem(IDC_COMBO_SYNC_TYPE))->GetCurSel();
        CaptureFields(); m_backend = selected; PopulateFields(); OnSyncState(0, 0);
    });
}

bool CSetSysnc::ValidateSettings(bool requirePassphrase)
{
    if ((requirePassphrase && m_passphrase.IsEmpty()) || m_strWebDavUser.IsEmpty() || m_strWebDavPassword.IsEmpty() ||
        (!m_backend && m_strWebDavUrl.IsEmpty()) ||
        (m_backend && (m_region.IsEmpty() || m_bucket.IsEmpty() || m_objectKey.IsEmpty())))
    { AfxMessageBox(IDS_SYNC_SETTINGS_REQUIRED); return false; }
    if (m_backend) S3ObjectUrl(m_WebDavOptions);
    else if (m_strWebDavUrl.Left(8).CompareNoCase("https://") != 0)
        throw std::runtime_error("WebDAV requires an HTTPS URL.");
    return ValidateMigrationTarget();
}

bool CSetSysnc::ValidateMigrationTarget()
{
    if (Option(m_WebDavOptions, "migration_pending") == "1" &&
        (SyncStorageId(m_WebDavOptions) != m_savedStorageId || m_passphrase.GetString() != m_savedPassphrase))
    { AfxMessageBox(IDS_SYNC_KEEP_MIGRATION_TARGET); return false; }
    return true;
}

bool CSetSysnc::SaveSettings()
{
    if (auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd())) if (frame->IsSyncRunning()) return false;
    CaptureFields(); if (!ValidateSettings()) return false;
    if (!m_savedPassphrase.empty() && m_savedPassphrase != m_passphrase.GetString() &&
        SyncStorageId(m_WebDavOptions) == m_savedStorageId)
    { AfxMessageBox(IDS_SYNC_USE_MIGRATION); return false; }
    SyncPassword settings(m_WebDavOptions, m_bAutoSync, m_strAppKey); settings.SaveConfig();
    m_savedPassphrase = m_passphrase.GetString(); m_savedStorageId = SyncStorageId(m_WebDavOptions);
    return true;
}
void CSetSysnc::OnOK() { RunWithErrorDialog([&]() { if (SaveSettings()) EndDialog(IDOK); }); }
void CSetSysnc::OnBnClickedButtonApply()
{
    RunWithErrorDialog([&]() { if (SaveSettings()) AfxMessageBox("Settings saved."); });
}
void CSetSysnc::OnBnClickedButtonTesturl()
{
    RunWithErrorDialog([&]() {
        CaptureFields(); if (!ValidateSettings(false)) return;
        if (auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd())) frame->StartManualSync(m_WebDavOptions, m_strAppKey, true);
        OnSyncState(0, 0);
    });
}
void CSetSysnc::OnBnClickedButtonSysnc()
{
    RunWithErrorDialog([&]() {
        CaptureFields(); if (!ValidateSettings()) return;
        if (!m_savedPassphrase.empty() && m_savedPassphrase != m_passphrase.GetString() &&
            SyncStorageId(m_WebDavOptions) == m_savedStorageId)
        { AfxMessageBox(IDS_SYNC_USE_MIGRATION); return; }
        if (auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd())) frame->StartManualSync(m_WebDavOptions, m_strAppKey);
        OnSyncState(0, 0);
    });
}
void CSetSysnc::OnRotatePassphrase()
{
    RunWithErrorDialog([&]() {
        CaptureFields(); if (!ValidateSettings()) return;
        const bool pending = Option(m_WebDavOptions, "migration_pending") == "1";
        const auto previous = pending ? Option(m_WebDavOptions, "previous_passphrase") :
            (m_previousPassphrase.IsEmpty() ? m_savedPassphrase : std::string(m_previousPassphrase.GetString()));
        if (previous.empty())
        { AfxMessageBox(IDS_SYNC_MIGRATION_REQUIRED); return; }
        if (auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd()))
            m_rotationStarted = frame->StartManualSync(m_WebDavOptions, m_strAppKey, false, previous);
        OnSyncState(0, 0);
    });
}

LRESULT CSetSysnc::OnSyncState(WPARAM, LPARAM)
{
    const auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd());
    const BOOL enabled = !frame || !frame->IsSyncRunning();
    if (enabled && m_rotationStarted)
    {
        m_rotationStarted = false;
        RunWithErrorDialog([&]() {
            SyncPassword settings({}, 0, m_strAppKey);
            if (settings.ReadSysncConfig())
            {
                m_WebDavOptions = settings.m_WebDavOptions; m_bAutoSync = settings.m_bAutoSync;
                m_savedPassphrase = Option(m_WebDavOptions, "sync_passphrase");
                m_savedStorageId = SyncStorageId(m_WebDavOptions); PopulateFields();
            }
        });
    }
    for (int id : {IDC_EDIT_WEBDAVURL, IDC_EDIT_WEBDAVUSER, IDC_EDIT_WEBDAVPASSWORD, IDC_COMBO_SYNC_TYPE,
        IDC_EDIT_S3_REGION, IDC_EDIT_S3_BUCKET, IDC_EDIT_S3_KEY, IDC_EDIT_S3_TOKEN, IDC_EDIT_SYNC_PASSPHRASE,
        IDC_EDIT_PREVIOUS_PASSPHRASE, IDC_EDIT_CA_FILE, IDC_CHECK_AUTOSYSNC, IDC_BUTTON_APPLY,
        IDC_BUTTON_TESTURL, IDC_BUTTON_SYSNC, IDC_BUTTON_ROTATE_PASSPHRASE, IDOK})
        GetDlgItem(id)->EnableWindow(enabled);
    if (Option(m_WebDavOptions, "migration_pending") == "1")
        for (int id : {IDC_EDIT_WEBDAVURL, IDC_COMBO_SYNC_TYPE, IDC_EDIT_S3_REGION, IDC_EDIT_S3_BUCKET,
                       IDC_EDIT_S3_KEY, IDC_EDIT_SYNC_PASSPHRASE, IDC_EDIT_PREVIOUS_PASSPHRASE})
            GetDlgItem(id)->EnableWindow(FALSE);
    return 0;
}
void CSetSysnc::OnDestroy()
{
    if (auto* frame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd())) frame->DetachSyncDialog(m_hWnd);
    CDialogEx::OnDestroy();
}
