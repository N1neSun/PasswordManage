#pragma once

void CheckS3Signing()
{
    const auto signedRequest = SignS3("GET", "/test.txt", "examplebucket.s3.amazonaws.com", "",
        "AKIAIOSFODNN7EXAMPLE", "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY", "us-east-1", "20130524T000000Z", "",
        {{"range", "bytes=0-9"}});
    Check(signedRequest.at("authorization").find("Signature=f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41") != std::string::npos,
          "S3 SigV4 signature does not match the AWS published test vector");
    Check(S3EncodePath("a//b $%") == "a//b%20%24%25", "S3 URI encoding normalized a key or encoded it incorrectly");
    auto withToken = SignS3("PUT", "/bucket/key", "localhost:9000", std::string("a\0b", 3), "access", "secret",
                           "us-east-1", "20260101T010203Z", "temporary-token", {{"if-none-match", "*"}});
    Check(withToken.at("x-amz-security-token") == "temporary-token" &&
              withToken.at("authorization").find("if-none-match") != std::string::npos,
          "S3 session token or conditional write was omitted from signing");
    Reject([] { S3Endpoint({{"s3_endpoint", "http://example.invalid"}}); }, "Plain HTTP S3 endpoint accepted");
    Reject([] { S3Endpoint({{"s3_endpoint", "https://user:secret@example.invalid"}}); }, "Embedded S3 credentials accepted");
    Reject([] { SignS3("GET", "/", "host", "", "access\r\nInjected: yes", "secret", "region", "20260101T010203Z"); },
           "S3 header injection accepted");
    Check(S3Endpoint({{"s3_region", "cn-north-1"}}) == "https://s3.cn-north-1.amazonaws.com.cn", "AWS China endpoint selection failed");
    Check(KeyedSha256Hex("vault key", "version") == KeyedSha256Hex("vault key", "version") &&
              KeyedSha256Hex("vault key", "version") != KeyedSha256Hex("other vault key", "version"),
          "Conflict fingerprints are unstable or independent of the vault key");
    Reject([] { KeyedSha256Hex("", "version"); }, "A conflict fingerprint accepted a missing vault key");
}

