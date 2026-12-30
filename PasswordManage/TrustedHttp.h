#pragma once
#include "BackgroundSync.h"
#include <string>
struct TrustedHttpResponse
{
    unsigned long status = 0;
    std::string body;
    std::wstring etag;
};
// Optional private-CA transport. Uses the Windows-supplied curl with certificate
// verification enabled; credentials go through an anonymous stdin pipe.
TrustedHttpResponse TrustedHttpsRequest(const std::string& url, const std::string& method,
    const std::wstring& headers, const std::string& body, const std::string& caFile,
    const std::shared_ptr<SyncControl>& control);
