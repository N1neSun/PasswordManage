#include <afxwin.h>
#include <openssl/aes.h>
#include <openssl/crypto.h>
#include <iostream>
#include <stdexcept>
#include <filesystem>
#include <atomic>
#include <thread>
#include "hash.h"
#define PASSWORDMANAGE_TEST
#include "../PasswordManage/SyncPassword.cpp"
#include "../PasswordManage/PasswordSearch.h"
#include "../PasswordManage/S3Support.h"
#include "../PasswordManage/RecordVersions.h"

CWinApp testApplication;
void CheckMenuStatus();
void CheckVersionWindows(const std::string& key);
int checks = 0;
void Check(bool condition, const char *message)
{
    ++checks;
    if (!condition)
        throw std::runtime_error(message);
}
template <class Action> void Reject(Action action, const char *message)
{
    bool rejected = false;
    try
    {
        action();
    }
    catch (const std::exception &)
    {
        rejected = true;
    }
    Check(rejected, message);
}
std::string LegacyEncrypt(const std::string &key, std::string plain)
{
    while (plain.size() % 16)
        plain += '\0';
    std::string out(plain.size(), '\0');
    unsigned char iv[16];
    memset(iv, '0', 16);
    AES_KEY aes;
    AES_set_encrypt_key(reinterpret_cast<const unsigned char *>(key.data()), static_cast<int>(key.size() * 8),
                        &aes);
    if (!plain.empty())
        AES_cbc_encrypt(reinterpret_cast<const unsigned char *>(plain.data()),
                        reinterpret_cast<unsigned char *>(&out[0]), plain.size(), &aes, iv, AES_ENCRYPT);
    return out;
}
std::string Stored(const std::string &key, const std::string &plain)
{
    return EncryptPassword(key, plain);
}

void CheckPasswordSearch()
{
    auto work = std::make_shared<PasswordColumnInfo>();
    work->PasswordId = "id-only-not-searchable";
    work->Name = "Work Mail";
    work->Username = "Alice";
    work->Url = "https://MAIL.example.com";
    work->Notes = "Recovery %_ token";
    work->GroupName = "Office";
    work->Password = "password-only-not-searchable";
    auto personal = std::make_shared<PasswordColumnInfo>();
    personal->Name = "\xd6\xd0\xce\xc4";
    personal->Username = "Bob";
    personal->GroupName = "Personal";
    auto deleted = std::make_shared<PasswordColumnInfo>(*work);
    deleted->Isdelete = 1;
    std::vector<std::shared_ptr<PasswordColumnInfo>> records = {work, personal, deleted, nullptr};
    Check(FilterPasswordRecords(records, "").size() == 2, "Empty search must list live records");
    Check(FilterPasswordRecords(records, "  \t ").size() == 2, "Whitespace search must list live records");
    for (const std::string keyword : {"work", "ALICE", "EXAMPLE.COM", "recovery", "OFFICE", "%", "_"})
    {
        auto matches = FilterPasswordRecords(records, keyword);
        Check(matches.size() == 1 && matches.front() == work, "Case-insensitive field search failed");
    }
    auto chinese = FilterPasswordRecords(records, " \xd6\xd0\xce\xc4 ");
    Check(chinese.size() == 1 && chinese.front() == personal, "Chinese search/keyword trimming failed");
    auto otherGroup = FilterPasswordRecords(records, "bob");
    Check(otherGroup.size() == 1 && otherGroup.front() == personal, "Search omitted another group");
    Check(FilterPasswordRecords(records, "no such record").empty(), "No-match search returned results");
    Check(FilterPasswordRecords(records, "' OR 1=1 --").empty(), "Search treated input as SQL");
    Check(FilterPasswordRecords(records, "password-only-not-searchable").empty(), "Search used password data");
    Check(FilterPasswordRecords(records, "id-only-not-searchable").empty(), "Search used an internal record ID");
    Check(FilterPasswordRecords({}, "anything").empty(), "Empty database search failed");
    Check(work->Name == "Work Mail" && work->Username == "Alice", "Search modified record contents");
}

struct TestSignal
{
    HANDLE value = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    TestSignal() { if (!value) throw std::runtime_error("Cannot create test event."); }
    ~TestSignal() { CloseHandle(value); }
    void Set() const { SetEvent(value); }
    bool Wait(DWORD timeout = 10000) const { return WaitForSingleObject(value, timeout) == WAIT_OBJECT_0; }
};