void CheckHistoryAndConflicts(const std::string& key)
{
    auto& db = SqliteDatabase::GetDBController();
    db.ConfigureHistoryKey(key);
    PasswordColumnInfo history;
    history.PasswordId = "history-feature"; history.Name = "first historical name";
    history.Password = Stored(key, "first historical password");
    db.InsertPasswordInfo(history);
    history.Name = "second historical name"; history.Password = Stored(key, "second historical password");
    db.UpdateControlInfo(history);
    db.RemovePasswordInfo(history);
    auto versions = db.ListHistory(history.PasswordId);
    Check(versions.size() == 3, "Create, edit and delete did not preserve history");
    for (const auto& version : versions)
        Check(version.snapshot.find("historical password") == std::string::npos,
              "History contains an unencrypted snapshot");
    const auto first = versions.back();
    auto archived = OpenRecordVersion(first.snapshot, key);
    Check(archived.Name == "first historical name" && DecryptPassword(key, archived.Password) == "first historical password",
          "Historical snapshot did not round-trip");
    Reject([&] { OpenRecordVersion(first.snapshot, "wrong key"); }, "Wrong history key accepted");
    db.RestoreHistory(first.id);
    PasswordColumnInfo restored;
    Check(db.GetPasswordInfo(restored, history.PasswordId) && !restored.Isdelete && restored.Name == archived.Name,
          "History restoration did not restore the record");
    Check(db.ListHistory(history.PasswordId).size() == 4, "Restoring a version erased history");

    PasswordColumnInfo conflict;
    conflict.PasswordId = "conflict-feature"; conflict.Name = "common base";
    conflict.Password = Stored(key, "common password"); db.InsertPasswordInfo(conflict);
    auto options = std::map<std::string, std::string>{{"backend", "webdav"}, {"webdav_hostname", "https://feature.invalid/dav"},
        {"webdav_username", "test"}, {"webdav_password", "login secret"}, {"sync_passphrase", "separate shared secret"}};
    std::vector<std::shared_ptr<PasswordColumnInfo>> records;
    db.GetPasswordInfoList(records, true);
    Json document = {{"schema", 3}, {"data", Json::array()}};
    for (const auto& record : records) document["data"].push_back(RecordJson(*record, key));
    std::string serverBody = "PMS2:" + EncryptData("separate shared secret", document.dump());
    int uploads = 0;
    requestOverride = [&](const wchar_t* method, const std::string&, const std::string& body, const std::wstring&) {
        if (std::wstring(method) == L"GET") return Response{200, serverBody, L"\"feature-etag\""};
        ++uploads; serverBody = body; return Response{204, "", L""};
    };
    SyncPassword sync(options, 1, key);
    Check(sync.RunSync(), "Cannot establish the three-way synchronization base");
    db.GetPasswordInfo(conflict, conflict.PasswordId);
    conflict.Name = "locally edited version"; db.UpdateControlInfo(conflict);
    document = Json::parse(DecryptAuthenticated("separate shared secret", serverBody.substr(5)));
    for (auto& record : document["data"])
        if (record["PasswordId"] == conflict.PasswordId)
        { record["Name"] = "remotely edited version"; record["ModifiedAt"] = conflict.ModifiedAt + 50000; }
    serverBody = "PMS2:" + EncryptData("separate shared secret", document.dump());
    const int beforeUploads = uploads;
    Reject([&] { sync.RunSync(); }, "Concurrent edits were silently overwritten");
    Check(sync.HasConflicts() && uploads == beforeUploads, "Conflict synchronization uploaded data");
    auto pending = db.ListConflicts();
    auto item = std::find_if(pending.begin(), pending.end(), [&](const auto& row) { return row.passwordId == conflict.PasswordId; });
    Check(item != pending.end(), "Conflict variants were not saved");
    const auto conflictId = item->id;
    const auto disputedBody = serverBody, disputedFingerprint = item->remoteFingerprint;
    Check(OpenRecordVersion(item->localSnapshot, key).Name == "locally edited version" &&
              OpenRecordVersion(item->remoteSnapshot, key).Name == "remotely edited version", "Conflict snapshots were damaged");
    const auto count = pending.size();
    Reject([&] { sync.RunSync(); }, "Unresolved conflict was ignored");
    Check(db.ListConflicts().size() == count, "Repeated automatic attempt duplicated a conflict");
    db.ResolveConflict(conflictId, ConflictChoice::KeepBoth);
    Check(sync.RunSync(), "Resolved local choice was not accepted by follow-up sync");
    auto uploaded = ParseRecords(DecryptAuthenticated("separate shared secret", serverBody.substr(5)));
    Check(uploaded.at(conflict.PasswordId)["Name"] == "locally edited version", "Local conflict choice was overwritten");
    bool copiedRemote = false;
    for (const auto& record : uploaded)
        if (record.first != conflict.PasswordId && record.second["Name"] == "remotely edited version (remote conflict)") copiedRemote = true;
    Check(copiedRemote, "Keep-both resolution did not preserve the remote record");
    Check(!db.HasResolvedConflict(SyncStorageId(options), conflict.PasswordId, disputedFingerprint),
          "A successful merge left a reusable conflict approval");
    db.GetPasswordInfo(conflict, conflict.PasswordId);
    conflict.Name = "new edit after the resolved merge"; db.UpdateControlInfo(conflict);
    serverBody = disputedBody;
    Reject([&] { sync.RunSync(); }, "An old conflict choice approved a new concurrent edit");
    pending = db.ListConflicts();
    item = std::find_if(pending.begin(), pending.end(), [&](const auto& row) { return row.passwordId == conflict.PasswordId; });
    Check(item != pending.end(), "A repeated remote version did not produce a new conflict");
    db.ResolveConflict(item->id, ConflictChoice::Local);
    Check(sync.RunSync(), "A newly resolved repeated version could not synchronize");
    versions = db.ListHistory(conflict.PasswordId);
    auto remoteHistory = std::find_if(versions.begin(), versions.end(), [](const auto& version) { return version.reason == "conflict-remote"; });
    Check(remoteHistory != versions.end(), "Resolved remote conflict was not available in history");
    db.RestoreHistory(remoteHistory->id);
    Check(db.GetPasswordInfo(restored, conflict.PasswordId) && restored.Name == "remotely edited version",
          "Restoring the archived remote conflict failed");
    Check(sync.RunSync(), "Restored history could not synchronize");
    for (const auto choice : {ConflictChoice::Local, ConflictChoice::Remote})
    {
        db.GetPasswordInfo(conflict, conflict.PasswordId);
        conflict.Name = choice == ConflictChoice::Local ? "choose local" : "discard this local edit";
        db.UpdateControlInfo(conflict);
        document = Json::parse(DecryptAuthenticated("separate shared secret", serverBody.substr(5)));
        for (auto& row : document["data"])
            if (row["PasswordId"] == conflict.PasswordId)
            { row["Name"] = "choose remote"; row["ModifiedAt"] = conflict.ModifiedAt + 2000; }
        serverBody = "PMS3:" + EncryptData("separate shared secret", document.dump());
        Reject([&] { sync.RunSync(); }, "New concurrent edits were ignored");
        pending = db.ListConflicts();
        item = std::find_if(pending.begin(), pending.end(), [&](const auto& row) { return row.passwordId == conflict.PasswordId; });
        Check(item != pending.end(), "New conflict was not saved");
        if (choice == ConflictChoice::Local)
        {
            const auto staleId = item->id;
            db.GetPasswordInfo(conflict, conflict.PasswordId);
            conflict.Name = "choose local after another edit"; db.UpdateControlInfo(conflict);
            Reject([&] { db.ResolveConflict(staleId, choice); }, "Stale conflict resolution overwrote a newer local edit");
            Reject([&] { sync.RunSync(); }, "Updated local conflict was ignored");
            pending = db.ListConflicts();
            int currentConflicts = 0;
            for (const auto& row : pending) if (row.passwordId == conflict.PasswordId) ++currentConflicts;
            Check(currentConflicts == 1, "Superseded conflicts stayed active");
            item = std::find_if(pending.begin(), pending.end(), [&](const auto& row) { return row.passwordId == conflict.PasswordId; });
        }
        db.ResolveConflict(item->id, choice);
        Check(sync.RunSync(), "Explicit conflict choice could not synchronize");
        db.GetPasswordInfo(restored, conflict.PasswordId);
        Check(restored.Name == (choice == ConflictChoice::Remote ? "choose remote" : "choose local after another edit"),
              "The selected conflict version was not applied");
    }
    db.GetPasswordInfo(conflict, conflict.PasswordId);
    db.RemovePasswordInfo(conflict);
    document = Json::parse(DecryptAuthenticated("separate shared secret", serverBody.substr(5)));
    for (auto& row : document["data"])
        if (row["PasswordId"] == conflict.PasswordId)
        { row["Name"] = "remote edit versus deletion"; row["ModifiedAt"] = conflict.ModifiedAt + 3000; }
    serverBody = "PMS3:" + EncryptData("separate shared secret", document.dump());
    Reject([&] { sync.RunSync(); }, "Delete-versus-edit conflict was lost");
    pending = db.ListConflicts();
    item = std::find_if(pending.begin(), pending.end(), [&](const auto& row) { return row.passwordId == conflict.PasswordId; });
    Check(item != pending.end(), "Deletion conflict missing");
    const auto deletionId = item->id;
    Reject([&] { db.ResolveConflict(deletionId, ConflictChoice::KeepBoth); }, "Keep-both accepted an ambiguous deletion");
    db.ResolveConflict(deletionId, ConflictChoice::Local);
    Check(sync.RunSync() && db.GetPasswordInfo(restored, conflict.PasswordId) && restored.Isdelete,
          "Chosen deletion was resurrected by synchronization");

    sync.SaveConfig();
    const auto beforeBody = serverBody;
    sync.m_WebDavOptions["webdav_password"] = "new login secret";
    sync.SaveConfig();
    SyncPassword settings({}, 0, key);
    Check(settings.ReadSysncConfig() && settings.m_WebDavOptions.at("sync_passphrase") == "separate shared secret",
          "Changing login credentials changed the encryption passphrase");
    settings.m_WebDavOptions["sync_passphrase"] = "rotated shared secret";
    Reject([&] { settings.RotatePassphrase("wrong previous passphrase"); }, "Wrong previous passphrase accepted");
    Check(serverBody == beforeBody, "Wrong migration key overwrote remote data");
    SyncPassword untouched({}, 0, key);
    Check(untouched.ReadSysncConfig() && untouched.m_WebDavOptions.at("sync_passphrase") == "separate shared secret",
          "Failed migration damaged saved settings");
    settings.RotatePassphrase("separate shared secret");
    Check(!ParseRecords(DecryptAuthenticated("rotated shared secret", serverBody.substr(5))).empty(), "Remote passphrase migration failed");
    Check(untouched.ReadSysncConfig() && untouched.m_WebDavOptions.at("sync_passphrase") == "rotated shared secret" &&
              !untouched.m_WebDavOptions.count("migration_pending"), "Completed migration retained pending state");
    const std::string unicodePassphrase = "\xd6\xd0\xce\xc4-key";
    settings.m_WebDavOptions["sync_passphrase"] = unicodePassphrase;
    settings.RotatePassphrase("rotated shared secret");
    Check(serverBody.compare(0, 5, "PMS3:") == 0 && !OpenRemote(serverBody, unicodePassphrase).empty(),
          "Unicode passphrase envelope failed");
    Check(untouched.ReadSysncConfig() && untouched.m_WebDavOptions.at("sync_passphrase") == unicodePassphrase,
          "Unicode encrypted settings did not round-trip");
    requestOverride = {};
}

