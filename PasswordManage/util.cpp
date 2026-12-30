#include "util.h"
#include "resource.h"
#include "hash.h"
#include <openssl/rand.h>
#include <openssl/crypto.h>
#include <memory>
#include <stdexcept>
#include <fstream>
#include <climits>
#include <functional>

#include <openssl/aes.h>
#include <openssl/rsa.h>
#include <openssl/pem.h>
#include <openssl/err.h>
#include <atlstr.h>
#include "openssl/sha.h"
#include <openssl/rc4.h>
#include <io.h>

#pragma comment(lib, "libcrypto.lib")
#pragma comment(lib, "libssl.lib")

static const std::string base64_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                        "abcdefghijklmnopqrstuvwxyz"
                                        "0123456789+/";

static inline bool is_base64(unsigned char c)
{
    return (isalnum(c) || (c == '+') || (c == '/'));
}

std::string base64_encode(char const *bytes_to_encode, int in_len)
{
    std::string ret;
    int i = 0;
    int j = 0;
    unsigned char char_array_3[3];
    unsigned char char_array_4[4];

    while (in_len--)
    {
        char_array_3[i++] = *(bytes_to_encode++);
        if (i == 3)
        {
            char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
            char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
            char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
            char_array_4[3] = char_array_3[2] & 0x3f;

            for (i = 0; (i < 4); i++)
                ret += base64_chars[char_array_4[i]];
            i = 0;
        }
    }

    if (i)
    {
        for (j = i; j < 3; j++)
            char_array_3[j] = '\0';

        char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
        char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
        char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
        char_array_4[3] = char_array_3[2] & 0x3f;

        for (j = 0; (j < i + 1); j++)
            ret += base64_chars[char_array_4[j]];

        while ((i++ < 3))
            ret += '=';
    }

    return ret;
}

std::string base64_decode(const std::string &text)
{
    if (text.empty())
        return {};
    if (text.size() > INT_MAX || text.size() % 4)
        throw std::runtime_error("Invalid Base64 data length.");
    size_t padding = 0;
    if (text.back() == '=')
        ++padding;
    if (text.size() > 1 && text[text.size() - 2] == '=')
        ++padding;
    for (size_t i = 0; i < text.size() - padding; ++i)
        if (base64_chars.find(text[i]) == std::string::npos)
            throw std::runtime_error("Invalid Base64 data.");
    std::string out(text.size() / 4 * 3, '\0');
    int count =
        EVP_DecodeBlock(reinterpret_cast<unsigned char *>(&out[0]),
                        reinterpret_cast<const unsigned char *>(text.data()), static_cast<int>(text.size()));
    if (count < 0 || static_cast<size_t>(count) < padding)
        throw std::runtime_error("Invalid Base64 data.");
    out.resize(count - padding);
    return out;
}

char *base64_decode_block(char *inData)
{
    if (!inData)
        return nullptr;
    std::string decoded = base64_decode(std::string(inData));
    char *out = static_cast<char *>(malloc(decoded.size() + 1));
    if (!out)
        return nullptr;
    memcpy(out, decoded.data(), decoded.size());
    out[decoded.size()] = 0;
    return out;
}

