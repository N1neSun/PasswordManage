#include <afxwin.h>
#include "SyncPassword.h"
#include "SqliteDatabase.h"
#include "SQLiteCpp/Backup.h"
#include "PasswordManage.h"
#include "util.h"
#include "common/json/json.hpp"
#include <winhttp.h>
#include <memory>
#include <stdexcept>
#include <ctime>
#include <climits>
#include <algorithm>
#pragma comment(lib, "winhttp.lib")

namespace
{
using Json = nlohmann::json;
struct InternetHandle
{
    HINTERNET value;
    std::atomic<bool> closed{false};
    explicit InternetHandle(HINTERNET h) : value(h)
    {
        if (!h)
            throw std::runtime_error("Cannot initialize HTTPS request.");
    }
    ~InternetHandle()
    {
        Close();
    }
    void Close() { if (!closed.exchange(true)) WinHttpCloseHandle(value); }
    InternetHandle(const InternetHandle &) = delete;
};
struct InterruptRegistration
{
    std::shared_ptr<SyncControl> control;
    InterruptRegistration(std::shared_ptr<SyncControl> token, InternetHandle& request) : control(std::move(token))
    {
        if (control)
            control->SetInterrupt([&request]() { request.Close(); });
    }
    ~InterruptRegistration() { if (control) control->ClearInterrupt(); }
};
std::wstring Wide(const std::string &s)
{
    int size = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring result(size, L'\0');
    if (size)
        MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), &result[0], size);
    return result;
}
std::string Utf8(const std::string &text)
{
    std::wstring wide = Wide(text);
    int count = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0,
                                    nullptr, nullptr);
    std::string out(count, '\0');
    if (count)
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), &out[0], count, nullptr,
                            nullptr);
    return out;
}
std::string LocalText(const std::string &text)
{
    if (text.empty())
        return {};
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                    nullptr, 0);
    if (!count)
        throw std::runtime_error("Invalid UTF-8 sync text.");
    std::wstring wide(count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), &wide[0],
                        count);
    BOOL substituted = FALSE;
    count = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()),
                                nullptr, 0, nullptr, &substituted);
    std::string out(count, '\0');
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), &out[0],
                        count, nullptr, &substituted);
    if (substituted)
        throw std::runtime_error("Sync text cannot be represented in the current Windows code page.");
    return out;
}
struct Response
{
    DWORD status = 0;
    std::string body;
    std::wstring etag;
};
#ifdef PASSWORDMANAGE_TEST
std::function<Response(const wchar_t *, const std::string &, const std::string &, const std::wstring &)>
    requestOverride;
