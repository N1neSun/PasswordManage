#include <memory>
#pragma once

#include "SQLiteCpp/SQLiteCpp.h"
#include "Sqlite3/sqlite3.h"
#include <vector>
#include <map>

struct TableColumnInfo
{
    std::string name;
    std::string type;
    std::string attribute;
};

struct PasswordColumnInfo
{
    PasswordColumnInfo()
    {
        id = -1;
        ModifiedAt = 0;
        PasswordId = "";
        Name = "";
        Username = "";
        Password = "";
        Url = "";
        Notes = "";
        Isdelete = 0;
        GroupName = "default";
    }
    long long ModifiedAt;
    int id;
    std::string PasswordId;
    std::string Name;
    std::string Username;
    std::string Password;
    std::string Url;
    std::string Notes;
    int Isdelete;
    std::string GroupName;
};

struct RecordVersionInfo
{
    long long id = 0, createdAt = 0;
    std::string passwordId, reason, snapshot;
};
struct SyncConflictInfo
{
    long long id = 0, createdAt = 0;
    std::string storageId, passwordId, localSnapshot, remoteSnapshot, remoteFingerprint;
};
enum class ConflictChoice { Local, Remote, KeepBoth };

class SqliteDatabase
{
  protected:
    SqliteDatabase();
    explicit SqliteDatabase(const std::string& existingPath);

    bool InitDatabase();

  public:
    virtual ~SqliteDatabase();
    static std::unique_ptr<SqliteDatabase> OpenForSync();
    bool ApplySyncIfUnchanged(const std::vector<std::shared_ptr<PasswordColumnInfo>>& records,
                              const std::vector<std::shared_ptr<PasswordColumnInfo>>& baseline,
                              unsigned int syncTime, const std::string& storageId = "",
                              const std::map<std::string, std::string>& syncBase = {});
    void ConfigureHistoryKey(const std::string& key) { m_historyKey = key; }
    std::vector<RecordVersionInfo> ListHistory(const std::string& passwordId = "");
    void RestoreHistory(long long historyId);
    std::map<std::string, std::string> GetSyncBase(const std::string& storageId);
    void StoreConflict(const std::string& storageId, const PasswordColumnInfo& local,
                       const PasswordColumnInfo& remote, const std::string& remoteFingerprint);
    std::vector<SyncConflictInfo> ListConflicts();
    bool HasResolvedConflict(const std::string& storageId, const std::string& passwordId,
                              const std::string& remoteFingerprint);
    void ResolveConflict(long long conflictId, ConflictChoice choice);
    void ApplySync(const std::vector<std::shared_ptr<PasswordColumnInfo>> &records);
    SqliteDatabase(const SqliteDatabase &) = delete;
    SqliteDatabase &operator=(const SqliteDatabase &) = delete;
    bool InsertPasswordInfo(PasswordColumnInfo &info, bool fromSync = false);

    bool UpdateControlInfo(PasswordColumnInfo &info, bool fromSync = false, long long expectedModifiedAt = -1);

    bool UpdateControlInfoForXshell(PasswordColumnInfo &info);

    bool GetPasswordInfo(PasswordColumnInfo &control, const std::string &strPasswordId);

    bool GetGroupInfoList(std::vector<std::string> &vecGroupInfo);
    bool GetGroupListInfo(std::vector<std::shared_ptr<PasswordColumnInfo>> &vecPasswordInfolList,
                          const std::string &strGroupName);
    bool GetGroupListInfo(std::vector<std::shared_ptr<PasswordColumnInfo>> &vecPasswordInfolList);

    bool GetPasswordInfoList(std::vector<std::shared_ptr<PasswordColumnInfo>> &vecPasswordInfolList,
                             bool includeDeleted = false);

    bool IsExist(const std::string &strName);

    bool IsExistByUrl(const std::string &strUrl);

    bool RemovePasswordInfo(const PasswordColumnInfo &info);

    bool GetVersionInfo(std::string &strVersion);

    bool SetVersionInfo(const std::string &strVersion);

    bool InsertVersionInfo(const std::string &strVersion, int nSynctime);

    bool GetSyncTimeInfo(unsigned int &uSyncTime);

    bool SetSyncTimeInfo(const unsigned int &uSyncTime);

    bool InitSyncInfo();

    bool SyncInfoIsExist();

    static SqliteDatabase &GetDBController();

  private:
    std::unique_ptr<SQLite::Database> db;
    std::string m_historyKey;
    std::map<std::pair<std::string, long long>, std::string> m_preparedHistory;
    void PrepareHistory(const PasswordColumnInfo& record);
    void Archive(const PasswordColumnInfo& record, const std::string& reason);
};
