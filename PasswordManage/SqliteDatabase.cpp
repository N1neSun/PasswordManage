#include "SqliteDatabase.h"
#include "util.h"
#include "SQLiteCpp/Backup.h"
#include "RecordVersions.h"
#include <chrono>
#include <stdexcept>
#include <limits>
#include <map>

namespace
{
class Savepoint
{
public:
    Savepoint(SQLite::Database& database, const char* name) : m_db(database), m_name(name)
    { m_db.exec("SAVEPOINT " + m_name); }
    ~Savepoint()
    {
        if (!m_committed)
            try { m_db.exec("ROLLBACK TO " + m_name); m_db.exec("RELEASE " + m_name); } catch (...) {}
    }
    void Commit() { m_db.exec("RELEASE " + m_name); m_committed = true; }
private:
    SQLite::Database& m_db;
    std::string m_name;
    bool m_committed = false;
};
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
    // A new vault belongs to this executable directory. Legacy databases must
    // be moved explicitly with their matching key, never inferred from cwd.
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
    db->exec("CREATE TABLE IF NOT EXISTS RecordHistory(HistoryId INTEGER PRIMARY KEY AUTOINCREMENT,"
             "PasswordId TEXT NOT NULL,ModifiedAt INTEGER NOT NULL,CreatedAt INTEGER NOT NULL,Reason TEXT NOT NULL,"
             "Snapshot TEXT NOT NULL,UNIQUE(PasswordId,ModifiedAt))");
    db->exec("CREATE TABLE IF NOT EXISTS SyncBase(StorageId TEXT NOT NULL,PasswordId TEXT NOT NULL,Snapshot TEXT NOT NULL,"
             "PRIMARY KEY(StorageId,PasswordId))");
    db->exec("CREATE TABLE IF NOT EXISTS SyncConflicts(ConflictId INTEGER PRIMARY KEY AUTOINCREMENT,StorageId TEXT NOT NULL,"
             "PasswordId TEXT NOT NULL,LocalSnapshot TEXT NOT NULL,RemoteSnapshot TEXT NOT NULL,RemoteFingerprint TEXT NOT NULL,"
             "CreatedAt INTEGER NOT NULL,ResolvedAt INTEGER NOT NULL DEFAULT 0,Choice INTEGER NOT NULL DEFAULT -1,"
             "UNIQUE(StorageId,PasswordId,RemoteFingerprint,LocalSnapshot))");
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
    Savepoint atomic(*db, "insert_record");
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
    Archive(p, fromSync ? "sync-import" : "created");
    atomic.Commit();
    return true;
}
bool SqliteDatabase::UpdateControlInfo(PasswordColumnInfo &p, bool fromSync, long long expectedModifiedAt)
{
    Savepoint atomic(*db, "update_record");
    PasswordColumnInfo previous;
    if (GetPasswordInfo(previous, p.PasswordId))
        Archive(previous, "previous-version");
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
    Archive(p, fromSync ? "synchronized" : (p.Isdelete ? "deleted" : "edited"));
    atomic.Commit();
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
    const std::vector<std::shared_ptr<PasswordColumnInfo>>& baseline, unsigned int syncTime,
    const std::string& storageId, const std::map<std::string, std::string>& syncBase)
{
    for (const auto& record : baseline) PrepareHistory(*record);
    for (const auto& record : records) PrepareHistory(*record);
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
    if (!storageId.empty())
    {
        SQLite::Statement clear(*db, "DELETE FROM SyncBase WHERE StorageId=?");
        clear.bind(1, storageId); clear.exec();
        // A resolution authorizes only the next successful merge. Keep its
        // encrypted variants in history, but never reuse that choice forever.
        SQLite::Statement consumed(*db, "UPDATE SyncConflicts SET Choice=Choice+10 WHERE StorageId=? AND ResolvedAt>0 AND Choice IN (0,1,2)");
        consumed.bind(1, storageId); consumed.exec();
        SQLite::Statement settled(*db, "UPDATE SyncConflicts SET ResolvedAt=?,Choice=-2 WHERE StorageId=? AND ResolvedAt=0");
        settled.bind(1, Now()); settled.bind(2, storageId); settled.exec();
        for (const auto& entry : syncBase)
        {
            SQLite::Statement insert(*db, "INSERT INTO SyncBase(StorageId,PasswordId,Snapshot) VALUES(?,?,?)");
            insert.bind(1, storageId); insert.bind(2, entry.first); insert.bind(3, entry.second); insert.exec();
        }
    }
    transaction.commit();
    m_preparedHistory.clear();
    return pending;
}

