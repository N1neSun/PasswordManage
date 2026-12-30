#pragma once

#include "SqliteDatabase.h"

std::vector<std::shared_ptr<PasswordColumnInfo>> FilterPasswordRecords(
    const std::vector<std::shared_ptr<PasswordColumnInfo>>& records, const std::string& keyword);
