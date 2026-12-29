#include <afxwin.h>
#include "PasswordSearch.h"
#include <stdexcept>

namespace
{
CStringW SearchText(const std::string& text)
{
    if (text.empty())
        return {};
    const int length = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (!length)
        throw std::runtime_error("Cannot read search text in the current Windows code page.");
    CStringW wide;
    MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        wide.GetBuffer(length), length);
    wide.ReleaseBuffer(length);
    wide.MakeLower();
    return wide;
}
}

std::vector<std::shared_ptr<PasswordColumnInfo>> FilterPasswordRecords(
    const std::vector<std::shared_ptr<PasswordColumnInfo>>& records, const std::string& keyword)
{
    CStringW query = SearchText(keyword);
    query.Trim();
    std::vector<std::shared_ptr<PasswordColumnInfo>> matches;
    for (const auto& record : records)
    {
        if (!record || record->Isdelete)
            continue;
        if (query.IsEmpty())
        {
            matches.push_back(record);
            continue;
        }
        for (const auto* field : {&record->Name, &record->Username, &record->Url,
                                 &record->Notes, &record->GroupName})
        {
            if (SearchText(*field).Find(query) >= 0)
            {
                matches.push_back(record);
                break;
            }
        }
    }
    return matches;
}
