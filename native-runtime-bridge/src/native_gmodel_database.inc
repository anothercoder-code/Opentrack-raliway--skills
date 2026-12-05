/* Native GModel database round-trip for reviewed copies of the live catalogs.
 * The proprietary archive contains registration metadata. Keep it on disk and
 * return only identities and structural readback. */
typedef struct {
    const char *family, *export_selector, *import_selector, *root_class;
    const WCHAR *suffix, *source_suffix;
    unsigned db_index, export_va, import_va;
} RbGModelDatabaseSpec;

static const RbGModelDatabaseSpec g_gmodel_databases[] = {
    {"trains", "exportTrainsToGModelFile:", "importGModelTrainDB:", "OTTrainList", L".trainsgmodel", L".trains", 1u, 0x6cc01cu, 0x431030u},
    {"courses", "exportCoursesToGModelFile:", "importGModelCourseDB:", "OTCourseList", L".coursesgmodel", L".courses", 2u, 0x45c9ccu, 0x431068u},
    {"timetable", "exportTimetableToGModelFile:", "importGModelTimetableDB:", "NSDictionary", L".timetablegmodel", L".timetable", 3u, 0x684fd0u, 0x4310a0u},
    {"dest", "exportItineraryToGModelFile:", "importGModelItineraryDB:", "OTDestInfoList", L".destgmodel", L".dest", 5u, 0x488234u, 0x4310d8u},
    {"stations", "exportStationsToGModelFile:", "importGModelStationsDB:", "NSDictionary", L".stationsgmodel", L".stations", 4u, 0x6662b0u, 0x431110u},
};

typedef struct {
    const RbGModelDatabaseSpec *spec;
    Id app, controller, root, target_name, decoded;
    RbOttOpenReceipt picker;
    unsigned source_records, decoded_records;
    int export_mode, decoder_verified, snapshot_unchanged;
    char source_live_sha[65], decoded_live_sha[65];
    const char *stage;
} RbGModelDatabase;

static int gmodel_database_method(Class cls, const char *selector, int class_method, const char *types, unsigned va)
{
    HMODULE stock = GetModuleHandleW(NULL);
    Method *method = cls ? (class_method ? g_get_class_method(cls, SEL(selector)) :
                            g_get_method(cls, SEL(selector))) : NULL;
    return stock && method && method->types && !strcmp(method->types, types) &&
           method->imp == (BYTE *)stock + (va - 0x400000u);
}

static Id gmodel_database_root(const RbGModelDatabase *job)
{
    if (job->spec->db_index == 5u) return SEND0(job->controller, "destInfoList");
    return export_db_root(job->controller, &g_export_db_spec[job->spec->db_index]);
}

static int gmodel_database_valid_root(const RbGModelDatabase *job, Id root)
{
    Class cls = g_lookup(job->spec->root_class);
    return root && cls && CHAR1(root, "isKindOfClass:", cls) &&
           UINT0(root, "count") > 0u && UINT0(root, "count") <= 100000u;
}

static int gmodel_database_archive_sha(Id root, char digest[65])
{
    RbExportDbRun run = {0};
    run.archiver = g_lookup("NSArchiver");
    return export_db_live_digest(&run, root, digest);
}

static void gmodel_database_export(void *raw)
{
    RbGModelDatabase *job = raw;
    VOID1(job->controller, job->spec->export_selector, job->target_name);
}

static void gmodel_database_decode(void *raw)
{
    RbGModelDatabase *job = raw;
    Id name = make_nsstring_ansi("RootObject");
    job->decoded = SEND2(g_lookup("GMUnarchiver"), "unarchiveObjectWithName:fromFile:", name, job->target_name);
    if (job->decoded == job->root || !gmodel_database_valid_root(job, job->decoded)) return;
    job->decoded_records = UINT0(job->decoded, "count");
    job->decoder_verified = gmodel_database_archive_sha(job->decoded, job->decoded_live_sha) &&
                            job->decoded_records == job->source_records;
}

#include "native_gmodel_database_accept.inc"
#include "native_gmodel_database_catalog.inc"

