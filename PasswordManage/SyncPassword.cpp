#include <afxwin.h>
#include "SyncPassword.h"
#include "SqliteDatabase.h"
#include "SQLiteCpp/Backup.h"
#include "PasswordManage.h"
#include "util.h"
#include "common/json/json.hpp"
#include "S3Support.h"
#include "RecordVersions.h"
#include "TrustedHttp.h"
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
std::string HeaderBytes(const std::wstring& text)
{
    std::string result;
    for (wchar_t character : text)
    {
        if (character < 0 || character > 255) throw std::runtime_error("Use an ASCII or punycode S3 endpoint.");
        result += static_cast<char>(character);
    }
    return result;
}
bool StrongEtag(const std::wstring& etag)
{
    return etag.size() >= 2 && etag.front() == L'"' && etag.back() == L'"' &&
        !std::any_of(etag.begin() + 1, etag.end() - 1, [](wchar_t c) { return c < 0x21 || c == L'"' || c > 0xff || c == 0x7f; });
}
std::string OpenRemote(const std::string& body, const std::string& passphrase)
{
    if (body.compare(0, 5, "PMS3:") == 0) return DecryptAuthenticated(SyncUtf8(passphrase), body.substr(5));
    if (body.compare(0, 5, "PMS2:") == 0) return DecryptAuthenticated(passphrase, body.substr(5));
    return DecryptData(passphrase, body);
}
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
    return SyncLocal(text);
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
    const bool s3 = IsS3(options);
    std::string address = s3 ? S3ObjectUrl(options, resource.empty()) : options.at("webdav_hostname");
    if (address.empty() || address.find_first_of("?#") != std::string::npos)
        throw std::runtime_error("Invalid WebDAV URL.");
    if (!s3)
    {
        if (address.back() != '/') address += '/';
        address += resource;
    }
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
                                              WINHTTP_FLAG_SECURE | (s3 ? WINHTTP_FLAG_ESCAPE_DISABLE : 0)));
    InterruptRegistration interrupt(control, request);
    if (control)
        control->Check();
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)))
        throw std::runtime_error("Cannot disable HTTP redirects.");
    const std::string credentials = SyncUtf8(Option(options, "webdav_username")) + ":" + SyncUtf8(Option(options, "webdav_password"));
    if (credentials.find_first_of("\r\n") != std::string::npos)
        throw std::runtime_error("Invalid WebDAV credentials.");
    std::wstring headers;
    if (s3)
    {
        SYSTEMTIME now; GetSystemTime(&now);
        char timestamp[17];
        sprintf_s(timestamp, "%04u%02u%02uT%02u%02u%02uZ", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
        std::string authority = HeaderBytes(host);
        std::transform(authority.begin(), authority.end(), authority.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
        if (parts.nPort != INTERNET_DEFAULT_HTTPS_PORT) authority += ":" + std::to_string(parts.nPort);
        std::map<std::string, std::string> conditions;
        if (condition.compare(0, 10, L"If-Match: ") == 0)
            conditions["if-match"] = HeaderBytes(condition.substr(10, condition.size() - 12));
        else if (!condition.empty()) conditions["if-none-match"] = "*";
        const auto signedHeaders = SignS3(HeaderBytes(method),
            HeaderBytes(path), authority, body, Option(options, "s3_access_key"),
            Option(options, "s3_secret_key"), Option(options, "s3_region", "us-east-1"), timestamp,
            Option(options, "s3_session_token"), conditions);
        for (const auto& header : signedHeaders) headers += Wide(header.first + ": " + header.second + "\r\n");
    }
    else
        headers = L"Authorization: Basic " + Wide(base64_encode(credentials.data(), static_cast<int>(credentials.size()))) + L"\r\n" + condition;
    headers += L"Content-Type: application/octet-stream\r\n";
    if (wcscmp(method, L"PROPFIND") == 0)
        headers += L"Depth: 0\r\n";
    if (body.size() > 64 * 1024 * 1024)
        throw std::runtime_error("Sync file exceeds the size limit.");
    if (!Option(options, "ca_bundle").empty())
    {
        const auto response = TrustedHttpsRequest(address, HeaderBytes(method), headers,
                                                   body, Option(options, "ca_bundle"), control);
        return Response{response.status, response.body, response.etag};
    }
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
        (!document.at("schema").is_number_integer() || (document.at("schema") != 2 && document.at("schema") != 3)))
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
    m_WebDavOptions.clear();
    if (config.contains("Options"))
    {
        if (config.value("ConfigVersion", 0) != 3 || !config.at("Options").is_object())
            throw std::runtime_error("Unsupported synchronization settings format.");
        for (const auto& entry : config.at("Options").items())
        {
            const auto& name = entry.key();
            const bool secret = name == "webdav_password" || name == "s3_secret_key" || name == "s3_access_key" ||
                                name == "s3_session_token" || name == "sync_passphrase" || name == "previous_passphrase";
            auto value = secret ? DecryptPassword(m_strKey, entry.value().get<std::string>()) : entry.value().get<std::string>();
            m_WebDavOptions[name] = !secret || config.value("SecretEncoding", std::string()) == "utf8" ? SyncLocal(value) : value;
        }
    }
    else
    {
        m_WebDavOptions = {{"backend", "webdav"},
            {"webdav_hostname", LocalText(config.at(WEBDAVURL).get<std::string>())},
            {"webdav_username", LocalText(config.at(WEBDAVUSER).get<std::string>())},
            {"webdav_password", DecryptPassword(m_strKey, config.at(WEBDAVPASSWORD).get<std::string>())}};
        m_WebDavOptions["sync_passphrase"] = m_WebDavOptions.at("webdav_password");
    }
    m_bAutoSync = config.value(AUTOSYSNC, 0);
    if (m_bAutoSync != 0 && m_bAutoSync != 1)
        throw std::runtime_error("Invalid automatic sync setting.");
    return true;
}
void SyncPassword::SaveConfig() const
{
    auto options = m_WebDavOptions;
    if (!options.count("backend")) options["backend"] = "webdav";
    if (!options.count("sync_passphrase")) options["sync_passphrase"] = Option(options, "webdav_password");
    ValidateSyncOptions(options);
    if (options.at("backend") != "webdav" && options.at("backend") != "s3")
        throw std::runtime_error("Unsupported synchronization backend.");
    Json encoded = Json::object();
    for (const auto& entry : options)
    {
        const auto& name = entry.first;
        const bool secret = name == "webdav_password" || name == "s3_secret_key" || name == "s3_access_key" ||
                            name == "s3_session_token" || name == "sync_passphrase" || name == "previous_passphrase";
        encoded[name] = secret ? EncryptPassword(m_strKey, SyncUtf8(entry.second)) : SyncUtf8(entry.second);
    }
    Json config = {{"ConfigVersion", 3}, {"SecretEncoding", "utf8"}, {"Options", encoded}, {AUTOSYSNC, m_bAutoSync ? 1 : 0}};
    if (!WriteStringToFile(AppDataPath(SYNCONFIG_FILE).c_str(), config.dump()))
        throw std::runtime_error("Cannot save synchronization settings.");
}
bool SyncPassword::TestConnection(const std::shared_ptr<SyncControl>& control)
{
    ValidateSyncOptions(m_WebDavOptions, false);
    auto response = Request(m_WebDavOptions, IsS3(m_WebDavOptions) ? L"HEAD" : L"PROPFIND", "", "", L"", control);
    return response.status >= 200 && response.status < 300;
}
bool SyncPassword::RunSync(const std::shared_ptr<SyncControl>& control, const BackgroundSync::Progress& progress)
{
    m_localChangesPending = m_localApplied = m_hasConflicts = false;
    auto report = [&](SyncStage stage) {
        if (control)
            control->Check();
        if (progress)
            progress(stage);
    };
    report(SyncStage::Merging);
    ValidateSyncOptions(m_WebDavOptions);
    if (Option(m_WebDavOptions, "migration_pending") == "1")
        RotatePassphrase(Option(m_WebDavOptions, "previous_passphrase"), control, progress);
    auto connection = SqliteDatabase::OpenForSync();
    auto &db = *connection;
    db.ConfigureHistoryKey(m_strKey);
    const auto storageId = SyncStorageId(m_WebDavOptions);
    const auto syncBase = db.GetSyncBase(storageId);
    std::vector<std::shared_ptr<PasswordColumnInfo>> local;
    db.GetPasswordInfoList(local, true);
    std::map<std::string, Json> merged;
    for (auto &p : local)
    {
        if (control)
            control->Check();
        if (p->PasswordId.empty()) throw std::runtime_error("Local record has no ID. Repair the record before synchronization.");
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
        if (!StrongEtag(remote.etag))
            throw std::runtime_error("Sync server must return a strong ETag for safe sync.");
        if (!WriteStringToFile(AppDataPath("SyncData.remote.bak").c_str(), remote.body))
            throw std::runtime_error("Cannot back up remote encrypted data.");
        const auto passphrase = Option(m_WebDavOptions, "sync_passphrase", Option(m_WebDavOptions, "webdav_password"));
        auto plain = OpenRemote(remote.body, passphrase);
        auto records = ParseRecords(plain);
        for (auto &entry : records)
        {
            auto found = merged.find(entry.first);
            if (found == merged.end())
                merged[entry.first] = entry.second;
            else
            {
                auto contents = [](Json record) { record.erase("ModifiedAt"); return record; };
                const auto localContents = contents(found->second), remoteContents = contents(entry.second);
                if (localContents == remoteContents)
                {
                    if (entry.second["ModifiedAt"].get<long long>() > found->second["ModifiedAt"].get<long long>())
                        found->second = entry.second;
                    continue;
                }
                const auto fingerprint = KeyedSha256Hex(m_strKey, entry.second.dump());
                if (db.HasResolvedConflict(storageId, entry.first, fingerprint)) continue;
                const auto prior = syncBase.find(entry.first);
                if (prior != syncBase.end() && entry.second["ModifiedAt"] != found->second["ModifiedAt"])
                {
                    const auto baseContents = contents(Json::parse(DecryptPassword(m_strKey, prior->second)));
                    if (localContents == baseContents) { found->second = entry.second; continue; }
                    if (remoteContents == baseContents) continue;
                }
                auto localRecord = std::find_if(local.begin(), local.end(), [&](const auto& item) { return item->PasswordId == entry.first; });
                PasswordColumnInfo other;
                other.PasswordId = entry.first;
                other.Name = LocalText(entry.second.at("Name").get<std::string>());
                other.Username = LocalText(entry.second.at("Username").get<std::string>());
                other.Password = EncryptPassword(m_strKey, LocalText(entry.second.at("Password").get<std::string>()));
                other.Url = LocalText(entry.second.at("Url").get<std::string>());
                other.Notes = LocalText(entry.second.at("Notes").get<std::string>());
                other.GroupName = LocalText(entry.second.at("GroupName").get<std::string>());
                other.Isdelete = entry.second.at("Isdelete").get<int>();
                other.ModifiedAt = entry.second.at("ModifiedAt").get<long long>();
                db.StoreConflict(storageId, **localRecord, other, fingerprint);
                m_hasConflicts = true;
            }
        }
        if (m_hasConflicts)
            throw std::runtime_error("Conflicting edits were saved. Open Edit > Sync conflicts to choose a version.");
    }
    std::vector<std::shared_ptr<PasswordColumnInfo>> records;
    Json document = {{"schema", 3}, {"time", static_cast<long long>(time(nullptr))}, {"data", Json::array()}};
    std::map<std::string, std::string> encryptedBase;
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
        encryptedBase.emplace(entry.first, EncryptPassword(m_strKey, j.dump()));
    }
    std::string encrypted = "PMS3:" + EncryptData(SyncUtf8(Option(m_WebDavOptions, "sync_passphrase", Option(m_WebDavOptions, "webdav_password"))), document.dump());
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
    if (remote.status == 404 && !IsS3(m_WebDavOptions))
    {
        auto directory = Request(m_WebDavOptions, L"MKCOL", "Password/", "", L"", control);
        if (directory.status != 201 && directory.status != 405)
            throw std::runtime_error("Cannot create WebDAV sync directory.");
    }
    report(SyncStage::Uploading);
    auto uploaded =
        Request(m_WebDavOptions, L"PUT", REMOTEFILE, encrypted,
                remote.status == 404 ? L"If-None-Match: *\r\n" : L"If-Match: " + remote.etag + L"\r\n", control);
    if (uploaded.status == 412 || uploaded.status == 409)
        throw std::runtime_error("Remote data changed during sync. Retry to merge the latest changes.");
    if (uploaded.status < 200 || uploaded.status >= 300)
        throw std::runtime_error("Remote upload failed; local database was not changed.");
    report(SyncStage::Applying);
    m_localChangesPending = db.ApplySyncIfUnchanged(records, local, static_cast<unsigned int>(time(nullptr)), storageId, encryptedBase);
    m_localApplied = true;
    // Finish this short local commit/snapshot sequence even if exit was requested.
    if (progress)
        progress(SyncStage::SavingSnapshot);
    if (!WriteStringToFile(AppDataPath(SYNCDATAFILE).c_str(), encrypted))
        throw std::runtime_error("Sync completed, but the local encrypted snapshot could not be saved.");
    return true;
}