SyncEvent WaitForBackground(BackgroundSync& worker)
{
    const ULONGLONG deadline = GetTickCount64() + 15000;
    while (GetTickCount64() < deadline)
    {
        SyncEvent event;
        if (worker.TakeEvent(event) && event.completed)
        {
            worker.JoinCompleted();
            return event;
        }
        Sleep(2);
    }
    throw std::runtime_error("Background operation did not complete.");
}

void CheckBackgroundWorker()
{
    TestSignal entered, release;
    BackgroundSync worker;
    const auto caller = std::this_thread::get_id();
    std::atomic<bool> differentThread{false};
    Check(worker.Start([&](const std::shared_ptr<SyncControl>& control, const BackgroundSync::Progress& progress) {
        differentThread = std::this_thread::get_id() != caller;
        progress(SyncStage::Downloading);
        entered.Set();
        if (!release.Wait()) throw std::runtime_error("Test gate timed out.");
        control->Check();
        SyncEvent result;
        result.stage = SyncStage::Succeeded;
        return result;
    }, {}), "Cannot start background worker");
    Check(entered.Wait() && worker.IsRunning() && differentThread, "Sync did not move off the calling thread");
    SyncEvent progress;
    Check(worker.TakeEvent(progress) && !progress.completed && progress.stage == SyncStage::Downloading,
          "Background progress was not delivered");
    Check(!worker.Start([](const auto&, const auto&) { return SyncEvent{}; }, {}),
          "Overlapping synchronization jobs were allowed");
    release.Set();
    auto completed = WaitForBackground(worker);
    Check(completed.stage == SyncStage::Succeeded && !worker.IsRunning(), "Background completion failed");
    Check(worker.Start([](const auto&, const auto&) -> SyncEvent {
        throw std::runtime_error("simulated background failure");
    }, {}), "Completed worker cannot be reused");
    completed = WaitForBackground(worker);
    Check(completed.stage == SyncStage::Failed && completed.error == "simulated background failure",
          "Background failure was not reported");

    TestSignal cancellable, interrupted;
    std::atomic<int> interruptCalls{0};
    Check(worker.Start([&](const std::shared_ptr<SyncControl>& control, const auto&) {
        control->SetInterrupt([&]() { ++interruptCalls; interrupted.Set(); });
        cancellable.Set();
        if (!interrupted.Wait()) throw std::runtime_error("Cancellation did not interrupt the operation.");
        control->ClearInterrupt();
        control->Check();
        return SyncEvent{};
    }, {}), "Cannot start cancellable background operation");
    Check(cancellable.Wait(), "Cancellable worker did not start");
    worker.Cancel();
    worker.Cancel();
    completed = WaitForBackground(worker);
    Check(completed.stage == SyncStage::Cancelled && interruptCalls == 1,
          "Cancellation did not interrupt exactly once");
    SyncControl preCancelled;
    preCancelled.Cancel();
    int lateInterrupt = 0;
    preCancelled.SetInterrupt([&]() { ++lateInterrupt; });
    preCancelled.ClearInterrupt();
    Check(lateInterrupt == 1, "Cancellation race lost a newly registered request");
    Reject([&]() { preCancelled.Check(); }, "Pre-cancelled task was allowed to continue");
}

