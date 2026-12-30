#pragma once

void CheckFreshInitialization()
{
    const auto applicationDirectory = std::filesystem::path(AppDataPath("unused")).parent_path();
    const auto legacyDirectory = applicationDirectory / "legacy-work";
    std::filesystem::create_directory(legacyDirectory);
    const auto legacyDatabase = (legacyDirectory / "PasswordDB.db").string();
    {
        SQLite::Database source(legacyDatabase, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
        source.exec("CREATE TABLE PasswordInfo(id INTEGER PRIMARY KEY AUTOINCREMENT,PasswordId TEXT,Name TEXT,"
                    "Username TEXT,Password TEXT,Url TEXT,Notes TEXT,Isdelete INTEGER,GroupName TEXT)");
        source.exec("CREATE TABLE VerisonInfo(version TEXT,synctime INTEGER)");
        source.exec("INSERT INTO VerisonInfo VALUES('legacy',123)");
        source.exec("INSERT INTO PasswordInfo VALUES(1,'old-one','bbb','fixture','unused','','',0,'default')");
        source.exec("INSERT INTO PasswordInfo VALUES(2,'old-two','aaa','fixture','unused','','',0,'default')");
    }
    std::string original;
    Check(ReadFileToString(legacyDatabase.c_str(), original), "Cannot read isolated legacy fixture");
    Check(SetCurrentDirectoryA(legacyDirectory.string().c_str()) != FALSE, "Cannot select legacy working directory");
    Check(CreateNewVaultKey("fictional-new-master-password"), "Cannot create fresh fixture key");
    std::string loaded;
    Check(LoadDecryptKey("fictional-new-master-password", loaded) && loaded.size() == strlen(SIGN) + 64,
          "Fresh key cannot be reopened");
    std::string originalKey;
    Check(ReadFileToString(AppDataPath(KEY_FILE).c_str(), originalKey), "Cannot read fresh fixture key");
    Reject([] { CreateNewVaultKey("another-master-password"); }, "Creating a key overwrote an existing key");
    std::string afterKey;
    Check(ReadFileToString(AppDataPath(KEY_FILE).c_str(), afterKey) && afterKey == originalKey,
          "Rejected key creation changed the existing key");
    std::vector<std::shared_ptr<PasswordColumnInfo>> records;
    SqliteDatabase::GetDBController().GetPasswordInfoList(records, true);
    Check(records.empty(), "Fresh initialization silently imported records from the working-directory database");
    std::string after;
    Check(ReadFileToString(legacyDatabase.c_str(), after) && after == original, "Fresh initialization modified the legacy source database");
    // Simulate deleting only the key beside an existing vault. Never attach a
    // newly generated key to records belonging to the previous key.
    Check(DeleteFileA(AppDataPath(KEY_FILE).c_str()) != FALSE, "Cannot remove isolated fixture key");
    Reject([] { CreateNewVaultKey("another-master-password"); }, "Creating a key silently reused an existing database");
    Check(GetFileAttributesA(AppDataPath(KEY_FILE).c_str()) == INVALID_FILE_ATTRIBUTES,
          "Rejected creation left an incompatible key");
    Check(WriteStringToFile(AppDataPath(KEY_FILE).c_str(), originalKey), "Cannot restore isolated fixture key");
    Check(SetCurrentDirectoryA(applicationDirectory.string().c_str()) != FALSE, "Cannot restore fixture working directory");
}