namespace
{
constexpr int KdfIterations = 210000;
const std::string Magic = "PMG2";
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
void Require(bool ok)
{
    if (!ok)
        throw std::runtime_error("Encryption failed or encrypted data is damaged.");
}
struct SecretKey
{
    unsigned char bytes[32] = {};
    ~SecretKey()
    {
        OPENSSL_cleanse(bytes, sizeof(bytes));
    }
};
void DeriveKey(const std::string &password, const unsigned char *salt, SecretKey &key)
{
    Require(!password.empty() && password.size() <= INT_MAX);
    Require(PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt, 16, KdfIterations,
                              EVP_sha256(), 32, key.bytes) == 1);
}
std::string LegacyDecrypt(const std::string &password, const std::string &data)
{
    Require((password.size() == 16 || password.size() == 24 || password.size() == 32) &&
            data.size() % AES_BLOCK_SIZE == 0);
    unsigned char iv[AES_BLOCK_SIZE];
    memset(iv, '0', sizeof(iv));
    AES_KEY key;
    Require(AES_set_decrypt_key(reinterpret_cast<const unsigned char *>(password.data()),
                                static_cast<int>(password.size() * 8), &key) == 0);
    std::string result(data.size(), '\0');
    if (!data.empty())
        AES_cbc_encrypt(reinterpret_cast<const unsigned char *>(data.data()),
                        reinterpret_cast<unsigned char *>(&result[0]), data.size(), &key, iv, AES_DECRYPT);
    OPENSSL_cleanse(&key, sizeof(key));
    while (!result.empty() && result.back() == '\0')
        result.pop_back();
    return result;
}
unsigned SecureIndex(unsigned bound)
{
    Require(bound != 0);
    unsigned value = 0, threshold = (UINT_MAX - bound + 1) % bound;
    do
    {
        Require(RAND_bytes(reinterpret_cast<unsigned char *>(&value), sizeof(value)) == 1);
    } while (value < threshold);
    return value % bound;
}
void GenerateFrom(std::string &out, int count, const std::string &alphabet)
{
    if (count < 1 || count > 1024 || alphabet.empty())
        throw std::runtime_error("Password length must be between 1 and 1024.");
    out.clear();
    out.reserve(count);
    while (count--)
        out.push_back(alphabet[SecureIndex(static_cast<unsigned>(alphabet.size()))]);
}
} // namespace
std::string EncryptData(const std::string &password, const std::string &data)
{
    Require(data.size() <= INT_MAX);
    unsigned char salt[16], nonce[12], tag[16];
    Require(RAND_bytes(salt, sizeof(salt)) == 1 && RAND_bytes(nonce, sizeof(nonce)) == 1);
    SecretKey key;
    DeriveKey(password, salt, key);
    CipherContext ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    Require(ctx != nullptr);
    Require(EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.bytes, nonce) == 1);
    std::string header = Magic + std::string(reinterpret_cast<char *>(salt), sizeof(salt)) +
                         std::string(reinterpret_cast<char *>(nonce), sizeof(nonce));
    int length = 0, total = 0;
    Require(EVP_EncryptUpdate(ctx.get(), nullptr, &length,
                              reinterpret_cast<const unsigned char *>(header.data()),
                              static_cast<int>(header.size())) == 1);
    std::string encrypted(data.size() + 16, '\0');
    Require(EVP_EncryptUpdate(ctx.get(), reinterpret_cast<unsigned char *>(&encrypted[0]), &length,
                              reinterpret_cast<const unsigned char *>(data.data()),
                              static_cast<int>(data.size())) == 1);
    total = length;
    Require(EVP_EncryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char *>(&encrypted[0]) + total,
                                &length) == 1);
    total += length;
    Require(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, sizeof(tag), tag) == 1);
    encrypted.resize(total);
    return header + encrypted + std::string(reinterpret_cast<char *>(tag), sizeof(tag));
}
std::string DecryptData(const std::string &password, const std::string &data)
{
    if (data.compare(0, Magic.size(), Magic) != 0)
        return LegacyDecrypt(password, data);
    Require(data.size() >= 48 && data.size() - 48 <= INT_MAX);
    const auto *bytes = reinterpret_cast<const unsigned char *>(data.data());
    SecretKey key;
    DeriveKey(password, bytes + 4, key);
    CipherContext ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    Require(ctx != nullptr);
    Require(EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.bytes, bytes + 20) == 1);
    int length = 0, total = 0;
    Require(EVP_DecryptUpdate(ctx.get(), nullptr, &length, bytes, 32) == 1);
    std::string plain(data.size(), '\0');
    Require(EVP_DecryptUpdate(ctx.get(), reinterpret_cast<unsigned char *>(&plain[0]), &length, bytes + 32,
                              static_cast<int>(data.size() - 48)) == 1);
    total = length;
    Require(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, 16,
                                const_cast<unsigned char *>(bytes + data.size() - 16)) == 1);
    if (EVP_DecryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char *>(&plain[0]) + total, &length) != 1)
    {
        OPENSSL_cleanse(&plain[0], plain.size());
        throw std::runtime_error("Wrong password or encrypted data was modified.");
    }
    plain.resize(total + length);
    return plain;
}
std::string GenerateEncryptionKey()
{
    unsigned char bytes[32];
    Require(RAND_bytes(bytes, sizeof(bytes)) == 1);
    static const char hex[] = "0123456789abcdef";
    std::string key;
    for (auto b : bytes)
    {
        key += hex[b >> 4];
        key += hex[b & 15];
    }
    OPENSSL_cleanse(bytes, sizeof(bytes));
    return key;
}
std::string AppDataPath(const char *filename)
{
    char path[MAX_PATH] = {};
    DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH)
        throw std::runtime_error("Application path is too long.");
    std::string dir(path, length);
    return dir.substr(0, dir.find_last_of("\\/") + 1) + filename;
}
void RunWithErrorDialog(const std::function<void()> &action)
{
    try
    {
        action();
    }
    catch (const std::exception &error)
    {
        ::MessageBoxA(nullptr, error.what(), "PasswordManage", MB_OK | MB_ICONERROR);
    }
}