void SqliteDatabase::PrepareHistory(const PasswordColumnInfo& record)
{
    if (m_historyKey.empty()) return;
    SQLite::Statement exists(*db, "SELECT 1 FROM RecordHistory WHERE PasswordId=? AND ModifiedAt=?");
    exists.bind(1, record.PasswordId); exists.bind(2, record.ModifiedAt);
    if (!exists.executeStep())
        m_preparedHistory[{record.PasswordId, record.ModifiedAt}] = SealRecordVersion(record, m_historyKey);
}
void SqliteDatabase::Archive(const PasswordColumnInfo& record, const std::string& reason)
{
    if (m_historyKey.empty()) return;
    SQLite::Statement exists(*db, "SELECT 1 FROM RecordHistory WHERE PasswordId=? AND ModifiedAt=?");
    exists.bind(1, record.PasswordId); exists.bind(2, record.ModifiedAt);
    if (exists.executeStep()) return;
    const auto prepared = m_preparedHistory.find({record.PasswordId, record.ModifiedAt});
    const auto snapshot = prepared == m_preparedHistory.end() ? SealRecordVersion(record, m_historyKey) : prepared->second;
    SQLite::Statement insert(*db, "INSERT OR IGNORE INTO RecordHistory(PasswordId,ModifiedAt,CreatedAt,Reason,Snapshot) VALUES(?,?,?,?,?)");
    insert.bind(1, record.PasswordId); insert.bind(2, record.ModifiedAt); insert.bind(3, Now());
    insert.bind(4, reason); insert.bind(5, snapshot); insert.exec();
}
std::vector<RecordVersionInfo> SqliteDatabase::ListHistory(const std::string& passwordId)
{
    SQLite::Statement query(*db, "SELECT * FROM RecordHistory WHERE (?='' OR PasswordId=?) ORDER BY HistoryId DESC");
    query.bind(1, passwordId); query.bind(2, passwordId);
    std::vector<RecordVersionInfo> results;
    while (query.executeStep())
        results.push_back({query.getColumn("HistoryId").getInt64(), query.getColumn("CreatedAt").getInt64(),
                           query.getColumn("PasswordId").getString(), query.getColumn("Reason").getString(),
                           query.getColumn("Snapshot").getString()});
    SQLite::Statement conflicts(*db, "SELECT * FROM SyncConflicts WHERE ResolvedAt>0 AND (?='' OR PasswordId=?)");
    conflicts.bind(1, passwordId); conflicts.bind(2, passwordId);
    while (conflicts.executeStep())
    {
        const auto id = conflicts.getColumn("ConflictId").getInt64();
        const auto time = conflicts.getColumn("CreatedAt").getInt64();
        const auto record = conflicts.getColumn("PasswordId").getString();
        results.push_back({-2 * id, time, record, "conflict-local", conflicts.getColumn("LocalSnapshot").getString()});
        results.push_back({-2 * id - 1, time, record, "conflict-remote", conflicts.getColumn("RemoteSnapshot").getString()});
    }
    std::sort(results.begin(), results.end(), [](const auto& a, const auto& b) {
        return a.createdAt != b.createdAt ? a.createdAt > b.createdAt : a.id > b.id;
    });
    return results;
}
void SqliteDatabase::RestoreHistory(long long historyId)
{
    if (historyId == 0 || historyId == (std::numeric_limits<long long>::min)())
        throw std::runtime_error("Invalid history entry.");
    const std::string sql = historyId > 0 ? "SELECT Snapshot FROM RecordHistory WHERE HistoryId=?" :
        ((-historyId) % 2 == 0 ? "SELECT LocalSnapshot FROM SyncConflicts WHERE ConflictId=? AND ResolvedAt>0" :
                                "SELECT RemoteSnapshot FROM SyncConflicts WHERE ConflictId=? AND ResolvedAt>0");
    SQLite::Statement query(*db, sql);
    query.bind(1, historyId > 0 ? historyId : -historyId / 2);
    if (!query.executeStep()) throw std::runtime_error("History entry no longer exists.");
    auto record = OpenRecordVersion(query.getColumn(0).getString(), m_historyKey);
    PasswordColumnInfo current;
    if (!GetPasswordInfo(current, record.PasswordId)) throw std::runtime_error("Record no longer exists.");
    UpdateControlInfo(record, false, current.ModifiedAt);
}
std::map<std::string, std::string> SqliteDatabase::GetSyncBase(const std::string& storageId)
{
    SQLite::Statement query(*db, "SELECT PasswordId,Snapshot FROM SyncBase WHERE StorageId=?");
    query.bind(1, storageId);
    std::map<std::string, std::string> results;
    while (query.executeStep()) results.emplace(query.getColumn(0).getString(), query.getColumn(1).getString());
    return results;
}
void SqliteDatabase::StoreConflict(const std::string& storageId, const PasswordColumnInfo& local,
                                  const PasswordColumnInfo& remote, const std::string& fingerprint)
{
    // A repeat automatic attempt must not create another copy of the same conflict.
    SQLite::Statement exists(*db, "SELECT LocalSnapshot FROM SyncConflicts WHERE StorageId=? AND PasswordId=? "
                                  "AND RemoteFingerprint=? AND ResolvedAt=0");
    exists.bind(1, storageId); exists.bind(2, local.PasswordId); exists.bind(3, fingerprint);
    while (exists.executeStep())
    {
        const auto prior = OpenRecordVersion(exists.getColumn(0).getString(), m_historyKey);
        if (prior.ModifiedAt == local.ModifiedAt && SameRecordContents(prior, local, m_historyKey)) return;
    }
    const auto localSnapshot = SealRecordVersion(local, m_historyKey), remoteSnapshot = SealRecordVersion(remote, m_historyKey);
    Savepoint atomic(*db, "store_conflict");
    SQLite::Statement supersede(*db, "UPDATE SyncConflicts SET ResolvedAt=?,Choice=-2 WHERE StorageId=? AND PasswordId=? AND ResolvedAt=0");
    supersede.bind(1, Now()); supersede.bind(2, storageId); supersede.bind(3, local.PasswordId); supersede.exec();
    SQLite::Statement insert(*db, "INSERT INTO SyncConflicts(StorageId,PasswordId,LocalSnapshot,RemoteSnapshot,RemoteFingerprint,CreatedAt) "
                                  "VALUES(?,?,?,?,?,?)");
    insert.bind(1, storageId); insert.bind(2, local.PasswordId); insert.bind(3, localSnapshot);
    insert.bind(4, remoteSnapshot); insert.bind(5, fingerprint); insert.bind(6, Now()); insert.exec();
    atomic.Commit();
}
std::vector<SyncConflictInfo> SqliteDatabase::ListConflicts()
{
    SQLite::Statement query(*db, "SELECT * FROM SyncConflicts WHERE ResolvedAt=0 ORDER BY ConflictId DESC");
    std::vector<SyncConflictInfo> results;
    while (query.executeStep())
        results.push_back({query.getColumn("ConflictId").getInt64(), query.getColumn("CreatedAt").getInt64(),
            query.getColumn("StorageId").getString(), query.getColumn("PasswordId").getString(),
            query.getColumn("LocalSnapshot").getString(), query.getColumn("RemoteSnapshot").getString(),
            query.getColumn("RemoteFingerprint").getString()});
    return results;
}
bool SqliteDatabase::HasResolvedConflict(const std::string& storageId, const std::string& passwordId,
                                         const std::string& fingerprint)
{
    SQLite::Statement query(*db, "SELECT 1 FROM SyncConflicts WHERE StorageId=? AND PasswordId=? AND RemoteFingerprint=? AND ResolvedAt>0 AND Choice IN (0,1,2)");
    query.bind(1, storageId); query.bind(2, passwordId); query.bind(3, fingerprint);
    return query.executeStep();
}
void SqliteDatabase::ResolveConflict(long long conflictId, ConflictChoice choice)
{
    Savepoint atomic(*db, "resolve_conflict");
    SQLite::Statement query(*db, "SELECT * FROM SyncConflicts WHERE ConflictId=? AND ResolvedAt=0");
    query.bind(1, conflictId);
    if (!query.executeStep()) throw std::runtime_error("This conflict was already resolved.");
    const auto local = OpenRecordVersion(query.getColumn("LocalSnapshot").getString(), m_historyKey);
    auto remote = OpenRecordVersion(query.getColumn("RemoteSnapshot").getString(), m_historyKey);
    PasswordColumnInfo current;
    if (!GetPasswordInfo(current, local.PasswordId) || current.ModifiedAt != local.ModifiedAt ||
        !SameRecordContents(current, local, m_historyKey))
        throw std::runtime_error("The local record changed. Synchronize again before resolving this conflict.");
    const auto newest = (std::max)(current.ModifiedAt, remote.ModifiedAt);
    if (newest == (std::numeric_limits<long long>::max)()) throw std::runtime_error("Record timestamp cannot advance.");
    if (choice == ConflictChoice::KeepBoth && (local.Isdelete || remote.Isdelete))
        throw std::runtime_error("For a deletion conflict, choose the local or remote version.");
    auto chosen = choice == ConflictChoice::Remote ? remote : current;
    chosen.ModifiedAt = (std::max)(Now(), newest + 1);
    UpdateControlInfo(chosen, true, current.ModifiedAt);
    if (choice == ConflictChoice::KeepBoth)
    {
        remote.PasswordId.clear(); remote.Name += " (remote conflict)";
        InsertPasswordInfo(remote);
    }
    SQLite::Statement mark(*db, "UPDATE SyncConflicts SET ResolvedAt=?,Choice=? WHERE ConflictId=?");
    mark.bind(1, Now()); mark.bind(2, static_cast<int>(choice)); mark.bind(3, conflictId); mark.exec();
    atomic.Commit();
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