void SyncPassword::RotatePassphrase(const std::string& previous, const std::shared_ptr<SyncControl>& control,
                                   const BackgroundSync::Progress& progress)
{
    const auto next = Option(m_WebDavOptions, "sync_passphrase");
    const auto old = Option(m_WebDavOptions, "previous_passphrase", previous);
    if (next.empty() || old.empty()) throw std::runtime_error("Enter both the previous and new sync passphrases.");
    if (control) control->Check();
    ValidateSyncOptions(m_WebDavOptions);
    if (progress) progress(SyncStage::Downloading);
    const auto remote = Request(m_WebDavOptions, L"GET", REMOTEFILE, "", L"", control);
    if (remote.status != 200 && remote.status != 404)
        throw std::runtime_error("Cannot download the remote file for passphrase migration.");
    bool alreadyMigrated = remote.status == 404;
    std::string plain;
    if (remote.status == 200)
    {
        if (!StrongEtag(remote.etag))
            throw std::runtime_error("Passphrase migration requires a strong ETag.");
        char uuid[KEY_MAX_LEN] = {};
        if (!CreateUUID(uuid)) throw std::runtime_error("Cannot create the migration backup name.");
        if (!WriteStringToFile(AppDataPath((std::string("SyncData.pre-migration.") + uuid + ".bak").c_str()).c_str(), remote.body))
            throw std::runtime_error("Cannot preserve the encrypted remote backup.");
        auto decrypt = [&](const std::string& pass) {
            return OpenRemote(remote.body, pass);
        };
        try { ParseRecords(decrypt(next)); alreadyMigrated = true; } catch (const std::exception&) {}
        if (!alreadyMigrated)
        {
            plain = decrypt(old);
            ParseRecords(plain);
        }
    }
    if (Option(m_WebDavOptions, "migration_pending") != "1")
    {
        std::string currentConfig;
        if (ReadFileToString(AppDataPath(SYNCONFIG_FILE).c_str(), currentConfig))
        {
            char uuid[KEY_MAX_LEN] = {};
            if (!CreateUUID(uuid)) throw std::runtime_error("Cannot create the configuration backup name.");
            if (!WriteStringToFile(AppDataPath((std::string("SysncConfig.pre-migration.") + uuid + ".bak").c_str()).c_str(), currentConfig))
                throw std::runtime_error("Cannot back up synchronization settings.");
        }
    }
    m_WebDavOptions["previous_passphrase"] = old;
    m_WebDavOptions["migration_pending"] = "1";
    // Validate authentication and the old key first, then durably keep both keys
    // before the conditional write. A lost response can be resumed with a GET.
    SaveConfig();
    if (!alreadyMigrated)
    {
        const auto encrypted = "PMS3:" + EncryptData(SyncUtf8(next), plain);
        if (progress) progress(SyncStage::Uploading);
        const auto result = Request(m_WebDavOptions, L"PUT", REMOTEFILE, encrypted, L"If-Match: " + remote.etag + L"\r\n", control);
        if (result.status < 200 || result.status >= 300)
            throw std::runtime_error("Passphrase migration did not complete. Retry to resume with the saved keys.");
    }
    m_WebDavOptions.erase("previous_passphrase");
    m_WebDavOptions.erase("migration_pending");
    SaveConfig();
}