void RC4_Decode(const std::string &strKey, const unsigned char *szData, size_t length,
                unsigned char *szDecryptData)
{
    RC4_KEY key;
    RC4_set_key(&key, strKey.length(), (unsigned char *)strKey.c_str());
    RC4(&key, length, szData, szDecryptData);
}

void RC4_Decode(const unsigned char *szKey, const unsigned char *szData, size_t length,
                unsigned char *szDecryptData)
{
    RC4_KEY key;
    RC4_set_key(&key, 32, szKey);
    RC4(&key, length, szData, szDecryptData);
}

void GetRandString(LPSTR buffer, DWORD capacity)
{
    if (!buffer || capacity == 0)
        return;
    std::string out;
    if (capacity > 1)
        GenerateFrom(out, static_cast<int>(capacity - 1),
                     "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz");
    memcpy(buffer, out.c_str(), out.size() + 1);
}

BOOL CreateUUID(char *szBuffer)
{
    char szTempBuffer[KEY_MAX_LEN] = {0};
    GUID guid;
    if (CoCreateGuid(&guid))
    {
        return FALSE;
    }
    sprintf(szTempBuffer, "%08x%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x", guid.Data1, guid.Data2, guid.Data3,
            guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5],
            guid.Data4[6], guid.Data4[7]);
    memcpy(szBuffer, szTempBuffer, KEY_MAX_LEN * sizeof(char));
    return TRUE;
}

BOOL CopyStringToClipboard(const std::string strText)
{
    if (!OpenClipboard(nullptr))
        return FALSE;
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, strText.size() + 1);
    if (!data)
    {
        CloseClipboard();
        return FALSE;
    }
    void *memory = GlobalLock(data);
    if (!memory)
    {
        GlobalFree(data);
        CloseClipboard();
        return FALSE;
    }
    memcpy(memory, strText.c_str(), strText.size() + 1);
    GlobalUnlock(data);
    BOOL ok = EmptyClipboard() && SetClipboardData(CF_TEXT, data) != nullptr;
    if (!ok)
        GlobalFree(data);
    CloseClipboard();
    return ok;
}

