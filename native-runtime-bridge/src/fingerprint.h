#ifndef RB_FINGERPRINT_H
#define RB_FINGERPRINT_H

#include <windows.h>

int rb_hash_file(const WCHAR *path, char hash[65]);
int rb_check_stock_exe(const WCHAR *path, char hash[65], char *error, unsigned cap);
int rb_check_module_hash(HMODULE module, const char *expected_hex);

#endif