void CheckRealHttpsServices()
{
    requestOverride = {};
    const std::string key(32, 'n');
    const std::string endpoint = getenv("PWM_TEST_URL"), ca = getenv("PWM_TEST_CA");
    auto& db = SqliteDatabase::GetDBController(); db.ConfigureHistoryKey(key);
    PasswordColumnInfo record;
    record.PasswordId = "real-network-record"; record.Name = "TLS fixture record";
    record.Password = Stored(key, "fictional network password"); db.InsertPasswordInfo(record);
    auto options = std::map<std::string, std::string>{{"backend", "webdav"}, {"webdav_hostname", endpoint + "/dav"},
        {"webdav_username", "tester"}, {"webdav_password", "test-login-old"}, {"sync_passphrase", "old shared passphrase"}, {"ca_bundle", ca}};
    auto adminOptions = std::map<std::string, std::string>{{"webdav_hostname", endpoint + "/__admin"},
        {"webdav_username", "admin"}, {"webdav_password", "fixture-admin"}, {"ca_bundle", ca}};
    auto admin = [&](Json command) {
        auto response = Request(adminOptions, L"POST", "", command.dump());
        if (response.status != 200) throw std::runtime_error("Fixture administration failed.");
        return Json::parse(response.body);
    };
    SyncPassword dav(options, 1, key);
    Check(dav.TestConnection(), "Trusted HTTPS WebDAV connection failed");
    auto untrusted = options; untrusted.erase("ca_bundle");
    SyncPassword badCertificate(untrusted, 0, key);
    Reject([&] { badCertificate.TestConnection(); }, "WinHTTP accepted an untrusted certificate");
    untrusted = options; untrusted["ca_bundle"] = getenv("PWM_TEST_WRONG_CA");
    SyncPassword wrongCa(untrusted, 0, key);
    Reject([&] { wrongCa.TestConnection(); }, "Private CA verification accepted an unrelated CA");
    untrusted = options;
    auto wrongHost = endpoint; wrongHost.replace(wrongHost.find("localhost"), 9, "127.0.0.1");
    untrusted["webdav_hostname"] = wrongHost + "/dav";
    SyncPassword nameMismatch(untrusted, 0, key);
    Reject([&] { nameMismatch.TestConnection(); }, "HTTPS hostname mismatch was accepted");
    Check(dav.RunSync(), "Real HTTPS first synchronization failed");
    Check(dav.RunSync(), "Real HTTPS conditional update failed");
    auto server = Request(options, L"GET", REMOTEFILE);
    Check(server.status == 200 && !server.etag.empty() &&
              ParseRecords(DecryptAuthenticated("old shared passphrase", server.body.substr(5))).count(record.PasswordId) == 1,
          "Real WebDAV upload is missing or damaged");
    const auto writes = admin(Json::object()).at("writes");
    admin({{"missing_etag", true}});
    Reject([&] { dav.RunSync(); }, "Real server response without ETag was accepted");
    Check(admin(Json::object()).at("writes") == writes, "Missing ETag caused an overwrite");
    admin({{"weak_etag", true}});
    Reject([&] { dav.RunSync(); }, "Real weak ETag was accepted");
    admin({{"change_before_put", true}});
    Reject([&] { dav.RunSync(); }, "Real conditional-write race was silently overwritten");
    Check(dav.RunSync(), "Real conditional-write retry failed");
    admin({{"drop_next_get", true}});
    Reject([&] { dav.RunSync(); }, "Dropped connection was reported as success");
    Check(dav.RunSync(), "Synchronization did not recover after a dropped connection");
    admin({{"fail_next_get", true}});
    Reject([&] { dav.RunSync(); }, "HTTP 503 was treated as a missing sync file");
    Check(dav.RunSync(), "Synchronization did not recover after HTTP 503");
    auto deniedOptions = options; deniedOptions["webdav_password"] = "incorrect password";
    SyncPassword denied(deniedOptions, 0, key);
    Check(!denied.TestConnection(), "WebDAV invalid credentials were accepted");
    Reject([&] { denied.RunSync(); }, "Unauthorized sync was accepted");

    admin({{"password", "test-login-new"}});
    dav.m_WebDavOptions["webdav_password"] = "test-login-new";
    dav.SaveConfig();
    Check(dav.RunSync(), "Login credential rotation changed the data encryption key");
    dav.m_WebDavOptions["sync_passphrase"] = "new shared passphrase";
    admin({{"drop_put_response", true}});
    Reject([&] { dav.RotatePassphrase("old shared passphrase"); }, "Lost migration response was not reported");
    SyncPassword resume({}, 0, key);
    Check(resume.ReadSysncConfig() && Option(resume.m_WebDavOptions, "migration_pending") == "1" &&
              Option(resume.m_WebDavOptions, "previous_passphrase") == "old shared passphrase",
          "Interrupted migration lost its recovery keys");
    Check(resume.RunSync(), "Interrupted migration could not resume after the remote write completed");
    SyncPassword finished({}, 0, key);
    Check(finished.ReadSysncConfig() && !finished.m_WebDavOptions.count("previous_passphrase") &&
              Option(finished.m_WebDavOptions, "sync_passphrase") == "new shared passphrase",
          "Successful migration did not finalize settings");
    options = finished.m_WebDavOptions;
    server = Request(options, L"GET", REMOTEFILE);
    Check(!ParseRecords(DecryptAuthenticated("new shared passphrase", server.body.substr(5))).empty(), "Migrated HTTPS data cannot be decrypted");

    auto s3Options = std::map<std::string, std::string>{{"backend", "s3"}, {"s3_endpoint", endpoint},
        {"s3_region", "us-east-1"}, {"s3_bucket", "test-bucket"}, {"s3_key", "folder//\xd6\xd0\xce\xc4 $.sync"},
        {"s3_access_key", "AKIATESTEXAMPLE"}, {"s3_secret_key", "fictional-s3-secret"},
        {"s3_session_token", "test-session"}, {"sync_passphrase", "S3 shared passphrase"}, {"ca_bundle", ca}};
    SyncPassword s3(s3Options, 1, key);
    Check(s3.TestConnection(), "Real HTTPS S3 signature validation failed");
    Check(s3.RunSync() && s3.RunSync(), "S3 first upload or conditional update failed");
    server = Request(s3Options, L"GET", REMOTEFILE);
    Check(ParseRecords(DecryptAuthenticated("S3 shared passphrase", server.body.substr(5))).count(record.PasswordId) == 1,
          "S3 request signed or addressed the wrong object");
    auto invalidS3 = s3Options; invalidS3["s3_secret_key"] = "wrong S3 secret";
    SyncPassword deniedS3(invalidS3, 0, key);
    Check(!deniedS3.TestConnection(), "S3 invalid signature was accepted");
    admin({{"s3_secret", "rotated-s3-secret"}});
    s3.m_WebDavOptions["s3_secret_key"] = "rotated-s3-secret";
    Check(s3.RunSync(), "S3 secret rotation changed the sync encryption key");
    s3.SaveConfig();
    std::string saved;
    ReadFileToString(AppDataPath(SYNCONFIG_FILE).c_str(), saved);
    Check(saved.find("rotated-s3-secret") == std::string::npos && saved.find("S3 shared passphrase") == std::string::npos,
          "S3 credentials or sync passphrase were saved in plaintext");

    admin({{"delay_next_get", 10}});
    BackgroundSync worker;
    Check(worker.Start([&](const auto& control, const auto& progress) {
        s3.RunSync(control, progress); return SyncEvent{};
    }, {}), "Cannot start real cancellable HTTPS synchronization");
    bool active = false;
    for (int i = 0; i < 30 && !active; ++i)
    { active = admin(Json::object()).at("active_delays").get<int>() > 0; if (!active) Sleep(100); }
    Check(active, "Real HTTPS cancellation fixture did not enter a slow request");
    const auto start = GetTickCount64(); worker.Cancel();
    const auto outcome = WaitForBackground(worker);
    Check(outcome.stage == SyncStage::Cancelled && GetTickCount64() - start < 5000,
          "Real HTTPS cancellation did not interrupt the network wait");
}