BOOL LoadDecryptKey(const CHAR *pin, std::string &key)
{
    key.clear();
    std::string data;
    if (!ReadFileToString(AppDataPath(KEY_FILE).c_str(), data))
        return FALSE;
    try
    {
        const bool legacy = data.compare(0, 4, "PMG2") != 0;
        std::string password = pin;
        if (legacy)
            md5_buffer_string(reinterpret_cast<const unsigned char *>(pin), static_cast<int>(strlen(pin)),
                              password);
        std::string decrypted = DecryptData(password, data);
        if (decrypted.compare(0, strlen(SIGN), SIGN) != 0 || decrypted.size() <= strlen(SIGN))
            return FALSE;
        if (legacy)
        {
            const std::string backup = AppDataPath("DecryptKey.key.legacy.bak");
            if (!CopyFileA(AppDataPath(KEY_FILE).c_str(), backup.c_str(), TRUE) &&
                GetLastError() != ERROR_FILE_EXISTS)
                throw std::runtime_error("Cannot back up the legacy key file.");
            if (!SaveDecryptKey(pin, decrypted))
                throw std::runtime_error("Cannot migrate the key file.");
        }
        key = decrypted;
        return TRUE;
    }
    catch (const std::exception &)
    {
        return FALSE;
    }
}

BOOL SaveDecryptKey(const CHAR *pin, const std::string &key)
{
    return WriteStringToFile(AppDataPath(KEY_FILE).c_str(), EncryptData(pin, key));
}