#endif
Response Request(const std::map<std::string, std::string> &options, const wchar_t *method,
                 const std::string &resource, const std::string &body = "",
                 const std::wstring &condition = L"", const std::shared_ptr<SyncControl>& control = {})
{
    if (control)
        control->Check();
#ifdef PASSWORDMANAGE_TEST
    if (requestOverride)
    {
        auto result = requestOverride(method, resource, body, condition);
        if (control)
            control->Check();
        return result;
    }
#endif
    std::string address = options.at("webdav_hostname");
    if (address.empty() || address.find_first_of("?#") != std::string::npos)
        throw std::runtime_error("Invalid WebDAV URL.");
    if (address.back() != '/')
        address += '/';
    address += resource;
    std::wstring url = Wide(address);
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
        throw std::runtime_error("WebDAV requires an HTTPS URL.");
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    InternetHandle session(WinHttpOpen(L"PasswordManage/2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    WinHttpSetTimeouts(session.value, 10000, 10000, 15000, 30000);
    InternetHandle connection(WinHttpConnect(session.value, host.c_str(), parts.nPort, 0));
    InternetHandle request(WinHttpOpenRequest(connection.value, method, path.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE));
    InterruptRegistration interrupt(control, request);
    if (control)
        control->Check();
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)))
        throw std::runtime_error("Cannot disable HTTP redirects.");
    const std::string credentials = options.at("webdav_username") + ":" + options.at("webdav_password");
    if (credentials.find_first_of("\r\n") != std::string::npos)
        throw std::runtime_error("Invalid WebDAV credentials.");
    std::wstring headers = L"Authorization: Basic " +
                           Wide(base64_encode(credentials.data(), static_cast<int>(credentials.size()))) +
                           L"\r\nContent-Type: application/octet-stream\r\n" + condition;
    if (wcscmp(method, L"PROPFIND") == 0)
        headers += L"Depth: 0\r\n";
    if (body.size() > 64 * 1024 * 1024)
        throw std::runtime_error("Sync file exceeds the size limit.");
    if (!WinHttpSendRequest(request.value, headers.c_str(), static_cast<DWORD>(headers.size()),
                            body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(body.data()),
                            static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) ||
        !WinHttpReceiveResponse(request.value, nullptr))
        throw std::runtime_error("HTTPS request failed. Check network, credentials and certificate.");
    Response result;
    DWORD size = sizeof(result.status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &result.status, &size, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error("Cannot read HTTP status.");
    size = 0;
    WinHttpQueryHeaders(request.value, WINHTTP_QUERY_ETAG, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                        WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && size)
    {
        std::wstring etag(size / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(request.value, WINHTTP_QUERY_ETAG, WINHTTP_HEADER_NAME_BY_INDEX, &etag[0],
                                &size, WINHTTP_NO_HEADER_INDEX))
        {
            etag.resize(wcslen(etag.c_str()));
            result.etag = etag;
        }
    }
    for (;;)
    {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available))
            throw std::runtime_error("Cannot read HTTPS response.");
        if (!available)
            break;
        if (result.body.size() + available > 64 * 1024 * 1024)
            throw std::runtime_error("Remote sync file exceeds the size limit.");
        size_t offset = result.body.size();
        result.body.resize(offset + available);
        DWORD received = 0;
        if (!WinHttpReadData(request.value, &result.body[offset], available, &received))
            throw std::runtime_error("Incomplete HTTPS response.");
        result.body.resize(offset + received);
        if (!received)
            break;
    }
    if (control)
        control->Check();
    return result;
}
Json RecordJson(const PasswordColumnInfo &p, const std::string &key)
{
    return Json{{"PasswordId", p.PasswordId},
                {"Name", Utf8(p.Name)},
                {"Username", Utf8(p.Username)},
                {"Password", Utf8(DecryptPassword(key, p.Password))},
                {"Url", Utf8(p.Url)},
                {"Notes", Utf8(p.Notes)},
                {"GroupName", Utf8(p.GroupName)},
                {"Isdelete", p.Isdelete},
                {"ModifiedAt", p.ModifiedAt}};
}
std::map<std::string, Json> ParseRecords(const std::string &plain)
{
    std::string input = plain;
    if (!plain.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, plain.data(),
                                               static_cast<int>(plain.size()), nullptr, 0))
        input = Utf8(plain);
    Json document = Json::parse(input);
    if (!document.is_object() || !document.contains("data") || !document["data"].is_array())
        throw std::runtime_error("Invalid sync file.");
    if (document.contains("schema") &&
        (!document.at("schema").is_number_integer() || document.at("schema") != 2))
        throw std::runtime_error("Unsupported sync schema.");
    const bool legacy = !document.contains("schema");
    if (document.contains("time") &&
        (!document["time"].is_number_integer() ||
         (document["time"].is_number_unsigned() && document["time"].get<unsigned long long>() > LLONG_MAX)))
        throw std::runtime_error("Invalid sync time.");
    const long long seconds = document.value("time", 0LL);
    if (seconds < 0 || seconds > LLONG_MAX / 1000)
        throw std::runtime_error("Invalid sync time.");
    const long long legacyTime = seconds * 1000;
    std::map<std::string, Json> records;
    for (auto &item : document["data"])
    {
        Json p = item.is_string() ? Json::parse(item.get<std::string>()) : item;
        for (const char *field : {"PasswordId", "Name", "Username", "Password", "Url", "GroupName"})
            if (!p.contains(field) || !p[field].is_string())
                throw std::runtime_error("Invalid sync record.");
        const std::string id = p.at("PasswordId").get<std::string>();
        if (id.empty() || id.find('\0') != std::string::npos || records.count(id))
            throw std::runtime_error("Missing or duplicate sync record ID.");
        if (legacy)
        {
            auto password = p.at("Password").get<std::string>();
            while (!password.empty() && password.back() == '\0')
                password.pop_back();
            p["Password"] = password;
        }
        p["Notes"] = p.value("Notes", std::string());
        if (legacy)
        {
            p["Isdelete"] = p.value("Isdelete", 0);
            p["ModifiedAt"] = p.value("ModifiedAt", legacyTime);
        }
        if (!p.contains("Isdelete") || !p["Isdelete"].is_number_integer() ||
            (p["Isdelete"] != 0 && p["Isdelete"] != 1) ||
            !p.contains("ModifiedAt") || !p["ModifiedAt"].is_number_integer() ||
            (p["ModifiedAt"].is_number_unsigned() &&
             p["ModifiedAt"].get<unsigned long long>() > LLONG_MAX) ||
            p["ModifiedAt"].get<long long>() < 0)
            throw std::runtime_error("Invalid sync record metadata.");
        Json normalized = {{"PasswordId", id}, {"Isdelete", p["Isdelete"]},
                           {"ModifiedAt", p["ModifiedAt"]}};
        for (const char *field : {"Name", "Username", "Password", "Url", "Notes", "GroupName"})
        {
            auto text = p.at(field).get<std::string>();
            if (text.find('\0') != std::string::npos)
                throw std::runtime_error("Sync record contains an embedded null character.");
            normalized[field] = text;
        }
        // Ignore unrelated legacy/extension fields when comparing record contents.
        records.emplace(id, std::move(normalized));
    }
    return records;
}
} // namespace
SyncPassword::SyncPassword()
{
    auto *app = static_cast<CPasswordManageApp *>(AfxGetApp());
    if (app && app->m_strKey.size() > strlen(SIGN))
        m_strKey = app->m_strKey.substr(strlen(SIGN));
    ReadSysncConfig();
}
SyncPassword::SyncPassword(std::map<std::string, std::string> options, int autoSync, std::string key)
    : m_strKey(std::move(key)), m_WebDavOptions(std::move(options)), m_bAutoSync(autoSync)
{
}
bool SyncPassword::ReadSysncConfig()
{
    std::string data;
    if (!ReadFileToString(AppDataPath(SYNCONFIG_FILE).c_str(), data))
        return false;
    if (!data.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(),
                                              static_cast<int>(data.size()), nullptr, 0))
        data = Utf8(data);
    Json config = Json::parse(data);
    m_WebDavOptions = {
        {"webdav_hostname", LocalText(config.at(WEBDAVURL).get<std::string>())},
        {"webdav_username", LocalText(config.at(WEBDAVUSER).get<std::string>())},
        {"webdav_password", DecryptPassword(m_strKey, config.at(WEBDAVPASSWORD).get<std::string>())}};
    m_bAutoSync = config.value(AUTOSYSNC, 0);
    if (m_bAutoSync != 0 && m_bAutoSync != 1)
        throw std::runtime_error("Invalid automatic sync setting.");
    return true;
}
void SyncPassword::SaveConfig() const
{
    Json config = {{WEBDAVURL, Utf8(m_WebDavOptions.at("webdav_hostname"))},
                   {WEBDAVUSER, Utf8(m_WebDavOptions.at("webdav_username"))},
                   {WEBDAVPASSWORD, EncryptPassword(m_strKey, m_WebDavOptions.at("webdav_password"))},
                   {AUTOSYSNC, m_bAutoSync ? 1 : 0}};
    if (!WriteStringToFile(AppDataPath(SYNCONFIG_FILE).c_str(), config.dump()))
        throw std::runtime_error("Cannot save WebDAV settings.");
}
bool SyncPassword::TestConnection(const std::shared_ptr<SyncControl>& control)
{
    auto response = Request(m_WebDavOptions, L"PROPFIND", "", "", L"", control);
    return response.status >= 200 && response.status < 300;
}
bool SyncPassword::RunSync(const std::shared_ptr<SyncControl>& control, const BackgroundSync::Progress& progress)
{
    m_localChangesPending = m_localApplied = false;
    auto report = [&](SyncStage stage) {
        if (control)
            control->Check();
        if (progress)
            progress(stage);
    };
    report(SyncStage::Merging);
    auto connection = SqliteDatabase::OpenForSync();
    auto &db = *connection;
    std::vector<std::shared_ptr<PasswordColumnInfo>> local;
    db.GetPasswordInfoList(local, true);
    std::map<std::string, Json> merged;
    for (auto &p : local)
    {
        if (control)
            control->Check();
        if (merged.count(p->PasswordId))
            throw std::runtime_error("Duplicate local record ID. Resolve duplicates before syncing.");
        merged.emplace(p->PasswordId, RecordJson(*p, m_strKey));
    }
    report(SyncStage::Downloading);
    Response remote = Request(m_WebDavOptions, L"GET", REMOTEFILE, "", L"", control);
    if (remote.status != 200 && remote.status != 404)
        throw std::runtime_error("Cannot download remote sync file; no upload was attempted.");
    report(SyncStage::Merging);
    if (remote.status == 200)
    {
        if (remote.etag.size() < 2 || remote.etag.front() != L'"' || remote.etag.back() != L'"' ||
            std::any_of(remote.etag.begin() + 1, remote.etag.end() - 1,
                        [](wchar_t ch) { return ch < 0x21 || ch == L'"' || ch > 0xff || ch == 0x7f; }))
            throw std::runtime_error("WebDAV server must return a strong ETag for safe sync.");
        if (!WriteStringToFile(AppDataPath("SyncData.remote.bak").c_str(), remote.body))
            throw std::runtime_error("Cannot back up remote encrypted data.");
        const bool authenticated = remote.body.compare(0, 5, "PMS2:") == 0;
        auto plain = authenticated
                         ? DecryptAuthenticated(m_WebDavOptions.at("webdav_password"), remote.body.substr(5))
                         : DecryptData(m_WebDavOptions.at("webdav_password"), remote.body);
        auto records = ParseRecords(plain);
        for (auto &entry : records)
        {
            auto found = merged.find(entry.first);
            if (found == merged.end() ||
                entry.second["ModifiedAt"].get<long long>() > found->second["ModifiedAt"].get<long long>())
                merged[entry.first] = entry.second;
            else if (entry.second["ModifiedAt"] == found->second["ModifiedAt"] &&
                     entry.second != found->second)
                throw std::runtime_error("Conflicting records have the same timestamp. Sync was stopped "
                                         "without overwriting data.");
        }
    }
    std::vector<std::shared_ptr<PasswordColumnInfo>> records;
    Json document = {{"schema", 2}, {"time", static_cast<long long>(time(nullptr))}, {"data", Json::array()}};
    for (auto &entry : merged)
    {
        if (control)
            control->Check();
        auto &j = entry.second;
        auto p = std::make_shared<PasswordColumnInfo>();
        p->PasswordId = entry.first;
        p->Name = LocalText(j.at("Name").get<std::string>());
        p->Username = LocalText(j.at("Username").get<std::string>());
        p->Password = EncryptPassword(m_strKey, LocalText(j.at("Password").get<std::string>()));
        p->Url = LocalText(j.at("Url").get<std::string>());
        p->Notes = LocalText(j.at("Notes").get<std::string>());
        p->GroupName = LocalText(j.at("GroupName").get<std::string>());
        p->Isdelete = j.at("Isdelete").get<int>();
        p->ModifiedAt = j.at("ModifiedAt").get<long long>();
        records.push_back(p);
        document["data"].push_back(j);
    }
    std::string encrypted = "PMS2:" + EncryptData(m_WebDavOptions.at("webdav_password"), document.dump());
    report(SyncStage::BackingUp);
    const std::string dbPath = AppDataPath("PasswordDB.db"),
                      backup = AppDataPath("PasswordDB.db.pre-sync.bak");
    // SQLite backup includes committed pages consistently, even if journaling is enabled.
    {
        SQLite::Database source(dbPath, SQLite::OPEN_READONLY);
        SQLite::Database destination(backup, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
        SQLite::Backup snapshot(destination, source);
        if (snapshot.executeStep() != SQLITE_DONE)
            throw std::runtime_error("Cannot complete database backup.");
    }
    if (!WriteStringToFile(AppDataPath(SYNCDATAFILEBAK).c_str(), encrypted))
        throw std::runtime_error("Cannot save encrypted sync snapshot.");
    if (remote.status == 404)
    {
        auto directory = Request(m_WebDavOptions, L"MKCOL", "Password/", "", L"", control);
        if (directory.status != 201 && directory.status != 405)
            throw std::runtime_error("Cannot create WebDAV sync directory.");
    }
    report(SyncStage::Uploading);
    auto uploaded =
        Request(m_WebDavOptions, L"PUT", REMOTEFILE, encrypted,
                remote.status == 404 ? L"If-None-Match: *\r\n" : L"If-Match: " + remote.etag + L"\r\n", control);
    if (uploaded.status == 412)
        throw std::runtime_error("Remote data changed during sync. Retry to merge the latest changes.");
    if (uploaded.status < 200 || uploaded.status >= 300)
        throw std::runtime_error("Remote upload failed; local database was not changed.");
    report(SyncStage::Applying);
    m_localChangesPending = db.ApplySyncIfUnchanged(records, local, static_cast<unsigned int>(time(nullptr)));
    m_localApplied = true;
    // Finish this short local commit/snapshot sequence even if exit was requested.
    if (progress)
        progress(SyncStage::SavingSnapshot);
    if (!WriteStringToFile(AppDataPath(SYNCDATAFILE).c_str(), encrypted))
        throw std::runtime_error("Sync completed, but the local encrypted snapshot could not be saved.");
    return true;
}
