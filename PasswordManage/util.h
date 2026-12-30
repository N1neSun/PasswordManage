#include <functional>
#pragma once
#include <windows.h>
#include <string>
#include <map>
#include <random>
#include <iostream>
#include <vector>
#include <algorithm>
#include <set>

#define KEY_MAX_LEN 256
#define KEY_FILE "DecryptKey.key"
#define SYNCONFIG_FILE "SysncConfig"
#define SIGN "N1NESUN"
#define SYNCDATAFILE "SyncData"
#define SYNCDATAFILEBAK "SyncData.bak"
#define SYNCTMPDATAFILE "SyncData.tmp"
#define SYNCVERSION "version"
#define SYNCTIME "time"
#define WEBDAVURL "WebDavUrl"
#define WEBDAVUSER "User"
#define WEBDAVPASSWORD "Password"
#define AUTOSYSNC "AutoSysnc"
#define REMOTEFILE "Password/SyncData"

#define CONNECTION "CONNECTION"
#define CONNECTION_XFP "Connection"
#define AUTHENTICATION "CONNECTION:AUTHENTICATION"
#define HOST "Host"
#define PORT "Port"
#define USERNAME "UserName"
#define PASSWORD "Password"
#define XSHELL6 "XShell6"
#define XSHELL7 "XShell7"

#define XSH "\\*.xsh"
#define XFP "\\*.xfp"

typedef std::map<int, std::uniform_int_distribution<unsigned>> RandomTypeFuc;

std::string base64_encode(char const *bytes_to_encode, int in_len);

std::string base64_decode(const std::string &encoded_string);

char *base64_decode_block(char *inData);

std::string EncryptData(const std::string &password, const std::string &data);

std::string DecryptData(const std::string &password, const std::string &strData);

void RC4_Decode(const std::string &strKey, const unsigned char *szData, size_t length,
                unsigned char *szDecryptData);

void RC4_Decode(const unsigned char *szKey, const unsigned char *szData, size_t length,
                unsigned char *szDecryptData);

void GetRandString(LPSTR szStr, DWORD len);

BOOL CreateUUID(char *szBuffer);

BOOL CopyStringToClipboard(const std::string strText);

BOOL LoadDecryptKey(const CHAR *pczPin /*= ""*/, std::string &strDecryptKey);

BOOL SaveDecryptKey(const CHAR *pczPin /*= ""*/, const std::string &strDecryptKey);
BOOL CreateNewVaultKey(const CHAR *pin);

bool ReadFileToString(const char *pFilePath, std::string &strData);

bool WriteStringToFile(const char *pFilePath, const std::string &strData);

void GetRandomNum(std::string &strNum, int nCount);

void GetRandomLowerChar(std::string &strChar, int nCount);

void GetRandomUpperChar(std::string &strChar, int nCount);

void GetRandomSymbol(std::string &strSymbol, int nCount);

std::string GetRandomPassword(const std::string &strPassword, int nCount, int nTypeCount);

std::string GetUsernameAndSid(bool bReverse);

std::string getNchar(std::string str, int n);

void readFileNameInDir(IN std::string strDir, std::vector<std::string> &vFileFullPath);

template <typename T> std::vector<T> vector_distinct(std::vector<T> result)
{
    sort(result.begin(), result.end());
    auto ite = unique(result.begin(), result.end());

    result.erase(ite, result.end());
    return result;
}

template <typename T> std::vector<T> vectorToset_distinct(std::vector<T> vec)
{
    set<T> st(vec.begin(), vec.end());
    vec.assign(st.begin(), st.end());
    return vec;
}
std::string GenerateEncryptionKey();
std::string AppDataPath(const char *filename);
void RunWithErrorDialog(const std::function<void()> &action);

std::string GeneratePassword(const std::vector<std::string> &alphabets, int count);

std::string EncryptPassword(const std::string &key, const std::string &plain);
std::string DecryptPassword(const std::string &key, const std::string &stored);
std::string DecryptAuthenticated(const std::string &key, const std::string &encrypted);