BOOL CreateNewVaultKey(const CHAR *pin)
{
    if (!pin || !*pin) throw std::runtime_error("Enter a master password.");
    for (const auto* name : {KEY_FILE, "PasswordDB.db", "PasswordDB.db-wal", "PasswordDB.db-journal"})
    {
        if (GetFileAttributesA(AppDataPath(name).c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            char message[1024] = {};
            if (!LoadStringA(GetModuleHandle(nullptr), IDS_NEW_VAULT_FILES_EXIST, message, sizeof(message)))
                strcpy_s(message, "Existing vault files were found. Restore the matching key, or create a new vault in a separate empty folder.");
            throw std::runtime_error(message);
        }
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            throw std::runtime_error("Cannot check existing vault files. Check access to the program folder.");
    }
    return SaveDecryptKey(pin, std::string(SIGN) + GenerateEncryptionKey());
}

bool ReadFileToString(const char *path, std::string &data)
{
    data.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        return false;
    auto size = file.tellg();
    if (size < 0 || size > 64 * 1024 * 1024)
        return false;
    data.resize(static_cast<size_t>(size));
    file.seekg(0);
    if (size && !file.read(&data[0], size))
    {
        data.clear();
        return false;
    }
    return true;
}

bool WriteStringToFile(const char *path, const std::string &data)
{
    std::string temporary = std::string(path) + ".writing";
    HANDLE file = CreateFileA(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    bool ok = data.size() <= MAXDWORD &&
              WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
              written == data.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok)
        ok =
            MoveFileExA(temporary.c_str(), path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!ok)
        DeleteFileA(temporary.c_str());
    return ok;
}

void GetRandomNum(std::string &out, int count)
{
    GenerateFrom(out, count, "0123456789");
}

void GetRandomLowerChar(std::string &out, int count)
{
    GenerateFrom(out, count, "abcdefghijklmnopqrstuvwxyz");
}

void GetRandomUpperChar(std::string &out, int count)
{
    GenerateFrom(out, count, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
}

void GetRandomSymbol(std::string &out, int count)
{
    GenerateFrom(out, count, "`~!@#$%^&*()_-+={}|[]:;,.<>?");
}

std::string GetRandomPassword(const std::string &pool, int count, int types)
{
    if (count < 1 || count > 1024 || types < 1 || pool.empty())
        throw std::runtime_error("Invalid password generator settings.");
    std::string result;
    GenerateFrom(result, count, pool);
    return result;
}

std::string GetUsernameAndSid(bool bReverse)
{
    char userName[MAX_PATH] = "";
    char sid[MAX_PATH] = "";
    DWORD nameSize = sizeof(userName);
    if (!GetUserName(userName, &nameSize))
        throw std::runtime_error("Cannot read Windows username.");

    char userSID[MAX_PATH] = "";
    char userDomain[MAX_PATH] = "";
    DWORD sidSize = sizeof(userSID);
    DWORD domainSize = sizeof(userDomain);

    SID_NAME_USE snu;
    if (!LookupAccountName(NULL, (LPSTR)userName, (PSID)userSID, &sidSize, (LPSTR)userDomain, &domainSize,
                           &snu) ||
        !IsValidSid(userSID))
        throw std::runtime_error("Cannot resolve Windows user SID.");

    PSID_IDENTIFIER_AUTHORITY psia = GetSidIdentifierAuthority(userSID);
    sidSize = sprintf(sid, "S-%lu-", SID_REVISION);
    sidSize += sprintf(sid + strlen(sid), "%-lu", psia->Value[5]);

    int i = 0;
    int subAuthorities = *GetSidSubAuthorityCount(userSID);

    for (i = 0; i < subAuthorities; i++)
    {
        sidSize += sprintf(sid + sidSize, "-%lu", *GetSidSubAuthority(userSID, i));
    }
    char szBuff[1024];
    if (bReverse)
    {
        _strrev(userName);
    }
    sprintf(szBuff, "%.*s%.*s", static_cast<int>(sizeof(userName)), userName, static_cast<int>(sizeof(sid)),
            sid);
    if (bReverse)
    {
        _strrev(szBuff);
    }
    return szBuff;
}

std::string getNchar(std::string str, int n)
{
    std::string nChars;

    if (n > str.size())
    {
        n = str.size();
    }

    for (size_t i = 0; i < n; i++)
    {
        nChars.push_back(str[i]);
    }

    return nChars;
}

void readFileNameInDir(IN std::string strDir, std::vector<std::string> &vFileFullPath)
{
    std::string strxshDir = strDir + "\\*.xsh";
    HANDLE file;
    WIN32_FIND_DATA fileData;
    file = FindFirstFile(strxshDir.c_str(), &fileData);
    if (file != INVALID_HANDLE_VALUE)
    {
        vFileFullPath.push_back(fileData.cFileName);
        while (FindNextFile(file, &fileData))
        {
            vFileFullPath.push_back(fileData.cFileName);
        }
    }
}
std::string GeneratePassword(const std::vector<std::string> &alphabets, int count)
{
    if (alphabets.empty() || count < static_cast<int>(alphabets.size()) || count > 1024)
        throw std::runtime_error("Select character types and a length from the type count to 1024.");
    std::string pool, result;
    for (const auto &alphabet : alphabets)
    {
        if (alphabet.empty())
            throw std::runtime_error("Empty password alphabet.");
        pool += alphabet;
        result += alphabet[SecureIndex(static_cast<unsigned>(alphabet.size()))];
    }
    while (result.size() < static_cast<size_t>(count))
        result += pool[SecureIndex(static_cast<unsigned>(pool.size()))];
    for (size_t i = result.size(); i > 1; --i)
        std::swap(result[i - 1], result[SecureIndex(static_cast<unsigned>(i))]);
    return result;
}

std::string DecryptAuthenticated(const std::string &key, const std::string &encrypted)
{
    if (encrypted.compare(0, 4, "PMG2") != 0)
        throw std::runtime_error("Authenticated ciphertext header is damaged.");
    return DecryptData(key, encrypted);
}
std::string EncryptPassword(const std::string &key, const std::string &plain)
{
    auto encrypted = EncryptData(key, plain);
    return "v2:" + base64_encode(encrypted.data(), static_cast<int>(encrypted.size()));
}
std::string DecryptPassword(const std::string &key, const std::string &stored)
{
    if (stored.compare(0, 3, "v2:") == 0)
        return DecryptAuthenticated(key, base64_decode(stored.substr(3)));
    // The legacy format has no authentication tag. Keep compatibility only
    // for entries explicitly stored without the new version marker.
    return DecryptData(key, base64_decode(stored));
}
