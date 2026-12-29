#include "SqliteDatabase.h"
#include "util.h"
#include "SQLiteCpp/Backup.h"
#include <chrono>
#include <stdexcept>
#include <limits>
#include <map>

namespace
{
long long Now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
std::shared_ptr<PasswordColumnInfo> ReadRow(SQLite::Statement &q)
{
    auto p = std::make_shared<PasswordColumnInfo>();
    p->id = q.getColumn("id").getInt();
    p->PasswordId = q.getColumn("PasswordId").getString();
    p->Name = q.getColumn("Name").getString();
    p->Username = q.getColumn("Username").getString();
    p->Password = q.getColumn("Password").getString();
    p->Url = q.getColumn("Url").getString();
    p->Notes = q.getColumn("Notes").getString();
    p->GroupName = q.getColumn("GroupName").getString();
    p->Isdelete = q.getColumn("Isdelete").getInt();
    p->ModifiedAt = q.getColumn("ModifiedAt").getInt64();
    return p;
}
void BindRecord(SQLite::Statement &q, const PasswordColumnInfo &p)
{
    q.bind(1, p.PasswordId);
    q.bind(2, p.Name);
    q.bind(3, p.Username);
    q.bind(4, p.Password);
    q.bind(5, p.Url);
    q.bind(6, p.Notes);
    q.bind(7, p.GroupName);
    q.bind(8, p.Isdelete);
    q.bind(9, p.ModifiedAt);
}
bool SameRecord(const PasswordColumnInfo& left, const PasswordColumnInfo& right)
{
    return left.PasswordId == right.PasswordId && left.ModifiedAt == right.ModifiedAt &&
           left.Name == right.Name && left.Username == right.Username && left.Password == right.Password &&
           left.Url == right.Url && left.Notes == right.Notes && left.GroupName == right.GroupName &&
           left.Isdelete == right.Isdelete;
}
} // namespace
SqliteDatabase::SqliteDatabase()
{
    InitDatabase();
}
SqliteDatabase::~SqliteDatabase() = default;
SqliteDatabase::SqliteDatabase(const std::string& existingPath)
    : db(std::make_unique<SQLite::Database>(existingPath, SQLite::OPEN_READWRITE))
{
    db->setBusyTimeout(5000);
}
std::unique_ptr<SqliteDatabase> SqliteDatabase::OpenForSync()
{
    // Schema initialization happens on the UI thread before a sync can start.
    return std::unique_ptr<SqliteDatabase>(new SqliteDatabase(AppDataPath("PasswordDB.db")));
}
bool SqliteDatabase::InitDatabase()
{
    const std::string databasePath = AppDataPath("PasswordDB.db");
    // Older builds used the working directory. Copy that database with SQLite,
    // rather than silently starting an empty vault when launched from elsewhere.
    if (GetFileAttributesA(databasePath.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesA("PasswordDB.db") != INVALID_FILE_ATTRIBUTES)
    {
        SQLite::Database source("PasswordDB.db", SQLite::OPEN_READONLY);
        SQLite::Database destination(databasePath, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
        SQLite::Backup snapshot(destination, source);
        if (snapshot.executeStep() != SQLITE_DONE)
            throw std::runtime_error("Cannot migrate the legacy database location.");
    }
    db = std::make_unique<SQLite::Database>(databasePath, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
    if (db->tableExists("PasswordInfo"))
    {
        bool needsMigration = true;
        {
            SQLite::Statement columns(*db, "PRAGMA table_info(PasswordInfo)");
            while (columns.executeStep())
                if (columns.getColumn("name").getString() == "ModifiedAt")
                    needsMigration = false;
        }
        const std::string backupPath = AppDataPath("PasswordDB.db.pre-migration.bak");
        if (needsMigration && GetFileAttributesA(backupPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            SQLite::Database destination(backupPath, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
            SQLite::Backup snapshot(destination, *db);
            if (snapshot.executeStep() != SQLITE_DONE)
                throw std::runtime_error("Cannot back up the database before migration.");
        }
    }
    db->setBusyTimeout(5000);
    SQLite::Transaction transaction(*db);
    db->exec("CREATE TABLE IF NOT EXISTS PasswordInfo(id INTEGER PRIMARY KEY AUTOINCREMENT, PasswordId TEXT "
             "NOT NULL, Name TEXT NOT NULL, Username TEXT NOT NULL, Password TEXT NOT NULL, Url TEXT, Notes "
             "TEXT, Isdelete INTEGER DEFAULT 0, GroupName TEXT, ModifiedAt INTEGER NOT NULL DEFAULT 0)");
    db->exec("CREATE TABLE IF NOT EXISTS VerisonInfo(version TEXT NOT NULL, synctime INTEGER)");
    if (!db->tableExists("PasswordInfo"))
        throw std::runtime_error("Cannot initialize password database.");
    bool hasModified = false;
    SQLite::Statement columns(*db, "PRAGMA table_info(PasswordInfo)");
    while (columns.executeStep())
        if (columns.getColumn("name").getString() == "ModifiedAt")
            hasModified = true;
    if (!hasModified)
    {
        db->exec("ALTER TABLE PasswordInfo ADD COLUMN ModifiedAt INTEGER NOT NULL DEFAULT 0");
        db->exec(
            "UPDATE PasswordInfo SET ModifiedAt=COALESCE((SELECT MAX(synctime)*1000 FROM VerisonInfo),0)");
    }
    db->exec("CREATE UNIQUE INDEX IF NOT EXISTS idx_password_id_unique ON PasswordInfo(PasswordId)");
    db->exec(
        "INSERT INTO VerisonInfo(version,synctime) SELECT '',0 WHERE NOT EXISTS(SELECT 1 FROM VerisonInfo)");
    transaction.commit();
    return true;
}
SqliteDatabase &SqliteDatabase::GetDBController()
{
    static SqliteDatabase instance;
    return instance;
}
bool SqliteDatabase::InsertPasswordInfo(PasswordColumnInfo &p, bool fromSync)
{
    if (p.PasswordId.empty())
    {
        char id[KEY_MAX_LEN] = {};
        if (!CreateUUID(id))
            throw std::runtime_error("Cannot generate record ID.");
        p.PasswordId = id;
    }
    if (!fromSync)
        p.ModifiedAt = Now();
    if (IsExist(p.PasswordId))
        throw std::runtime_error("Duplicate password record ID.");
    SQLite::Statement q(
        *db,
        "INSERT INTO PasswordInfo(PasswordId,Name,Username,Password,Url,Notes,GroupName,Isdelete,ModifiedAt) "
        "VALUES(?,?,?,?,?,?,?,?,?)");
    BindRecord(q, p);
    q.exec();
    return true;
}
bool SqliteDatabase::UpdateControlInfo(PasswordColumnInfo &p, bool fromSync, long long expectedModifiedAt)
{
    if (!fromSync)
    {
        PasswordColumnInfo old;
        if (!GetPasswordInfo(old, p.PasswordId))
            throw std::runtime_error("Password record no longer exists.");
        if (expectedModifiedAt >= 0 && old.ModifiedAt != expectedModifiedAt)
            throw std::runtime_error("This record changed during synchronization. Reopen it before saving.");
        if (old.ModifiedAt == (std::numeric_limits<long long>::max)())
            throw std::runtime_error("Record timestamp cannot be advanced.");
        p.ModifiedAt = (std::max)(Now(), old.ModifiedAt + 1);
    }
    SQLite::Statement q(*db, "UPDATE PasswordInfo SET "
                             "Name=?2,Username=?3,Password=?4,Url=?5,Notes=?6,GroupName=?7,Isdelete=?8,"
                             "ModifiedAt=?9 WHERE PasswordId=?1 AND (?10<0 OR ModifiedAt=?10)");
    BindRecord(q, p);
    q.bind(10, expectedModifiedAt);
    if (q.exec() != 1)
        throw std::runtime_error("Expected exactly one password record to update.");
    return true;
}
bool SqliteDatabase::UpdateControlInfoForXshell(PasswordColumnInfo &p)
{
    SQLite::Statement q(
        *db, "SELECT * FROM PasswordInfo WHERE Url=? AND Username=? AND GroupName=? AND Isdelete=0");
    q.bind(1, p.Url);
    q.bind(2, p.Username);
    q.bind(3, p.GroupName);
    if (!q.executeStep())
    {
        InsertPasswordInfo(p);
        return false;
    }
    p.PasswordId = q.getColumn("PasswordId").getString();
    return UpdateControlInfo(p);
}
bool SqliteDatabase::GetPasswordInfo(PasswordColumnInfo &p, const std::string &id)
{
    SQLite::Statement q(*db, "SELECT * FROM PasswordInfo WHERE PasswordId=?");
    q.bind(1, id);
    if (!q.executeStep())
        return false;
    p = *ReadRow(q);
    return true;
}
bool SqliteDatabase::GetPasswordInfoList(std::vector<std::shared_ptr<PasswordColumnInfo>> &out,
                                         bool includeDeleted)
{
    out.clear();
    SQLite::Statement q(*db, includeDeleted
                                 ? "SELECT * FROM PasswordInfo ORDER BY PasswordId"
                                 : "SELECT * FROM PasswordInfo WHERE Isdelete=0 ORDER BY PasswordId");
    while (q.executeStep())
        out.push_back(ReadRow(q));
    return true;
}
bool SqliteDatabase::GetGroupListInfo(std::vector<std::shared_ptr<PasswordColumnInfo>> &out)
{
    return GetPasswordInfoList(out);
}
bool SqliteDatabase::GetGroupListInfo(std::vector<std::shared_ptr<PasswordColumnInfo>> &out,
                                      const std::string &group)
{
    out.clear();
    SQLite::Statement q(*db,
                        "SELECT * FROM PasswordInfo WHERE GroupName=? AND Isdelete=0 ORDER BY PasswordId");
    q.bind(1, group);
    while (q.executeStep())
        out.push_back(ReadRow(q));
    return true;
}
bool SqliteDatabase::GetGroupInfoList(std::vector<std::string> &out)
{
    out.clear();
    SQLite::Statement q(*db,
                        "SELECT DISTINCT GroupName FROM PasswordInfo WHERE Isdelete=0 ORDER BY GroupName");
    while (q.executeStep())
        out.push_back(q.getColumn(0).getString());
    return true;
}
bool SqliteDatabase::IsExist(const std::string &id)
{
    SQLite::Statement q(*db, "SELECT 1 FROM PasswordInfo WHERE PasswordId=?");
    q.bind(1, id);
    return q.executeStep();
}
bool SqliteDatabase::IsExistByUrl(const std::string &url)
{
    SQLite::Statement q(*db, "SELECT 1 FROM PasswordInfo WHERE Url=? AND Isdelete=0");
    q.bind(1, url);
    return q.executeStep();
}
bool SqliteDatabase::RemovePasswordInfo(const PasswordColumnInfo &p)
{
    PasswordColumnInfo deleted = p;
    deleted.Isdelete = 1;
    return UpdateControlInfo(deleted);
}
void SqliteDatabase::ApplySync(const std::vector<std::shared_ptr<PasswordColumnInfo>> &records)
{
    SQLite::Transaction transaction(*db);
    for (auto &p : records)
    {
        if (IsExist(p->PasswordId))
            UpdateControlInfo(*p, true);
        else
            InsertPasswordInfo(*p, true);
    }
    transaction.commit();
}
bool SqliteDatabase::ApplySyncIfUnchanged(
    const std::vector<std::shared_ptr<PasswordColumnInfo>>& records,
    const std::vector<std::shared_ptr<PasswordColumnInfo>>& baseline, unsigned int syncTime)
{
    SQLite::Transaction transaction(*db);
    std::vector<std::shared_ptr<PasswordColumnInfo>> current;
    GetPasswordInfoList(current, true);
    std::map<std::string, std::shared_ptr<PasswordColumnInfo>> before, now;
    for (const auto& record : baseline)
        before.emplace(record->PasswordId, record);
    for (const auto& record : current)
        now.emplace(record->PasswordId, record);
    bool pending = before.size() != now.size();
    for (const auto& entry : before)
    {
        const auto found = now.find(entry.first);
        if (found == now.end() || !SameRecord(*entry.second, *found->second))
            pending = true;
    }
    for (const auto& record : records)
    {
        const auto original = before.find(record->PasswordId), latest = now.find(record->PasswordId);
        auto retainLocal = [&]() {
            if (latest != now.end() && latest->second->ModifiedAt <= record->ModifiedAt)
            {
                if (record->ModifiedAt == (std::numeric_limits<long long>::max)())
                    throw std::runtime_error("Cannot preserve a local edit beyond the remote timestamp.");
                auto preserved = *latest->second;
                preserved.ModifiedAt = record->ModifiedAt + 1;
                UpdateControlInfo(preserved, true);
            }
        };
        if (original != before.end())
        {
            if (latest == now.end() || !SameRecord(*original->second, *latest->second))
            {
                retainLocal();
                continue;
            }
            UpdateControlInfo(*record, true);
        }
        else if (latest == now.end())
            InsertPasswordInfo(*record, true);
        else
        {
            pending = true;
            retainLocal();
        }
    }
    SetSyncTimeInfo(syncTime);
    transaction.commit();
    return pending;
}
bool SqliteDatabase::GetVersionInfo(std::string &version)
{
    SQLite::Statement q(*db, "SELECT version FROM VerisonInfo LIMIT 1");
    version = q.executeStep() ? q.getColumn(0).getString() : "";
    return true;
}
bool SqliteDatabase::SetVersionInfo(const std::string &version)
{
    SQLite::Statement q(*db, "UPDATE VerisonInfo SET version=?");
    q.bind(1, version);
    q.exec();
    return true;
}
bool SqliteDatabase::InsertVersionInfo(const std::string &version, int time)
{
    SQLite::Transaction transaction(*db);
    SetVersionInfo(version);
    SetSyncTimeInfo(time);
    transaction.commit();
    return true;
}
bool SqliteDatabase::GetSyncTimeInfo(unsigned int &time)
{
    SQLite::Statement q(*db, "SELECT synctime FROM VerisonInfo LIMIT 1");
    time = q.executeStep() ? q.getColumn(0).getUInt() : 0;
    return true;
}
bool SqliteDatabase::SetSyncTimeInfo(const unsigned int &time)
{
    SQLite::Statement q(*db, "UPDATE VerisonInfo SET synctime=?");
    q.bind(1, time);
    q.exec();
    return true;
}
bool SqliteDatabase::InitSyncInfo()
{
    db->exec(
        "INSERT INTO VerisonInfo(version,synctime) SELECT '',0 WHERE NOT EXISTS(SELECT 1 FROM VerisonInfo)");
    return true;
}
bool SqliteDatabase::SyncInfoIsExist()
{
    SQLite::Statement q(*db, "SELECT 1 FROM VerisonInfo LIMIT 1");
    return q.executeStep();
}