static void handle_native_gmodel_database(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *family = rb_json_as_string(rb_json_get(ctx->params, "family"));
    const char *source = rb_json_as_string(rb_json_get(ctx->params, "bound_source_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "bound_source_sha256"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "gmodel_path"));
    const char *target_sha = rb_json_as_string(rb_json_get(ctx->params, "gmodel_sha256"));
    const RbExportDbSpec *db;
    RbGModelDatabase job = {0};
    HANDLE source_lock = INVALID_HANDLE_VALUE, gmodel_lock = INVALID_HANDLE_VALUE;
    WCHAR source_wide[RB_MAX_PATH_LEN], target_wide[RB_MAX_PATH_LEN], bound_wide[RB_MAX_PATH_LEN];
    char bound_text[RB_MAX_PATH_LEN], target_ansi[RB_MAX_PATH_LEN], error[128], actual[65], gmodel_sha[65] = {0};
    Id preferences, simulation;
    unsigned i;
    int ok = 0, accepting, accepting_catalog;

    if (!ctx->params || !action || !family || !source || !valid_sha256_text(source_sha) || !target) goto invalid;
    job.export_mode = !strcmp(action, "export_and_decode");
    accepting = !strcmp(action, "accept_import");
    accepting_catalog = !strcmp(action, "accept_catalog");
    if ((!job.export_mode && ((!accepting && !accepting_catalog && strcmp(action, "cancel_import")) || !valid_sha256_text(target_sha))) ||
        (!accepting_catalog && ctx->params->count != (job.export_mode ? 5u : accepting ? 8u : 6u))) goto invalid;
    for (i = 0; i < _countof(g_gmodel_databases); ++i) if (!strcmp(family, g_gmodel_databases[i].family)) break;
    if (i == _countof(g_gmodel_databases)) goto invalid;
    job.spec = &g_gmodel_databases[i];
    db = &g_export_db_spec[job.spec->db_index];
    if (!pref_session_path(source, source_wide, NULL) || !worksheet_file_suffix(source_wide, job.spec->source_suffix) ||
        (job.export_mode ? !rb_policy_validate_fresh_save_path(&g_policy, target, target_wide, _countof(target_wide),
                                                               target_ansi, sizeof(target_ansi), error, sizeof(error)) :
                           !rb_policy_validate_open_path(target, target_wide, _countof(target_wide),
                                                         target_ansi, sizeof(target_ansi), error, sizeof(error))) ||
        !worksheet_file_suffix(target_wide, job.spec->suffix) || !live_plain_path(target_wide, !job.export_mode)) goto invalid;

    job.app = get_controller();
    preferences = SEND0(job.app, "preferencesController");
    simulation = active_simulation();
    read_nsstring_utf8(SEND0(preferences, db->preference), bound_text, sizeof(bound_text));
    if (g_observe_root[0] || !g_fingerprinted || !observe_exact_class(job.app, g_lookup("OTController")) ||
        !CHAR0(job.app, "isLicensed") || !CHAR0(job.app, "versionAllowsSaving") ||
        CHAR0(job.app, "scriptInitOrScriptMode") || (simulation && observe_state(simulation) != 0) ||
        !pref_session_path(bound_text, bound_wide, NULL) || _wcsicmp(bound_wide, source_wide)) goto unavailable;
    job.controller = job.spec->db_index == 5u ? pref_session_dest(job.app) : export_db_controller(job.app, db);
    job.root = gmodel_database_root(&job);
    if (!job.controller || !gmodel_database_valid_root(&job, job.root) ||
        !gmodel_database_method(g_lookup(job.spec->db_index == 5u ? "OTDestInspector" : db->controller_class),
                               job.spec->export_selector, 0, "v12@0:4@8", job.spec->export_va) ||
        !gmodel_database_method(g_lookup("OTController"), job.spec->import_selector, 0, "v12@0:4@8", job.spec->import_va) ||
        !gmodel_database_method(g_lookup("GMUnarchiver"), "unarchiveObjectWithName:fromFile:", 1, "@16@0:4@8@12", 0x40a4acu)) goto unavailable;
    job.target_name = make_nsstring_ansi(target_ansi);
    job.source_records = UINT0(job.root, "count");
    if (!job.target_name || !gmodel_database_archive_sha(job.root, job.source_live_sha)) goto unavailable;
    if (accepting) {
        gmodel_database_accept(ctx, &job, i, source_wide, source_sha, target_wide, target_ansi, target_sha);
        return;
    }
    if (accepting_catalog) {
        gmodel_database_accept_catalog(ctx, &job, i, source_wide, source_sha, target_wide, target_ansi, target_sha);
        return;
    }

    __try {
        job.stage = "binding_original_database";
        if (!pref_session_file(source_wide, &source_lock, actual) || strcmp(actual, source_sha)) __leave;
        if (job.export_mode) {
            job.stage = "original_database_export";
            if (GetFileAttributesW(target_wide) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND ||
                rb_exception_invoke(gmodel_database_export, &job, NULL) != 1 || g_alert_triggered ||
                !pref_session_file(target_wide, &gmodel_lock, gmodel_sha)) __leave;
            job.stage = "original_database_decoder";
            if (rb_exception_invoke(gmodel_database_decode, &job, NULL) != 1 || !job.decoder_verified) __leave;
        } else {
            job.stage = "original_database_import_cancel";
            if (!pref_session_file(target_wide, &gmodel_lock, gmodel_sha) || strcmp(gmodel_sha, target_sha) ||
                !reviewed_native_open_picker(job.app, job.spec->import_selector, NULL, target_ansi, 0, &job.picker) ||
                job.picker.accepted || job.picker.file_ok) __leave;
        }
        job.stage = "verifying_original_database_unchanged";
        job.snapshot_unchanged = !g_alert_triggered && gmodel_database_root(&job) == job.root &&
            gmodel_database_archive_sha(job.root, actual) && !strcmp(actual, job.source_live_sha) &&
            live_regular_digest(source_wide, actual) && !strcmp(actual, source_sha) &&
            live_regular_digest(target_wide, actual) && !strcmp(actual, gmodel_sha);
        ok = job.snapshot_unchanged;
    } __finally {
        if (gmodel_lock != INVALID_HANDLE_VALUE) CloseHandle(gmodel_lock);
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
    }
    if (ok && job.export_mode) {
        wcscpy_s(g_gmodel_export_seals[i].path, RB_MAX_PATH_LEN, target_wide);
        strcpy_s(g_gmodel_export_seals[i].sha, sizeof(g_gmodel_export_seals[i].sha), gmodel_sha);
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0);
    rb_jbuf_str(&ctx->response, ok ? (job.export_mode ? "exported_and_decoded" : "original_import_cancelled") : "unverified");
    rb_jbuf_key(&ctx->response, "family", 1); rb_jbuf_str(&ctx->response, family);
    rb_jbuf_key(&ctx->response, "stage", 1); rb_jbuf_str(&ctx->response, job.stage);
    rb_jbuf_key(&ctx->response, "gmodel_sha256", 1);
    if (*gmodel_sha) rb_jbuf_str(&ctx->response, gmodel_sha); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "source_records", 1); rb_jbuf_uint(&ctx->response, job.source_records);
    rb_jbuf_key(&ctx->response, "decoded_records", 1); rb_jbuf_uint(&ctx->response, job.decoded_records);
    rb_jbuf_key(&ctx->response, "source_live_sha256", 1); rb_jbuf_str(&ctx->response, job.source_live_sha);
    rb_jbuf_key(&ctx->response, "decoded_live_sha256", 1);
    if (*job.decoded_live_sha) rb_jbuf_str(&ctx->response, job.decoded_live_sha); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "source_unchanged", 1); rb_jbuf_bool(&ctx->response, job.snapshot_unchanged);
    ott_panel_picker_receipt(&ctx->response, "original_picker", &job.picker);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use one exact bound database and an original family-specific GModel path");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_GMODEL_DATABASE_UNAVAILABLE", "Bind a nonempty reviewed database in an authorized original editing session");
}
