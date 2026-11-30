#include "fingerprint.h"
#include <wincrypt.h>
#include <stdio.h>
#include <string.h>
#include "contract_types.h"
#include "contract.inc"

int rb_hash_file(const WCHAR *path, char hash[65])
{
    HANDLE file = INVALID_HANDLE_VALUE;
    HCRYPTPROV provider = 0;
    HCRYPTHASH state = 0;
    BYTE buffer[65536];
    BYTE digest[32];
    DWORD got = 0;
    DWORD digest_len = sizeof(digest);
    DWORD total = 0;
    unsigned idx;
    int ok = 0;

    hash[0] = 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) ||
        !CryptCreateHash(provider, CALG_SHA_256, 0, 0, &state)) {
        goto done;
    }
    for (;;) {
        if (!ReadFile(file, buffer, sizeof(buffer), &got, NULL)) goto done;
        if (!got) break;
        total += got;
        if (!CryptHashData(state, buffer, got, 0)) goto done;
    }
    if (!total || !CryptGetHashParam(state, HP_HASHVAL, digest, &digest_len, 0) || digest_len != 32) {
        goto done;
    }
    for (idx = 0; idx < 32; ++idx) {
        _snprintf_s(hash + idx * 2, 65 - idx * 2, _TRUNCATE, "%02x", digest[idx]);
    }
    ok = 1;
done:
    if (state) CryptDestroyHash(state);
    if (provider) CryptReleaseContext(provider, 0);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    return ok;
}

int rb_check_stock_exe(const WCHAR *path, char hash[65], char *error, unsigned cap)
{
    HANDLE file = INVALID_HANDLE_VALUE;
    BYTE header[4096];
    DWORD got = 0;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)header;
    IMAGE_NT_HEADERS32 *nt = NULL;
    int ok = 0;

    hash[0] = 0;
    if (cap) error[0] = 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    if (!ReadFile(file, header, sizeof(header), &got, NULL) ||
        got < sizeof(IMAGE_DOS_HEADER) ||
        dos->e_magic != IMAGE_DOS_SIGNATURE ||
        dos->e_lfanew < 0 ||
        (DWORD)dos->e_lfanew > got ||
        sizeof(IMAGE_NT_HEADERS32) > got - (DWORD)dos->e_lfanew) {
        CloseHandle(file);
        goto done;
    }
    nt = (IMAGE_NT_HEADERS32 *)(header + (DWORD)dos->e_lfanew);
    ok = nt->Signature == IMAGE_NT_SIGNATURE &&
         nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
         nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
         nt->OptionalHeader.ImageBase == RB_IMAGE_BASE &&
         nt->OptionalHeader.SizeOfImage == RB_IMAGE_SIZE &&
         nt->FileHeader.TimeDateStamp == RB_TIMESTAMP;
    CloseHandle(file);
    if (ok) {
        ok = rb_hash_file(path, hash) && strcmp(hash, RB_SHA256) == 0;
    }
done:
    if (!ok && cap) {
        _snprintf_s(error, cap, _TRUNCATE,
                    "PE32/x86 header or stock OpenTrack.exe SHA-256 mismatch (Win32=%lu)",
                    GetLastError());
    }
    return ok;
}

int rb_check_module_hash(HMODULE module, const char *expected_hex)
{
    WCHAR path[32768];
    char hash[65];
    DWORD length = module ? GetModuleFileNameW(module, path, 32768) : 0;
    return length > 0 && length < 32768 && rb_hash_file(path, hash) && strcmp(hash, expected_hex) == 0;
}
