/* --check is a bytes-only offline PE/SHA-256 verifier.
   Only --launch can start a fresh suspended child of stock OpenTrack.exe.
   There is deliberately no PID, attach, OpenProcess, or CreateRemoteThread mode. */
#include <windows.h>
#include <tlhelp32.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "fingerprint.h"

#define RB_LAUNCH_OTT_MAX_GROUPS 256u
#define RB_LAUNCH_OTT_MAX_NAME 63u

static int existing_stock_process(void)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry;
    int found = 0;
    if (snapshot == INVALID_HANDLE_VALUE) return 1;
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot, &entry)) {
        CloseHandle(snapshot);
        return 1;
    }
    do {
        if (_wcsicmp(entry.szExeFile, L"OpenTrack.exe") == 0) {
            found = 1;
            break;
        }
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return found;
}

static int make_nonce(WCHAR token[33])
{
    HCRYPTPROV provider = 0;
    BYTE raw[16];
    unsigned idx;
    if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return 0;
    if (!CryptGenRandom(provider, 16, raw)) {
        CryptReleaseContext(provider, 0);
        return 0;
    }
    CryptReleaseContext(provider, 0);
    for (idx = 0; idx < 16; ++idx) {
        swprintf_s(token + idx * 2, 33 - idx * 2, L"%02x", raw[idx]);
    }
    return 1;
}