void CheckConcurrentBackgroundSync(const std::string& key, const std::string& webdavPassword)
{
    auto& db = SqliteDatabase::GetDBController();
    PasswordColumnInfo edit, deleted, unchanged;
    edit.PasswordId = "background-edit";
    edit.Name = "before local edit";
    edit.Password = Stored(key, "background test secret");
    db.InsertPasswordInfo(edit);
    deleted = edit; deleted.PasswordId = "background-delete";
    db.InsertPasswordInfo(deleted);
    unchanged = edit; unchanged.PasswordId = "background-unchanged";
    db.InsertPasswordInfo(unchanged);
    std::vector<std::shared_ptr<PasswordColumnInfo>> baseline;
    db.GetPasswordInfoList(baseline, true);
    std::map<std::string, std::string> knownBase;
    for (const auto& record : baseline) knownBase[record->PasswordId] = EncryptPassword(key, RecordJson(*record, key).dump());
    db.ApplySyncIfUnchanged(baseline, baseline, static_cast<unsigned int>(time(nullptr)),
        SyncStorageId({{"webdav_hostname", "https://example.invalid/"}}), knownBase);
    Json document = {{"schema", 2}, {"data", Json::array()}};
    for (const auto& record : baseline)
    {
        auto json = RecordJson(*record, key);
        if (record->PasswordId.compare(0, 11, "background-") == 0)
        {
            json["Name"] = "newer remote value";
            json["ModifiedAt"] = record->ModifiedAt + 100000;
        }
        document["data"].push_back(json);
    }
    auto remoteOnly = RecordJson(unchanged, key);
    remoteOnly["PasswordId"] = "background-remote-only";
    document["data"].push_back(remoteOnly);
    const auto incomingEditTime = edit.ModifiedAt + 100000;
    std::string serverBody = "PMS2:" + EncryptData(webdavPassword, document.dump());
    TestSignal downloading, continueDownload;
    BackgroundSync worker;
    requestOverride = [&](const wchar_t* method, const std::string&, const std::string& body,
                          const std::wstring&) {
        if (std::wstring(method) == L"GET")
        {
            downloading.Set();
            if (!continueDownload.Wait()) throw std::runtime_error("Simulated slow GET timed out.");
            return Response{200, serverBody, L"\"background-etag\""};
        }
        serverBody = body;
        return Response{204, "", L""};
    };
    auto run = [&](const std::shared_ptr<SyncControl>& control, const BackgroundSync::Progress& progress) {
        SyncPassword sync({{"webdav_hostname", "https://example.invalid/"}, {"webdav_username", "test"},
                           {"webdav_password", webdavPassword}}, 0, key);
        sync.RunSync(control, progress);
        SyncEvent result;
        result.stage = sync.HasPendingLocalChanges() ? SyncStage::LocalChangesPending : SyncStage::Succeeded;
        result.refreshViews = sync.LocalDatabaseChanged();
        return result;
    };
    Check(worker.Start(run, {}), "Cannot start production sync in the background");
    Check(downloading.Wait(), "Background sync never reached the simulated network wait");
    edit.Name = "edited while downloading";
    db.UpdateControlInfo(edit);
    db.RemovePasswordInfo(deleted);
    auto inserted = edit;
    inserted.PasswordId = "background-new-local";
    inserted.Name = "created while downloading";
    db.InsertPasswordInfo(inserted);
    PasswordColumnInfo read;
    Check(db.GetPasswordInfo(read, edit.PasswordId) && read.Name == edit.Name,
          "UI database connection could not work during a network wait");
    continueDownload.Set();
    auto result = WaitForBackground(worker);
    Check(result.stage == SyncStage::LocalChangesPending && result.refreshViews,
          "Concurrent local edits were not reported as pending");
    Check(db.GetPasswordInfo(read, edit.PasswordId) && read.Name == edit.Name &&
              read.ModifiedAt > incomingEditTime,
          "Background sync overwrote or failed to preserve the local edit version");
    Reject([&]() { db.UpdateControlInfo(edit, false, edit.ModifiedAt); },
           "Stale detail dialog could overwrite a synchronization update");
    Check(db.GetPasswordInfo(read, deleted.PasswordId) && read.Isdelete == 1,
          "Background sync resurrected a concurrently deleted record");
    Check(db.GetPasswordInfo(read, inserted.PasswordId) && read.Name == inserted.Name,
          "Background sync lost a concurrent insertion");
    Check(db.GetPasswordInfo(read, unchanged.PasswordId) && read.Name == "newer remote value",
          "Unchanged local record did not receive the remote edit");
    Check(db.IsExist("background-remote-only"), "Remote-only background record was not imported");
    Check(worker.Start(run, {}), "Cannot run follow-up synchronization");
    result = WaitForBackground(worker);
    Check(result.stage == SyncStage::Succeeded, "Follow-up sync did not finish cleanly");
    auto uploaded = ParseRecords(DecryptAuthenticated(webdavPassword, serverBody.substr(5)));
    Check(uploaded.at(edit.PasswordId)["Name"] == "edited while downloading" &&
              uploaded.at(deleted.PasswordId)["Isdelete"] == 1 && uploaded.count(inserted.PasswordId) == 1,
          "Next synchronization did not upload the preserved local modifications");
    auto cancelled = std::make_shared<SyncControl>();
    cancelled->Cancel();
    int networkCalls = 0;
    requestOverride = [&](const wchar_t*, const std::string&, const std::string&, const std::wstring&) {
        ++networkCalls;
        return Response{};
    };
    SyncPassword stopped({{"webdav_password", webdavPassword}}, 0, key);
    Reject([&]() { stopped.RunSync(cancelled); }, "Cancelled sync was allowed to start");
    Check(networkCalls == 0, "Cancelled sync still performed a network operation");
    requestOverride = {};
}

