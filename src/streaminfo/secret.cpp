#include "secret.hpp"

#include <windows.h>
#include <dpapi.h>
#include <wincrypt.h>

#include <vector>

namespace si {

static const char ENTROPY[] = "sindruid-streaminfo-account";

std::string protect(const std::string &plain)
{
	if (plain.empty())
		return {};
	DATA_BLOB in{(DWORD)plain.size(), (BYTE *)plain.data()};
	DATA_BLOB ent{sizeof(ENTROPY) - 1, (BYTE *)ENTROPY};
	DATA_BLOB out{};
	if (!CryptProtectData(&in, L"streaminfo", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
		return {};
	DWORD len = 0;
	std::string b64;
	if (CryptBinaryToStringA(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &len)) {
		b64.resize(len);
		CryptBinaryToStringA(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, b64.data(), &len);
		b64.resize(len);
	}
	LocalFree(out.pbData);
	return b64;
}

std::string unprotect(const std::string &b64)
{
	if (b64.empty())
		return {};
	DWORD len = 0;
	if (!CryptStringToBinaryA(b64.c_str(), (DWORD)b64.size(), CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr))
		return {};
	std::vector<BYTE> raw(len);
	if (!CryptStringToBinaryA(b64.c_str(), (DWORD)b64.size(), CRYPT_STRING_BASE64, raw.data(), &len, nullptr,
				  nullptr))
		return {};
	DATA_BLOB in{len, raw.data()};
	DATA_BLOB ent{sizeof(ENTROPY) - 1, (BYTE *)ENTROPY};
	DATA_BLOB out{};
	if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
		return {};
	std::string plain((const char *)out.pbData, out.cbData);
	SecureZeroMemory(out.pbData, out.cbData);
	LocalFree(out.pbData);
	return plain;
}

} // namespace si