static int write_info_json(const WCHAR *info_path, const char *payload)
{
    HANDLE file = CreateFileW(info_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    DWORD len = (DWORD)strlen(payload);
    int ok = 0;
    if (file == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(file, payload, len, &written, NULL) && written == len;
    CloseHandle(file);
    return ok;
}

static int valid_observation_file(const WCHAR *path, const WCHAR *suffix)
{
    const WCHAR *part;
    const WCHAR *p;
    DWORD attrs;
    size_t length = wcslen(path);
    if (length < 8 || length > 1000 ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path[1] != L':' || path[2] != L'/' || wcscmp(path + length - 4, suffix) != 0) return 0;
    part = path + 3;
    for (p = part; ; ++p) {
        if (*p == L'/' || !*p) {
            if (p == part || p[-1] == L'.' || p[-1] == L' ' || part[0] == L' ') return 0;
            if (!*p) break;
            part = p + 1;
        } else if (*p < 32 || *p > 126 || wcschr(L"\\\"<>|?*:#%$=", *p)) {
            return 0;
        }
    }
    attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

static int valid_ott_source(const WCHAR *runfile, const WCHAR *source)
{
    WCHAR path[1001], *slash;
    size_t root = (size_t)(wcsrchr(runfile, L'/') - runfile);
    DWORD attrs;
    if (!valid_observation_file(source, L".txt") || wcsncmp(source, runfile, root) || source[root] != L'/' ||
        wcscpy_s(path, _countof(path), source)) return 0;
    for (slash = wcschr(path + 3, L'/'); slash; slash = wcschr(slash + 1, L'/')) {
        *slash = 0;
        attrs = GetFileAttributesW(path);
        *slash = L'/';
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    }
    return 1;
}

static int valid_ott_group(const WCHAR *name)
{
    const WCHAR *p;
    size_t length = wcslen(name);
    if (!length || length > RB_LAUNCH_OTT_MAX_NAME) return 0;
    for (p = name; *p; ++p) {
        if (!((*p >= L'A' && *p <= L'Z') || (*p >= L'a' && *p <= L'z') ||
              (*p >= L'0' && *p <= L'9') || *p == L'.' || *p == L'_' || *p == L'-')) return 0;
    }
    return 1;
}

static int append_ott_input(WCHAR *command, size_t capacity, const WCHAR *source,
                            const WCHAR *const *groups, unsigned count)
{
    WCHAR stock_path[1001], *p;
    size_t used = wcslen(command);
    unsigned i;
    int written;
    if (wcscpy_s(stock_path, _countof(stock_path), source)) return 0;
    /* Original defaults readback compares this spelling to the native Windows binding. */
    for (p = stock_path; *p; ++p) if (*p == L'/') *p = L'\\';
    written = _snwprintf_s(command + used, capacity - used, _TRUNCATE,
                          L" -OT_RailMLLastUsedFileName \"%s\" -OT_RailMLLastTypeArray \"(", stock_path);
    if (written < 0) return 0;
    used += (size_t)written;
    /* Literal quoted property-list strings pass through Windows argv as one value. */
    for (i = 0; i < count; ++i) {
        written = _snwprintf_s(command + used, capacity - used, _TRUNCATE,
                              L"%s\\\"1_$#$_opentimetable_$#$_actual_$#$_%s\\\"", i ? L"," : L"", groups[i]);
        if (written < 0) return 0;
        used += (size_t)written;
    }
    return wcscat_s(command, capacity, L")\"") == 0;
}

static int save_environment(const WCHAR *name, WCHAR *buffer, DWORD capacity, int *present)
{
    DWORD len, error;
    buffer[0] = 0;
    SetLastError(ERROR_SUCCESS);
    len = GetEnvironmentVariableW(name, buffer, capacity);
    error = GetLastError();
    *present = len != 0 || error == ERROR_SUCCESS;
    return len < capacity && (len != 0 || error == ERROR_SUCCESS || error == ERROR_ENVVAR_NOT_FOUND);
}

static unsigned otd_port(const WCHAR *text)
{
    unsigned port = 0;
    if (!*text || wcslen(text) > 5) return 0;
    for (; *text; ++text) {
        if (*text < L'0' || *text > L'9') return 0;
        port = port * 10u + (unsigned)(*text - L'0');
    }
    return port <= 65535u ? port : 0;
}

static int valid_ott_clock(const WCHAR *text)
{
    static const int limit[] = {23, 59, 59};
    unsigned i;
    if (wcslen(text) != 8u || text[2] != L':' || text[5] != L':') return 0;
    for (i = 0; i < _countof(limit); ++i) {
        WCHAR first = text[i * 3u], second = text[i * 3u + 1u];
        if (first < L'0' || first > L'9' || second < L'0' || second > L'9' ||
            (first - L'0') * 10 + (second - L'0') > limit[i]) return 0;
    }
    return 1;
}

static int launch_fresh(const WCHAR *app_path, const WCHAR *info_path, int wait_eof,
                        const WCHAR *observe_runfile, int observe_gui, int observe_ott,
                        const WCHAR *ott_delay_start, const WCHAR *ott_delay_stop,
                        const WCHAR *ott_source, const WCHAR *const *ott_groups, unsigned ott_group_count,
                        int edit_otd, int edit_rtse, int edit_aeplan, int inspect_puls,
                        unsigned server_port, unsigned callback_port)
{
    STARTUPINFOW startup;
    PROCESS_INFORMATION child;
    WCHAR dll_path[32768];
    WCHAR work_dir[32768];
    WCHAR command_line[32768];
    WCHAR otd_options[1024] = L"";
    WCHAR ott_options[256] = L"";
    WCHAR token[33];
    WCHAR event_name[180];
    WCHAR old_session[128];
    WCHAR old_path[32768];
    WCHAR old_observe[32768];
    WCHAR old_otd[32];
    WCHAR old_gui[32];
    WCHAR old_puls[32];
    WCHAR new_path[32768];
    WCHAR *slash;
    char token_ascii[33];
    char banner[512];
    HMODULE module = NULL;
    HHOOK hook = NULL;
    HOOKPROC hook_entry = NULL;
    HANDLE ready_ev = NULL;
    HANDLE failed_ev = NULL;
    HANDLE err_map = NULL;
    char *err_view = NULL;
    HANDLE waits[3];
    DWORD wait_res;
    DWORD start_tick;
    DWORD last_hook_err = 0;
    DWORD dll_len;
    DWORD create_err = 0;
    int had_session, had_path, had_observe, had_otd, had_gui, had_puls;
    int changed_session = 0, changed_path = 0, changed_observe = 0, changed_otd = 0, changed_gui = 0, changed_puls = 0;
    int owned = 0;
    int success = 0;
    int observe_otd = server_port != 0;

    memset(&startup, 0, sizeof(startup));
    memset(&child, 0, sizeof(child));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNORMAL;

    if (existing_stock_process()) {
        fputs("Launch refused: close existing OpenTrack.exe processes first.\n", stderr);
        return 4;
    }
    dll_len = GetModuleFileNameW(NULL, dll_path, 32768);
    if (!make_nonce(token)) {
        fprintf(stderr, "make_nonce failed (gle=%lu).\n", GetLastError());
        goto done;
    }
    if (!dll_len || dll_len >= 32768) {
        fprintf(stderr, "GetModuleFileNameW failed (len=%lu, gle=%lu).\n", dll_len, GetLastError());
        goto done;
    }
    slash = wcsrchr(dll_path, L'\\');
    if (!slash) {
        fputs("Invalid launcher path.\n", stderr);
        goto done;
    }
    wcscpy_s(slash + 1, 32768 - (size_t)(slash + 1 - dll_path), L"ot-runtime-bridge.dll");

    module = LoadLibraryExW(dll_path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) {
        fputs("Failed to load sibling ot-runtime-bridge.dll.\n", stderr);
        goto done;
    }
    hook_entry = (HOOKPROC)GetProcAddress(module, "BridgeMessageHook");
    if (!hook_entry) {
        fputs("BridgeMessageHook export missing.\n", stderr);
        goto done;
    }

    wcscpy_s(work_dir, 32768, app_path);
    slash = wcsrchr(work_dir, L'\\');
    if (!slash) {
        fputs("Invalid app_path (missing directory separator).\n", stderr);
        goto done;
    }
    *slash = 0;
    if (observe_otd && _snwprintf_s(
            otd_options, 1024, _TRUNCATE,
            L" -OT_PSMServerPort %u -OT_OTDPort %u -OT_OTDHostName 127.0.0.1"
            L" -OT_PSMKeepConnection NO -OT_OTDUseOTD YES -OT_OTDUseConsole YES -OT_OTDUsePing NO"
            L" -OT_OTDUseSimulationMessages YES -OT_OTDUseTrainMessages YES -OT_OTDUseTimetableMessages YES"
            L" -OT_OTDUseRouteMessages YES -OT_OTDUseInfraPartMessages YES"
            L" -OT_OTDSoapCommunicationMode 1 -OT_OTDRouteReservationMode 1",
            server_port, callback_port) < 0) {
        fputs("Failed to format fixed stock OTD options.\n", stderr);
        goto done;
    }
    if (ott_delay_start && _snwprintf_s(ott_options, _countof(ott_options), _TRUNCATE,
        L" -OT_RailMLImportInitialDelayOnly 1 -OT_RailMLTimeSlotFromDayOffset 0"
        L" -OT_RailMLTimeSlotFromTime %s -OT_RailMLTimeSlotToDayOffset 0 -OT_RailMLTimeSlotToTime %s",
        ott_delay_start, ott_delay_stop) < 0) goto done;

    /* The stock -psmdebug flag suppresses the automatic SOAP server timer
       after the stock OTD entitlement check.  Preserve the ordinary GUI. */
    if (wcschr(app_path, L'"') ||
        ((edit_otd || edit_rtse)
            ? _snwprintf_s(command_line, 32768, _TRUNCATE,
                           L"\"%s\" %s -psmdebug -OTOpenDoc NO -OTAutoSave NO"
                           L" -OT_OTDUseOTD NO -OT_OTDUsePing NO -OT_OTDHostName 127.0.0.1",
                           app_path, edit_rtse ? L"-rtse" : L"-otd")
            : edit_aeplan
            ? _snwprintf_s(command_line, 32768, _TRUNCATE,
                           L"\"%s\" -aeplan -OTOpenDoc NO -OTAutoSave NO", app_path)
            : inspect_puls
            ? _snwprintf_s(command_line, 32768, _TRUNCATE,
                           L"\"%s\" -puls -psmdebug -OTOpenDoc NO -OTAutoSave NO"
                           L" -OT_PulsUsePuls NO -OT_PSMKeepConnection NO -OT_PulsHostName 127.0.0.1", app_path)
            : observe_gui
            ? _snwprintf_s(command_line, 32768, _TRUNCATE,
                           L"\"%s\"%s -OTOpenDoc NO -OTAutoSave NO%s", app_path,
                           observe_ott ? L" -ott" : L"", ott_options)
            : observe_runfile
                ? _snwprintf_s(command_line, 32768, _TRUNCATE,
                               L"\"%s\"%s -scriptinit \"-runfile=%s\"%s",
                               app_path, observe_otd ? L" -otd" : L"", observe_runfile, otd_options)
                : _snwprintf_s(command_line, 32768, _TRUNCATE, L"\"%s\"", app_path)) < 0) {
        fputs("Failed to format OpenTrack.exe command line.\n", stderr);
        goto done;
    }
    if (ott_source && !append_ott_input(command_line, _countof(command_line), ott_source, ott_groups, ott_group_count)) {
        fputs("The OTT selection exceeds the original child command-line limit.\n", stderr);
        goto done;
    }

    if (!save_environment(L"OTRB_SESSION", old_session, 128, &had_session) ||
        !save_environment(L"PATH", old_path, 32768, &had_path) ||
        !save_environment(L"OTRB_OBSERVE", old_observe, 32768, &had_observe) ||
        !save_environment(L"OTRB_OTD", old_otd, 32, &had_otd) ||
        !save_environment(L"OTRB_GUI_RUNFILE", old_gui, 32, &had_gui) ||
        !save_environment(L"OTRB_PULS_INSPECT", old_puls, 32, &had_puls) ||
        _snwprintf_s(new_path, 32768, _TRUNCATE, L"C:\\NEXT\\NEXTLIBRARY\\EXECUTABLES;%s", old_path) < 0) {
        fputs("Failed to prepare owned child environment.\n", stderr);
        goto done;
    }
    changed_session = SetEnvironmentVariableW(L"OTRB_SESSION", token) != 0;
    if (changed_session) changed_path = SetEnvironmentVariableW(L"PATH", new_path) != 0;
    if (changed_path && (observe_runfile || had_observe)) {
        changed_observe = SetEnvironmentVariableW(L"OTRB_OBSERVE", observe_runfile) != 0;
    }
    if (changed_path && (changed_observe || (!observe_runfile && !had_observe)) && (observe_otd || had_otd)) {
        changed_otd = SetEnvironmentVariableW(L"OTRB_OTD", observe_otd ? L"1" : NULL) != 0;
    }
    if (changed_path && (changed_observe || (!observe_runfile && !had_observe)) &&
        (changed_otd || (!observe_otd && !had_otd)) && (observe_gui || had_gui)) {
        changed_gui = SetEnvironmentVariableW(L"OTRB_GUI_RUNFILE", observe_ott ? L"2" : observe_gui ? L"1" : NULL) != 0;
    }
    if (changed_path && (inspect_puls || had_puls)) {
        changed_puls = SetEnvironmentVariableW(L"OTRB_PULS_INSPECT", inspect_puls ? L"1" : NULL) != 0;
    }
    if (changed_path && (changed_observe || (!observe_runfile && !had_observe)) &&
        (changed_otd || (!observe_otd && !had_otd)) &&
        (changed_gui || (!observe_gui && !had_gui)) && (changed_puls || (!inspect_puls && !had_puls))) {
        owned = CreateProcessW(app_path, command_line, NULL, NULL, FALSE,
                               CREATE_SUSPENDED, NULL, work_dir, &startup, &child) != 0;
        create_err = owned ? ERROR_SUCCESS : GetLastError();
    } else {
        create_err = GetLastError();
    }
    if (changed_puls && !SetEnvironmentVariableW(L"OTRB_PULS_INSPECT", had_puls ? old_puls : NULL)) {
        fputs("Failed to restore launcher PULS inspection environment.\n", stderr);
        create_err = GetLastError();
    }
    if (changed_gui && !SetEnvironmentVariableW(L"OTRB_GUI_RUNFILE", had_gui ? old_gui : NULL)) {
        fputs("Failed to restore launcher GUI observation environment.\n", stderr);
        create_err = GetLastError();
    }
    if (changed_otd && !SetEnvironmentVariableW(L"OTRB_OTD", had_otd ? old_otd : NULL)) {
        fputs("Failed to restore launcher OTD environment.\n", stderr);
        create_err = GetLastError();
    }
    if (changed_observe && !SetEnvironmentVariableW(L"OTRB_OBSERVE", had_observe ? old_observe : NULL)) {
        fputs("Failed to restore launcher observation environment.\n", stderr);
        create_err = GetLastError();
    }
    if (changed_path && !SetEnvironmentVariableW(L"PATH", had_path ? old_path : NULL)) {
        fputs("Failed to restore launcher PATH.\n", stderr);
        create_err = GetLastError();
    }
    if (changed_session && !SetEnvironmentVariableW(L"OTRB_SESSION", had_session ? old_session : NULL)) {
        fputs("Failed to restore launcher session environment.\n", stderr);
        create_err = GetLastError();
    }
    if (!owned) {
        fprintf(stderr, "Failed to start owned OpenTrack.exe (gle=%lu).\n", create_err);
        goto done;
    }
    if (create_err != ERROR_SUCCESS) goto done;

    _snwprintf_s(event_name, 180, _TRUNCATE, L"Local\\OpenTrack.RuntimeBridge.Ready.%lu.%s",
                 child.dwProcessId, token);
    ready_ev = CreateEventW(NULL, TRUE, FALSE, event_name);
    if (!ready_ev || GetLastError() == ERROR_ALREADY_EXISTS) {
        fprintf(stderr, "CreateEventW(Ready) failed (gle=%lu).\n", GetLastError());
        goto done;
    }

    _snwprintf_s(event_name, 180, _TRUNCATE, L"Local\\OpenTrack.RuntimeBridge.Failed.%lu.%s",
                 child.dwProcessId, token);
    failed_ev = CreateEventW(NULL, TRUE, FALSE, event_name);
    if (!failed_ev || GetLastError() == ERROR_ALREADY_EXISTS) {
        fprintf(stderr, "CreateEventW(Failed) failed (gle=%lu).\n", GetLastError());
        goto done;
    }

    _snwprintf_s(event_name, 180, _TRUNCATE, L"Local\\OpenTrack.RuntimeBridge.Error.%lu.%s",
                 child.dwProcessId, token);
    err_map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 512, event_name);
    if (err_map) {
        err_view = (char *)MapViewOfFile(err_map, FILE_MAP_ALL_ACCESS, 0, 0, 512);
        if (err_view) memset(err_view, 0, 512);
    }

    if (ResumeThread(child.hThread) == (DWORD)-1) {
        fprintf(stderr, "ResumeThread failed (gle=%lu).\n", GetLastError());
        goto done;
    }

    start_tick = GetTickCount();
    while (!hook) {
        if (WaitForSingleObject(child.hProcess, 0) == WAIT_OBJECT_0) {
            DWORD child_code = 0;
            GetExitCodeProcess(child.hProcess, &child_code);
            fprintf(stderr, "Child OpenTrack.exe exited before GUI queue init (exit_code=0x%08lx).\n", child_code);
            goto done;
        }
        hook = SetWindowsHookExW(WH_GETMESSAGE, hook_entry, module, child.dwThreadId);
        if (hook) break;
        last_hook_err = GetLastError();
        if (GetTickCount() - start_tick >= 15000) {
            fprintf(stderr, "SetWindowsHookExW(WH_GETMESSAGE, tid=%lu) failed after 15s (gle=%lu).\n",
                    child.dwThreadId, last_hook_err);
            goto done;
        }
        WaitForInputIdle(child.hProcess, 50);
        Sleep(20);
    }

    waits[0] = ready_ev;
    waits[1] = failed_ev;
    waits[2] = child.hProcess;
    wait_res = WAIT_TIMEOUT;
    for (;;) {
        PostThreadMessageW(child.dwThreadId, WM_NULL, 0, 0);
        wait_res = WaitForMultipleObjects(3, waits, FALSE, 100);
        if (wait_res != WAIT_TIMEOUT) break;
        if (GetTickCount() - start_tick >= 30000) break;
    }
    if (wait_res != WAIT_OBJECT_0) {
        if (wait_res == WAIT_OBJECT_0 + 1) {
            fprintf(stderr, "Runtime bridge signaled Failed: %s\n",
                    (err_view && err_view[0]) ? err_view : "(no detail)");
        } else if (wait_res == WAIT_OBJECT_0 + 2) {
            DWORD child_code = 0;
            GetExitCodeProcess(child.hProcess, &child_code);
            fprintf(stderr, "Child OpenTrack.exe exited before Ready (exit_code=0x%08lx).\n", child_code);
        } else {
            fprintf(stderr, "Runtime bridge failed to reach Ready (wait_res=0x%08lx, gle=%lu).\n",
                    wait_res, GetLastError());
        }
        goto done;
    }

    WideCharToMultiByte(CP_ACP, 0, token, -1, token_ascii, sizeof(token_ascii), NULL, NULL);
    _snprintf_s(banner, sizeof(banner), _TRUNCATE,
                "{\"status\":\"ready\",\"pid\":%lu,\"pipe\":\"\\\\\\\\.\\\\pipe\\\\OpenTrack.RuntimeBridge.%lu.%s\",\"nonce\":\"%s\",\"gui_acceptance\":false%s%s%s%s%s}\n",
                child.dwProcessId, child.dwProcessId, token_ascii, token_ascii,
                observe_runfile ? ",\"observation_only\":true" : "",
                observe_otd ? ",\"otd_loopback_only\":true" : "",
                observe_gui ? ",\"gui_runfile\":true" : "",
                observe_ott ? ",\"gui_ott\":true" : "",
                edit_otd ? ",\"otd_editing\":true" : edit_rtse ? ",\"rtse_editing\":true" :
                edit_aeplan ? ",\"aeplan_editing\":true" : inspect_puls ? ",\"puls_inspection\":true" : "");
    if (info_path && !write_info_json(info_path, banner)) {
        fputs("Failed to write --info-file.\n", stderr);
        goto done;
    }
    fputs(banner, stdout);
    fflush(stdout);
    success = 1;

    if (wait_eof) {
        char sink[64];
        while (fgets(sink, sizeof(sink), stdin) != NULL) {
            if (WaitForSingleObject(child.hProcess, 0) == WAIT_OBJECT_0) break;
        }
        if (WaitForSingleObject(child.hProcess, 0) != WAIT_OBJECT_0) {
            TerminateProcess(child.hProcess, 0);
            WaitForSingleObject(child.hProcess, 5000);
        }
        if (observe_gui && WaitForSingleObject(child.hProcess, 0) == WAIT_OBJECT_0) {
            DWORD child_code;
            if (GetExitCodeProcess(child.hProcess, &child_code)) {
                printf("{\"status\":\"child_exited\",\"exit_code\":%lu}\n", child_code);
                fflush(stdout);
            }
        }
    }

done:
    if (!success && owned) {
        TerminateProcess(child.hProcess, 91);
        WaitForSingleObject(child.hProcess, 5000);
    }
    if (hook) UnhookWindowsHookEx(hook);
    if (err_view) UnmapViewOfFile(err_view);
    if (err_map) CloseHandle(err_map);
    if (ready_ev) CloseHandle(ready_ev);
    if (failed_ev) CloseHandle(failed_ev);
    if (child.hThread) CloseHandle(child.hThread);
    if (child.hProcess) CloseHandle(child.hProcess);
    if (module) FreeLibrary(module);
    return success ? 0 : 5;
}

static void usage(void)
{
    puts("OpenTrack 1.7 Allowlisted Runtime Bridge Launcher (x86)");
    puts("Usage:");
    puts("  ot-runtime-bridge.exe --check <absolute-path-to-OpenTrack.exe>");
    puts("  ot-runtime-bridge.exe --launch <absolute-path-to-OpenTrack.exe> [--info-file <json>] [--wait-eof] [--observe-runfile <isolated.run> | --observe-gui-runfile <isolated.run>] [--observe-otd <server-port> <callback-port>] [--edit-otd | --edit-rtse | --edit-aeplan]");
    puts("  ot-runtime-bridge.exe --launch <absolute-path-to-OpenTrack.exe> --wait-eof --observe-gui-ott-runfile <isolated.run> [--ott-initial-delay-window <HH:MM:SS> <HH:MM:SS>]");
    puts("    [--ott-delay-source <owned.txt> --ott-enabled-group <group> ...]");
    puts("  ot-runtime-bridge.exe --launch <absolute-path-to-OpenTrack.exe> --inspect-puls [--info-file <json>] [--wait-eof]");
    puts("");
    puts("Policy: fresh child only; no PID attach, no OpenProcess, no CreateRemoteThread.");
}

int wmain(int argc, WCHAR **argv)
{
    char hash[65];
    char error[256];

    if (argc == 1) {
        usage();
        return 0;
    }
    if (argc == 3 && wcscmp(argv[1], L"--check") == 0) {
        if (!rb_check_stock_exe(argv[2], hash, error, sizeof(error))) {
            fprintf(stderr, "CHECK_FAILED: %s\n", error);
            return 3;
        }
        printf("{\"status\":\"stock_pe_verified\",\"sha256\":\"%s\",\"original_pe_executed\":false,\"gui_acceptance\":false}\n", hash);
        return 0;
    }
    if (argc >= 3 && wcscmp(argv[1], L"--launch") == 0) {
        const WCHAR *app_path = argv[2];
        const WCHAR *info_path = NULL;
        const WCHAR *observe_runfile = NULL;
        const WCHAR *ott_delay_start = NULL, *ott_delay_stop = NULL;
        const WCHAR *ott_source = NULL, *ott_groups[RB_LAUNCH_OTT_MAX_GROUPS];
        int wait_eof = 0;
        int observe_gui = 0, observe_ott = 0;
        int edit_otd = 0, edit_rtse = 0, edit_aeplan = 0;
        int inspect_puls = 0;
        unsigned server_port = 0;
        unsigned callback_port = 0;
        unsigned ott_group_count = 0;
        int idx;
        for (idx = 3; idx < argc; ++idx) {
            if (wcscmp(argv[idx], L"--wait-eof") == 0) {
                wait_eof = 1;
            } else if (wcscmp(argv[idx], L"--info-file") == 0 && idx + 1 < argc) {
                info_path = argv[++idx];
            } else if ((wcscmp(argv[idx], L"--observe-runfile") == 0 ||
                        wcscmp(argv[idx], L"--observe-gui-runfile") == 0 ||
                        wcscmp(argv[idx], L"--observe-gui-ott-runfile") == 0) && !observe_runfile && idx + 1 < argc) {
                observe_ott = wcscmp(argv[idx], L"--observe-gui-ott-runfile") == 0;
                observe_gui = observe_ott || wcscmp(argv[idx], L"--observe-gui-runfile") == 0;
                observe_runfile = argv[++idx];
            } else if (wcscmp(argv[idx], L"--ott-initial-delay-window") == 0 && !ott_delay_start && idx + 2 < argc) {
                ott_delay_start = argv[++idx];
                ott_delay_stop = argv[++idx];
            } else if (wcscmp(argv[idx], L"--ott-delay-source") == 0 && !ott_source && idx + 1 < argc) {
                ott_source = argv[++idx];
            } else if (wcscmp(argv[idx], L"--ott-enabled-group") == 0 && idx + 1 < argc) {
                const WCHAR *group = argv[++idx];
                if (ott_group_count == _countof(ott_groups) || !valid_ott_group(group) ||
                    (ott_group_count && wcscmp(ott_groups[ott_group_count - 1], group) >= 0)) {
                    fputs("Use distinct, ascending ASCII OTT group names.\n", stderr);
                    return 2;
                }
                ott_groups[ott_group_count++] = group;
            } else if (wcscmp(argv[idx], L"--edit-otd") == 0 && !edit_otd && !edit_rtse && !edit_aeplan) {
                edit_otd = 1;
            } else if (wcscmp(argv[idx], L"--edit-rtse") == 0 && !edit_otd && !edit_rtse && !edit_aeplan) {
                edit_rtse = 1;
            } else if (wcscmp(argv[idx], L"--edit-aeplan") == 0 && !edit_otd && !edit_rtse && !edit_aeplan) {
                edit_aeplan = 1;
            } else if (wcscmp(argv[idx], L"--inspect-puls") == 0 && !inspect_puls) {
                inspect_puls = 1;
            } else if (wcscmp(argv[idx], L"--observe-otd") == 0 && !server_port && idx + 2 < argc) {
                server_port = otd_port(argv[++idx]);
                callback_port = otd_port(argv[++idx]);
                if (!server_port || !callback_port || server_port == callback_port) {
                    fputs("Select two distinct valid OTD loopback ports.\n", stderr);
                    return 2;
                }
            } else {
                fprintf(stderr, "Unsupported option for --launch.\n");
                return 2;
            }
        }
        if (inspect_puls && (edit_otd || edit_rtse || edit_aeplan || observe_runfile || server_port ||
                             ott_delay_start || ott_source || ott_group_count)) {
            fputs("PULS inspection requires a separate interactive session without a run file.\n", stderr);
            return 2;
        }
        if ((edit_otd || edit_rtse || edit_aeplan) && (observe_runfile || server_port)) {
            fputs("OTD, RTSE, and AePlan editing each require a separate interactive session.\n", stderr);
            return 2;
        }
        if (server_port && (!observe_runfile || observe_gui)) {
            fputs("OTD requires an owned scripted observation run file.\n", stderr);
            return 2;
        }
        if (ott_delay_start && (!observe_ott || !valid_ott_clock(ott_delay_start) ||
            !valid_ott_clock(ott_delay_stop) || wcscmp(ott_delay_start, ott_delay_stop) > 0)) {
            fputs("The OTT initial-delay window requires a same-day clock interval in an owned GUI OTT run.\n", stderr);
            return 2;
        }
        if (observe_runfile && (!wait_eof || !valid_observation_file(observe_runfile, L".run"))) {
            fputs("Observation requires --wait-eof and a canonical existing ASCII .run drive path using '/'.\n", stderr);
            return 2;
        }
        if ((ott_source || ott_group_count) && (!observe_ott || !ott_source || !ott_group_count ||
            !valid_ott_source(observe_runfile, ott_source))) {
            fputs("OTT argument selection requires a same-project .txt source and enabled groups in an owned GUI OTT run.\n", stderr);
            return 2;
        }
        if (!rb_check_stock_exe(app_path, hash, error, sizeof(error))) {
            fprintf(stderr, "LAUNCH_REFUSED: %s\n", error);
            return 3;
        }
        return launch_fresh(app_path, info_path, wait_eof, observe_runfile, observe_gui, observe_ott,
                            ott_delay_start, ott_delay_stop, ott_source, ott_groups, ott_group_count,
                            edit_otd, edit_rtse, edit_aeplan, inspect_puls, server_port, callback_port);
    }
    fprintf(stderr, "Unsupported arguments. PID attach and arbitrary injection are intentionally unavailable.\n");
    return 2;
}