#include "SyncFeatureTests.h"
#include "InitializationTests.h"

int main()
{
    if (!AfxWinInit(GetModuleHandle(nullptr), nullptr, GetCommandLine(), 0))
        return 2;
    try
    {
        // Executable lives under tests/bin. Require a clean, disposable test directory.
        for (const char *name : {"PasswordDB.db", "DecryptKey.key", "SysncConfig"})
            if (GetFileAttributesA(AppDataPath(name).c_str()) != INVALID_FILE_ATTRIBUTES)
                throw std::runtime_error(
                    "Use a fresh isolated test output directory; refusing to touch existing data.");
        SetCurrentDirectoryA(std::filesystem::path(AppDataPath("unused")).parent_path().string().c_str());
        if (getenv("PWM_INITIALIZATION_ONLY"))
        {
            CheckFreshInitialization();
            std::cout << "PASS: " << checks << " fresh initialization checks.\n";
            return 0;
        }
        if (getenv("PWM_NETWORK_ONLY"))
        {
            CheckRealHttpsServices();
            std::cout << "PASS: " << checks << " real HTTPS WebDAV/S3 integration checks.\n";
            return 0;
        }
        CheckMenuStatus();
        CheckPasswordSearch();
        CheckBackgroundWorker();
        Check(GenerateEncryptionKey().size() == 64, "Master encryption key length");
        const std::string key(32, 'k');
        const std::string chineseSettings = "\xd6\xd0\xce\xc4";
        SyncPassword savedSettings({{"backend", "webdav"}, {"sync_passphrase", "separate-sync-key"},
                                    {"webdav_hostname", "https://example.invalid/" + chineseSettings},
                                    {"webdav_username", chineseSettings},
                                    {"webdav_password", "test-only-settings-password"}}, 1, key);
        savedSettings.SaveConfig();
        std::string configText;
        Check(ReadFileToString(AppDataPath(SYNCONFIG_FILE).c_str(), configText), "Read saved settings");
        Check(configText.find("test-only-settings-password") == std::string::npos,
              "Settings contain a plaintext WebDAV password");
        Json utf8Settings = Json::parse(configText);
        Check(utf8Settings.at("Options").at("webdav_username") == Utf8(chineseSettings), "Settings are not UTF-8");
        SyncPassword restoredSettings({}, 0, key);
        Check(restoredSettings.ReadSysncConfig() && restoredSettings.m_bAutoSync == 1 &&
                  restoredSettings.m_WebDavOptions == savedSettings.m_WebDavOptions,
              "Chinese settings/automatic sync round trip");
        savedSettings.m_bAutoSync = 0;
        savedSettings.SaveConfig();
        Check(restoredSettings.ReadSysncConfig() && restoredSettings.m_bAutoSync == 0,
              "Automatic sync cannot be disabled");
        Json legacySettings = {{WEBDAVURL, Utf8(savedSettings.m_WebDavOptions.at("webdav_hostname"))},
                               {WEBDAVUSER, Utf8(chineseSettings)},
                               {WEBDAVPASSWORD, EncryptPassword(key, "test-only-settings-password")}, {AUTOSYSNC, 1}};
        Check(WriteStringToFile(AppDataPath(SYNCONFIG_FILE).c_str(), LocalText(legacySettings.dump())),
              "Write legacy ANSI settings");
        Check(restoredSettings.ReadSysncConfig() && restoredSettings.m_WebDavOptions.at("webdav_username") == chineseSettings &&
                  restoredSettings.m_WebDavOptions.at("sync_passphrase") == "test-only-settings-password",
              "Legacy Chinese settings cannot be read");
        const std::string binary("a\0b\0c", 5);
        Check(base64_decode(base64_encode(binary.data(), static_cast<int>(binary.size()))) == binary,
              "Binary Base64 round trip");
        Reject([] { base64_decode("####"); }, "Invalid Base64 accepted");
        for (const std::string plain :
             {std::string(), std::string("1234567890123456"), binary, std::string(4097, 'x')})
        {
            auto encrypted = EncryptData("any-length-password", plain);
            Check(DecryptData("any-length-password", encrypted) == plain, "GCM round trip");
            Check(EncryptData("any-length-password", plain) != encrypted, "Random IV/salt reuse");
            Reject([&] { DecryptData("wrong", encrypted); }, "Wrong password accepted");
            encrypted.back() ^= 1;
            Reject([&] { DecryptData("any-length-password", encrypted); }, "Tampered ciphertext accepted");
        }
        auto damagedHeader = EncryptData(std::string(32, 'k'), "1234567890123456");
        damagedHeader[0] ^= 1;
        Reject(
            [&] {
                DecryptPassword(
                    std::string(32, 'k'),
                    "v2:" + base64_encode(damagedHeader.data(), static_cast<int>(damagedHeader.size())));
            },
            "New ciphertext downgraded to legacy CBC");
        const std::string legacyKey(32, 'k');
        Check(DecryptData(legacyKey, LegacyEncrypt(legacyKey, "legacy password")) == "legacy password",
              "Legacy decryption");
        std::string md5;
        md5_buffer_string(reinterpret_cast<const unsigned char *>("master"), 6, md5);
        Check(WriteStringToFile(AppDataPath(KEY_FILE).c_str(),
                                LegacyEncrypt(md5, std::string(SIGN) + legacyKey)),
              "Write legacy key");
        std::string loaded;
        Check(!LoadDecryptKey("wrong", loaded), "Wrong master password accepted");
        Check(LoadDecryptKey("master", loaded) && loaded == std::string(SIGN) + legacyKey,
              "Legacy key migration");
        std::string migrated;
        ReadFileToString(AppDataPath(KEY_FILE).c_str(), migrated);
        Check(migrated.compare(0, 4, "PMG2") == 0, "Key not migrated to GCM");
        Check(GetFileAttributesA(AppDataPath("DecryptKey.key.legacy.bak").c_str()) != INVALID_FILE_ATTRIBUTES,
              "No legacy key backup");
        Check(LoadDecryptKey("master", loaded), "Migrated key cannot be reopened");
        Check(WriteStringToFile(AppDataPath("empty").c_str(), ""), "Empty atomic write");
        Check(ReadFileToString(AppDataPath("empty").c_str(), migrated) && migrated.empty(), "Empty read");
        const std::vector<std::string> alphabets = {"0123456789", "abcdefghijklmnopqrstuvwxyz",
                                                    "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "!@#"};
        std::set<std::string> generated;
        for (int i = 0; i < 100; ++i)
        {
            auto password = GeneratePassword(alphabets, 24);
            Check(password.size() == 24, "Password length");
            for (auto &alphabet : alphabets)
                Check(password.find_first_of(alphabet) != std::string::npos,
                      "Missing selected character type");
            generated.insert(password);
        }
        Check(generated.size() == 100, "Duplicate random passwords");
        Reject([&] { GeneratePassword(alphabets, 3); }, "Too short password accepted");
        Reject([&] { GeneratePassword(alphabets, -1); }, "Negative length accepted");
        // Seed the actual old schema, then test production migration and query code.
        {
            SQLite::Database old(AppDataPath("PasswordDB.db"), SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
            old.exec("CREATE TABLE PasswordInfo(id INTEGER PRIMARY KEY AUTOINCREMENT,PasswordId TEXT,Name "
                     "TEXT,Username TEXT,Password TEXT,Url TEXT,Notes TEXT,Isdelete INTEGER,GroupName TEXT)");
            old.exec("CREATE TABLE VerisonInfo(version TEXT,synctime INTEGER)");
            old.exec("INSERT INTO VerisonInfo VALUES('old',123)");
            SQLite::Statement insert(
                old, "INSERT INTO PasswordInfo VALUES(1,'legacy','old','alice',?,'url','note',0,'default')");
            auto legacyCipher = LegacyEncrypt(key, "old password");
            insert.bind(1, base64_encode(legacyCipher.data(), static_cast<int>(legacyCipher.size())));
            insert.exec();
        }
        auto &db = SqliteDatabase::GetDBController();
        PasswordColumnInfo old;
        Check(db.GetPasswordInfo(old, "legacy") && old.Username == "alice" && old.ModifiedAt == 123000,
              "Schema migration/username conversion");
        Check(GetFileAttributesA(AppDataPath("PasswordDB.db.pre-migration.bak").c_str()) !=
                  INVALID_FILE_ATTRIBUTES,
              "No migration backup");
        auto p = std::make_shared<PasswordColumnInfo>();
        p->PasswordId = "local";
        p->Name = "quote\"; SELECT 1; --";
        p->Username = "alice";
        p->Notes = "apostrophe ' and double quote \"";
        p->Password = Stored(key, "local secret");
        db.InsertPasswordInfo(*p);
        PasswordColumnInfo roundTrip;
        Check(db.GetPasswordInfo(roundTrip, p->PasswordId) && roundTrip.Name == p->Name &&
                  roundTrip.Notes == p->Notes && roundTrip.Username == "alice",
              "Parameterized SQL round trip");
        auto firstTime = p->ModifiedAt;
        db.UpdateControlInfo(*p);
        Check(p->ModifiedAt > firstTime, "Record timestamp did not advance");
        auto maxTimestamp = *p;
        maxTimestamp.ModifiedAt = LLONG_MAX;
        db.UpdateControlInfo(maxTimestamp, true);
        Reject([&] { db.UpdateControlInfo(maxTimestamp); }, "Record timestamp overflow accepted");
        db.UpdateControlInfo(*p, true);
        db.RemovePasswordInfo(*p);
        std::vector<std::shared_ptr<PasswordColumnInfo>> live, all;
        db.GetPasswordInfoList(live);
        db.GetPasswordInfoList(all, true);
        Check(live.size() == 1 && all.size() == 2, "Deletion tombstone missing");
        Check(FilterPasswordRecords(all, "quote").empty(), "Search returned a database deletion tombstone");
        auto renamed = old;
        renamed.Name = "Search after editing";
        db.UpdateControlInfo(renamed);
        db.GetPasswordInfoList(live);
        auto editedSearch = FilterPasswordRecords(live, "AFTER EDITING");
        Check(editedSearch.size() == 1 && editedSearch.front()->PasswordId == old.PasswordId,
              "Search did not reflect an edited database record");
        db.UpdateControlInfo(old, true);
        // A failure after an earlier update must roll back the entire batch.
        auto a = std::make_shared<PasswordColumnInfo>(old);
        a->Name = "must roll back";
        auto b = std::make_shared<PasswordColumnInfo>(old);
        b->PasswordId = "new";

        {
            SQLite::Database raw(AppDataPath("PasswordDB.db"), SQLite::OPEN_READWRITE);
            raw.exec("CREATE TRIGGER reject_new BEFORE INSERT ON PasswordInfo WHEN NEW.PasswordId='new' "
                     "BEGIN SELECT RAISE(ABORT,'simulated insert failure'); END");
        }
        Reject([&] { db.ApplySync({a, b}); }, "Broken batch was accepted");
        Check(db.GetPasswordInfo(roundTrip, "legacy") && roundTrip.Name == "old" && !db.IsExist("new"),
              "Transaction did not roll back");
        {
            SQLite::Database raw(AppDataPath("PasswordDB.db"), SQLite::OPEN_READWRITE);
            raw.exec("DROP TRIGGER reject_new");
        }
        auto remoteRecord = RecordJson(old, key);
        remoteRecord["PasswordId"] = "remote";
        remoteRecord["Name"] = "remote name";
        remoteRecord["ModifiedAt"] = 999999LL;
        remoteRecord["Password"] = "remote secret";
        Json remoteDocument = {{"schema", 2}, {"time", 1000}, {"data", Json::array({remoteRecord})}};
        const std::string webdavPassword = "short";
        std::string remoteBody = "PMS2:" + EncryptData(webdavPassword, remoteDocument.dump());
        int uploads = 0;
        requestOverride = [&](const wchar_t *method, const std::string &, const std::string &body,
                              const std::wstring &condition) {
            if (std::wstring(method) == L"GET")
                return Response{200, remoteBody, L"\"v1\""};
            Check(condition == L"If-Match: \"v1\"\r\n", "Upload did not use ETag");
            ++uploads;
            auto records = ParseRecords(DecryptAuthenticated(webdavPassword, body.substr(5)));
            Check(records.size() == 3 && records.at("local")["Isdelete"] == 1,
                  "Merged data/tombstone missing");
            remoteBody = body;
            return Response{204, "", L""};
        };
        SyncPassword sync({{"webdav_hostname", "https://example.invalid/"},
                           {"webdav_username", "test"},
                           {"webdav_password", webdavPassword}},
                          0, key);
        Check(sync.RunSync() && uploads == 1, "Sync failed");
        Check(db.GetPasswordInfo(roundTrip, "remote") &&
                  DecryptPassword(key, roundTrip.Password) == "remote secret",
              "Imported password damaged");
        Check(!std::filesystem::exists(AppDataPath(SYNCTMPDATAFILE)), "Plaintext temporary file created");
        Json extendedDocument = Json::parse(DecryptAuthenticated(webdavPassword, remoteBody.substr(5)));
        for (auto& item : extendedDocument["data"])
            item["client_extension"] = "ignored metadata";
        remoteBody = "PMS2:" + EncryptData(webdavPassword, extendedDocument.dump());
        Check(sync.RunSync() && uploads == 2, "Extension metadata caused a false record conflict");
        auto before = roundTrip;
        remoteRecord["Name"] = "remote changed";
        remoteRecord["ModifiedAt"] = 1000000LL;
        remoteDocument["data"] = Json::array({remoteRecord});
        remoteBody = "PMS2:" + EncryptData(webdavPassword, remoteDocument.dump());
        requestOverride = [&](const wchar_t *method, const std::string &, const std::string &,
                              const std::wstring &) {
            return std::wstring(method) == L"GET" ? Response{200, remoteBody, L"\"v2\""}
                                                  : Response{412, "", L""};
        };
        Reject([&] { sync.RunSync(); }, "Concurrent upload accepted");
        Check(db.GetPasswordInfo(roundTrip, "remote") && roundTrip.Name == before.Name,
              "Failed upload changed database");
        requestOverride = [](const wchar_t *, const std::string &, const std::string &,
                             const std::wstring &) { return Response{401, "", L""}; };
        Reject([&] { sync.RunSync(); }, "Authentication failure triggered upload");
        requestOverride = [&](const wchar_t *, const std::string &, const std::string &,
                              const std::wstring &) { return Response{200, remoteBody, L""}; };
        Reject([&] { sync.RunSync(); }, "Missing ETag accepted");
        auto conflict = RecordJson(roundTrip, key);
        conflict["Name"] = "same timestamp conflict";
        remoteBody = "PMS2:" + EncryptData(webdavPassword,
                                           Json{{"schema", 2}, {"data", Json::array({conflict})}}.dump());
        requestOverride = [&](const wchar_t *, const std::string &, const std::string &,
                              const std::wstring &) { return Response{200, remoteBody, L"\"v3\""}; };
        Reject([&] { sync.RunSync(); }, "Equal timestamp conflict silently overwritten");

        auto validRecord = RecordJson(roundTrip, key);
        Reject([&] { ParseRecords(Json{{"schema", 2.5}, {"data", Json::array({validRecord})}}.dump()); },
               "Fractional schema version accepted");
        for (const char* field : {"ModifiedAt", "Isdelete"})
        {
            auto invalid = validRecord;
            invalid.erase(field);
            Reject([&] { ParseRecords(Json{{"schema", 2}, {"data", Json::array({invalid})}}.dump()); },
                   "Modern record with missing metadata accepted");
        }
        for (const Json& invalidTime : {Json(1.5), Json("123"), Json(true), Json(-1), Json(ULLONG_MAX)})
        {
            auto invalid = validRecord;
            invalid["ModifiedAt"] = invalidTime;
            Reject([&] { ParseRecords(Json{{"schema", 2}, {"data", Json::array({invalid})}}.dump()); },
                   "Invalid record timestamp accepted");
        }
        auto invalidRecord = validRecord;
        invalidRecord["Notes"] = std::string("hidden\0suffix", 13);
        Reject([&] { ParseRecords(Json{{"schema", 2}, {"data", Json::array({invalidRecord})}}.dump()); },
               "Embedded null text accepted");
        invalidRecord = validRecord;
        invalidRecord["Isdelete"] = true;
        Reject([&] { ParseRecords(Json{{"schema", 2}, {"data", Json::array({invalidRecord})}}.dump()); },
               "Boolean deletion flag accepted");
        invalidRecord = validRecord;
        invalidRecord.erase("ModifiedAt");
        remoteBody = "PMS2:" + EncryptData(webdavPassword,
                            Json{{"schema", 2}, {"data", Json::array({invalidRecord})}}.dump());
        int invalidUploads = 0;
        requestOverride = [&](const wchar_t* method, const std::string&, const std::string&,
                              const std::wstring&) {
            if (std::wstring(method) == L"GET")
                return Response{200, remoteBody, L"\"invalid-data\""};
            ++invalidUploads;
            return Response{204, "", L""};
        };
        Reject([&] { sync.RunSync(); }, "Malformed remote record was synchronized");
        Check(invalidUploads == 0 && db.GetPasswordInfo(roundTrip, "remote") && roundTrip.Name == before.Name,
              "Malformed remote file caused an upload or local modification");
        remoteBody = "PMS2:" + EncryptData(webdavPassword,
                            Json{{"schema", 2}, {"data", Json::array({validRecord})}}.dump());
        for (const std::wstring etag : {L"W/\"weak\"", L"unquoted", L"\"a\"b\"", L"\"x\r\n\"", L"\"a b\""})
        {
            invalidUploads = 0;
            requestOverride = [&](const wchar_t* method, const std::string&, const std::string&,
                                  const std::wstring&) {
                if (std::wstring(method) == L"GET")
                    return Response{200, remoteBody, etag};
                ++invalidUploads;
                return Response{204, "", L""};
            };
            Reject([&] { sync.RunSync(); }, "Invalid or weak ETag accepted");
            Check(invalidUploads == 0, "Invalid ETag triggered an upload");
        }

        // First sync only creates the remote file after a confirmed 404,
        // and If-None-Match prevents overwriting a concurrently created file.
        int created = 0;
        requestOverride = [&](const wchar_t *method, const std::string &, const std::string &,
                              const std::wstring &condition) {
            std::wstring verb(method);
            if (verb == L"GET")
                return Response{404, "", L""};
            if (verb == L"MKCOL")
                return Response{201, "", L""};
            Check(condition == L"If-None-Match: *\r\n", "Initial upload lacks create-only condition");
            ++created;
            return Response{201, "", L""};
        };
        Check(sync.RunSync() && created == 1, "First sync failed");
        // Chinese MFC/ANSI text must survive UTF-8 transport without replacement.
        std::string chinese = "\xd6\xd0\xce\xc4";
        Check(LocalText(Utf8(chinese)) == chinese, "Chinese sync text conversion");
        Json legacyRecord = RecordJson(old, key);
        legacyRecord.erase("ModifiedAt");
        legacyRecord["Password"] = std::string("old password\0\0", 14);
        auto legacyRecords =
            ParseRecords(Json{{"time", 123}, {"data", Json::array({legacyRecord.dump()})}}.dump());
        Check(legacyRecords.at("legacy")["Password"] == "old password" &&
                  legacyRecords.at("legacy")["ModifiedAt"] == 123000,
              "Legacy sync padding/time conversion");
        CheckConcurrentBackgroundSync(key, webdavPassword);
        CheckS3Signing();
        CheckHistoryAndConflicts(key);
        CheckVersionWindows(key);
        requestOverride = {};
        Reject(
            [&] {
                Request({{"webdav_hostname", "http://example.invalid"},
                         {"webdav_username", "test"},
                         {"webdav_password", "x"}},
                        L"GET", "");
            },
            "HTTP accepted");
        std::cout << "PASS: " << checks
                  << " checks (crypto, legacy migration, random passwords, SQL, transactions, sync and "
                     "concurrency, search).\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << "\n";
        return 1;
    }
}
