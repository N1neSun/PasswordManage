#include "CSearchDlg.h"
#include "CSetInfoDlg.h"
#include "util.h"

namespace { constexpr UINT_PTR SearchTimer = 1; }

CSearchDlg::CSearchDlg(const CString& keyword, CWnd* parent)
    : CDialogEx(IDD_DIALOG_SEARCH, parent), m_keyword(keyword)
{
}

BEGIN_MESSAGE_MAP(CSearchDlg, CDialogEx)
    ON_EN_CHANGE(IDC_EDIT_SEARCH, &CSearchDlg::OnKeywordChanged)
    ON_BN_CLICKED(IDC_BUTTON_CLEAR_SEARCH, &CSearchDlg::OnClearSearch)
    ON_BN_CLICKED(IDC_BUTTON_OPEN_RESULT, &CSearchDlg::OnOpenResult)
    ON_NOTIFY(NM_DBLCLK, IDC_LIST_SEARCH_RESULTS, &CSearchDlg::OnResultDoubleClick)
    ON_NOTIFY(LVN_ITEMCHANGED, IDC_LIST_SEARCH_RESULTS, &CSearchDlg::OnSelectionChanged)
    ON_WM_TIMER()
END_MESSAGE_MAP()

void CSearchDlg::DoDataExchange(CDataExchange* exchange)
{
    CDialogEx::DoDataExchange(exchange);
    DDX_Control(exchange, IDC_EDIT_SEARCH, m_keywordEdit);
    DDX_Control(exchange, IDC_LIST_SEARCH_RESULTS, m_resultList);
    DDX_Text(exchange, IDC_EDIT_SEARCH, m_keyword);
}

BOOL CSearchDlg::OnInitDialog()
{
    try
    {
        CDialogEx::OnInitDialog();
        m_resultList.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
        CClientDC dc(this);
        const int dpi = dc.GetDeviceCaps(LOGPIXELSX);
        const UINT titles[] = {IDS_SEARCH_NAME, IDS_SEARCH_USERNAME, IDS_SEARCH_GROUP,
                               IDS_SEARCH_URL, IDS_SEARCH_NOTES};
        const int widths[] = {135, 125, 110, 180, 180};
        for (int i = 0; i < 5; ++i)
        {
            CString title;
            title.LoadString(titles[i]);
            m_resultList.InsertColumn(i, title, LVCFMT_LEFT, MulDiv(widths[i], dpi, 96));
        }
        m_ready = true;
        RefreshResults();
        m_keywordEdit.SetFocus();
        m_keywordEdit.SetSel(0, -1);
        return FALSE;
    }
    catch (const std::exception& error)
    {
        ::MessageBoxA(m_hWnd, error.what(), "PasswordManage", MB_OK | MB_ICONERROR);
        EndDialog(IDCANCEL);
        return FALSE;
    }
}

BOOL CSearchDlg::PreTranslateMessage(MSG* message)
{
    if (message->message == WM_KEYDOWN && message->wParam == 'F' &&
        (GetKeyState(VK_CONTROL) & 0x8000))
    {
        m_keywordEdit.SetFocus();
        m_keywordEdit.SetSel(0, -1);
        return TRUE;
    }
    return CDialogEx::PreTranslateMessage(message);
}

void CSearchDlg::RefreshResults()
{
    if (!UpdateData(TRUE))
        return;
    std::string selectedId;
    const int selected = m_resultList.GetNextItem(-1, LVNI_SELECTED);
    if (selected >= 0 && static_cast<size_t>(selected) < m_results.size())
        selectedId = m_results[selected]->PasswordId;

    std::vector<std::shared_ptr<PasswordColumnInfo>> records;
    SqliteDatabase::GetDBController().GetPasswordInfoList(records);
    auto matches = FilterPasswordRecords(records, m_keyword.GetString());
    m_resultList.DeleteAllItems();
    m_results = std::move(matches);
    int selection = -1;
    for (size_t i = 0; i < m_results.size(); ++i)
    {
        const auto& record = m_results[i];
        const int row = m_resultList.InsertItem(static_cast<int>(i), record->Name.c_str());
        m_resultList.SetItemText(row, 1, record->Username.c_str());
        m_resultList.SetItemText(row, 2, record->GroupName.c_str());
        m_resultList.SetItemText(row, 3, record->Url.c_str());
        m_resultList.SetItemText(row, 4, record->Notes.c_str());
        if (record->PasswordId == selectedId)
            selection = row;
    }
    if (selection >= 0 || !m_results.empty())
    {
        if (selection < 0)
            selection = 0;
        m_resultList.SetItemState(selection, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        m_resultList.EnsureVisible(selection, FALSE);
    }
    GetDlgItem(IDC_BUTTON_OPEN_RESULT)->EnableWindow(!m_results.empty());
    CString format, status;
    format.LoadString(IDS_SEARCH_RESULT_COUNT);
    status.Format(format.GetString(), static_cast<unsigned int>(m_results.size()));
    SetDlgItemText(IDC_STATIC_SEARCH_COUNT, status);
}

void CSearchDlg::OnKeywordChanged()
{
    if (!m_ready)
        return;
    m_keywordEdit.GetWindowText(m_keyword);
    // Debounce typing so a large vault does not reload on every keystroke.
    SetTimer(SearchTimer, 200, nullptr);
}

void CSearchDlg::OnTimer(UINT_PTR timerId)
{
    if (timerId != SearchTimer)
    {
        CDialogEx::OnTimer(timerId);
        return;
    }
    KillTimer(SearchTimer);
    RunWithErrorDialog([&]() { RefreshResults(); });
}

void CSearchDlg::OnOK()
{
    KillTimer(SearchTimer);
    RunWithErrorDialog([&]() { RefreshResults(); });
}

void CSearchDlg::OnCancel()
{
    KillTimer(SearchTimer);
    m_keywordEdit.GetWindowText(m_keyword);
    CDialogEx::OnCancel();
}

void CSearchDlg::OnClearSearch()
{
    m_keywordEdit.SetWindowText("");
    OnOK();
    m_keywordEdit.SetFocus();
}

void CSearchDlg::OnOpenResult()
{
    // Do not refresh m_results inside the nested detail dialog's message loop.
    KillTimer(SearchTimer);
    RunWithErrorDialog([&]() {
        const int selected = m_resultList.GetNextItem(-1, LVNI_SELECTED);
        if (selected < 0 || static_cast<size_t>(selected) >= m_results.size())
            return;
        PasswordColumnInfo current;
        if (!SqliteDatabase::GetDBController().GetPasswordInfo(current, m_results[selected]->PasswordId) ||
            current.Isdelete)
        {
            AfxMessageBox(IDS_SEARCH_RECORD_GONE);
            RefreshResults();
            return;
        }
        CSetInfo editor(&current);
        editor.DoModal();
        RefreshResults();
    });
}

void CSearchDlg::OnResultDoubleClick(NMHDR* header, LRESULT* result)
{
    *result = 0;
    if (reinterpret_cast<NMITEMACTIVATE*>(header)->iItem >= 0)
        OnOpenResult();
}

void CSearchDlg::OnSelectionChanged(NMHDR*, LRESULT* result)
{
    *result = 0;
    GetDlgItem(IDC_BUTTON_OPEN_RESULT)->EnableWindow(m_resultList.GetNextItem(-1, LVNI_SELECTED) >= 0);
}
