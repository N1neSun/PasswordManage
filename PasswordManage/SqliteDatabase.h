#include <memory>
#pragma once

#include "SQLiteCpp/SQLiteCpp.h"
#include "Sqlite3/sqlite3.h"
#include <vector>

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
                              unsigned int syncTime);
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
};
