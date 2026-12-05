/* File-only printing through the existing original AppKit view and print engine. */
#define RB_PRINT_MAX_PAGES 4096u
#define RB_PRINT_PAGE_LABEL 48u

typedef struct {
    float paper[2], margins[4], scale;
    int orientation, horizontal, vertical;
    char paper_name[RB_MAX_NAME_LEN * 4u];
} RbNativePrintLayout;

typedef struct {
    RbExecCtx *ctx;
    RbSaveAllFamily family;
    int window_number, first, last, has_scale, file;
    float scale;
    const char *expected_sha, *output;
    Id app, controller, window, doc, view, original_info;
    HANDLE source_guard;
    WCHAR source[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN];
    char source_sha[65], output_sha[65];
    char source_path[RB_SAVE_ALL_TEXT], alert[192];
    RbNativePrintLayout layout;
    unsigned pages, page_trailers, declared;
    int dsc_trailer, source_unchanged, native_started, native_returned, native_success, postscript;
    int page_ordinals[RB_PRINT_MAX_PAGES];
    char page_labels[RB_PRINT_MAX_PAGES][RB_PRINT_PAGE_LABEL];
    const char *status;
} RbNativePrint;

static Id native_print_key(HMODULE appkit, const char *name)
{
    const void *exported = (const void *)GetProcAddress(appkit, name);
    Id result = NULL;
    if (exported) memcpy(&result, exported, sizeof(result));
    return result;
}

static int native_print_layout(Id info, RbNativePrintLayout *layout)
{
    ULONGLONG paper;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll");
    Id scale_key, native_scale;
    unsigned i;
    if (!observe_exact_class(info, g_lookup("NSPrintInfo")) || !appkit) return 0;
    /* OpenStep x86 returns this pair of floats in EAX:EDX, unlike NSRect. */
    paper = ((ULONGLONG (__cdecl *)(Id, Sel))g_objc_send)(info, SEL("paperSize"));
    memcpy(layout->paper, &paper, sizeof(layout->paper));
    layout->margins[0] = FLOAT0(info, "leftMargin");
    layout->margins[1] = FLOAT0(info, "rightMargin");
    layout->margins[2] = FLOAT0(info, "bottomMargin");
    layout->margins[3] = FLOAT0(info, "topMargin");
    layout->orientation = INT0(info, "orientation");
    layout->horizontal = INT0(info, "horizontalPagination");
    layout->vertical = INT0(info, "verticalPagination");
    scale_key = native_print_key(appkit, "NSPrintScalingFactor");
    native_scale = scale_key ? SEND1(SEND0(info, "dictionary"), "objectForKey:", scale_key) : NULL;
    layout->scale = native_scale ? FLOAT0(native_scale, "floatValue") : 1.0f;
    read_nsstring_utf8(SEND0(info, "paperName"), layout->paper_name, sizeof(layout->paper_name));
    for (i = 0; i < 4u; ++i) if (!isfinite(layout->margins[i])) return 0;
    return isfinite(layout->paper[0]) && isfinite(layout->paper[1]) &&
           layout->paper[0] > 0.0f && layout->paper[1] > 0.0f &&
           isfinite(layout->scale) && layout->scale > 0.0f &&
           layout->horizontal >= 0 && layout->horizontal <= 2 &&
           layout->vertical >= 0 && layout->vertical <= 2;
}

static int native_print_locate(RbNativePrint *job)
{
    char ansi[RB_MAX_PATH_LEN], error[96];
    Class view_class = g_lookup("NSView");
    job->app = SEND0(g_lookup("NSApplication"), "sharedApplication");
    job->controller = get_controller();
    job->window = close_live_find_window(job->app, job->family, job->window_number);
    if (!job->controller || !job->window) return 0;
    job->doc = close_live_doc_for_window(job->family, job->window);
    if (!job->doc || CHAR0(job->doc, "isDirty") ||
        !save_all_read_path(SEND0(job->doc, "docFileName"), job->source_path, sizeof(job->source_path)) ||
        !rb_policy_utf8_to_wide_and_ansi(job->source_path, job->source, RB_MAX_PATH_LEN,
                                       ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job->source, g_save_all_spec[job->family].suffix) ||
        !live_plain_path(job->source, 1)) return 0;
    job->source_guard = CreateFileW(job->source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (job->source_guard == INVALID_HANDLE_VALUE ||
        !save_all_existing_digest(job->source, job->source_sha) || strcmp(job->source_sha, job->expected_sha)) return 0;
    job->view = SEND0(job->doc, "documentView");
    job->original_info = SEND0(job->doc, "printInfo");
    return view_class && job->view && CHAR1(job->view, "isKindOfClass:", view_class) &&
           native_print_layout(job->original_info, &job->layout);
}

static void native_print_set_object(Id dictionary, Id object, Id key)
{
    ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(dictionary, SEL("setObject:forKey:"), object, key);
}

static int native_print_set_number(HMODULE appkit, Id dict, const char *name, const char *factory, int value)
{
    Id key = native_print_key(appkit, name);
    Class number = g_lookup("NSNumber");
    Id item;
    if (!key || !number) return 0;
    if (!strcmp(factory, "numberWithBool:")) {
        item = ((Id (__cdecl *)(Id, Sel, signed char))g_objc_send)(number, SEL(factory), (signed char)value);
    } else {
        item = ((Id (__cdecl *)(Id, Sel, int))g_objc_send)(number, SEL(factory), value);
    }
    if (!item) return 0;
    native_print_set_object(dict, item, key);
    return CHAR1(SEND1(dict, "objectForKey:", key), "isEqual:", item);
}

static int native_print_configure(RbNativePrint *job, HMODULE appkit, Id info, Id target)
{
    Id dict = SEND0(info, "dictionary"), source_dict = SEND0(job->original_info, "dictionary");
    Id save_job = native_print_key(appkit, "NSPrintSaveJob");
    Id save_key = native_print_key(appkit, "NSPrintSavePath");
    Id scale_key = native_print_key(appkit, "NSPrintScalingFactor");
    Id native_scale;
    Class number = g_lookup("NSNumber");
    if (!dict || dict == source_dict || !save_job || !save_key || !scale_key || !number) return 0;
    VOID1(info, "setJobDisposition:", save_job);
    native_print_set_object(dict, target, save_key);
    if (!native_print_set_number(appkit, dict, "NSPrintAllPages", "numberWithBool:", job->first == 0) ||
        !native_print_set_number(appkit, dict, "NSPrintCopies", "numberWithInt:", 1) ||
        !native_print_set_number(appkit, dict, "NSPrintPagesPerSheet", "numberWithInt:", 1) ||
        !native_print_set_number(appkit, dict, "NSPrintReversePageOrder", "numberWithBool:", 0)) return 0;
    if (job->first &&
        (!native_print_set_number(appkit, dict, "NSPrintFirstPage", "numberWithInt:", job->first) ||
         !native_print_set_number(appkit, dict, "NSPrintLastPage", "numberWithInt:", job->last))) return 0;
    if (job->has_scale) {
        native_scale = ((Id (__cdecl *)(Id, Sel, float))g_objc_send)(number, SEL("numberWithFloat:"), job->scale);
        if (!native_scale) return 0;
        native_print_set_object(dict, native_scale, scale_key);
        if (!CHAR1(SEND1(dict, "objectForKey:", scale_key), "isEqual:", native_scale)) return 0;
    }
    return CHAR1(SEND0(info, "jobDisposition"), "isEqual:", save_job) &&
           CHAR1(SEND1(dict, "objectForKey:", save_key), "isEqualToString:", target);
}

static int native_print_verify_options(const RbNativePrint *job, HMODULE appkit, Id operation, Id target)
{
    Id effective = SEND0(operation, "printInfo"), dict = SEND0(effective, "dictionary");
    Id save_job = native_print_key(appkit, "NSPrintSaveJob");
    Id save_key = native_print_key(appkit, "NSPrintSavePath");
    Id all_pages = native_print_key(appkit, "NSPrintAllPages");
    Id first_page = native_print_key(appkit, "NSPrintFirstPage");
    Id last_page = native_print_key(appkit, "NSPrintLastPage");
    Id scale_key = native_print_key(appkit, "NSPrintScalingFactor");
    Id copies = native_print_key(appkit, "NSPrintCopies");
    Id sheets = native_print_key(appkit, "NSPrintPagesPerSheet");
    Id reverse = native_print_key(appkit, "NSPrintReversePageOrder");
    RbNativePrintLayout effective_layout;
    unsigned i;
    memset(&effective_layout, 0, sizeof(effective_layout));
    if (!dict || dict == SEND0(job->original_info, "dictionary") ||
        !save_job || !save_key || !all_pages || !first_page || !last_page || !scale_key || !copies || !sheets || !reverse ||
        CHAR0(operation, "showPanels") || SEND0(operation, "view") != job->view ||
        !CHAR1(SEND0(effective, "jobDisposition"), "isEqual:", save_job) ||
        !CHAR1(SEND1(dict, "objectForKey:", save_key), "isEqualToString:", target) ||
        !native_print_layout(effective, &effective_layout) ||
        effective_layout.orientation != job->layout.orientation ||
        effective_layout.horizontal != job->layout.horizontal || effective_layout.vertical != job->layout.vertical ||
        !SEND1(dict, "objectForKey:", all_pages) ||
        (CHAR0(SEND1(dict, "objectForKey:", all_pages), "boolValue") != 0) != (job->first == 0) ||
        INT0(SEND1(dict, "objectForKey:", copies), "intValue") != 1 ||
        INT0(SEND1(dict, "objectForKey:", sheets), "intValue") != 1 ||
        CHAR0(SEND1(dict, "objectForKey:", reverse), "boolValue")) return 0;
    for (i = 0; i < 4u; ++i) if (effective_layout.margins[i] != job->layout.margins[i]) return 0;
    for (i = 0; i < 2u; ++i) if (effective_layout.paper[i] != job->layout.paper[i]) return 0;
    if (job->first &&
        (INT0(SEND1(dict, "objectForKey:", first_page), "intValue") != job->first ||
         INT0(SEND1(dict, "objectForKey:", last_page), "intValue") != job->last)) return 0;
    return effective_layout.scale == (job->has_scale ? job->scale : job->layout.scale);
}

static void native_print_run_operation(void *raw)
{
    RbNativePrint *job = (RbNativePrint *)raw;
    Class cls = g_lookup("NSPrintOperation");
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll");
    Id target, copy, operation;
    char ansi[RB_MAX_PATH_LEN], error[96];
    WCHAR checked[RB_MAX_PATH_LEN];
    if (!cls || !appkit || SEND0(cls, "currentOperation") ||
        !rb_policy_utf8_to_wide_and_ansi(job->output, checked, RB_MAX_PATH_LEN,
                                       ansi, sizeof(ansi), error, sizeof(error)) ||
        _wcsicmp(checked, job->target)) return;
    target = make_nsstring_ansi(ansi);
    copy = SEND0(job->original_info, "copy");
    if (!target || !copy || copy == job->original_info) return;
    VOID0(copy, "autorelease");
    if (!native_print_configure(job, appkit, copy, target)) return;
    operation = SEND2(cls, "printOperationWithView:printInfo:", job->view, copy);
    if (!observe_exact_class(operation, cls)) return;
    VOID_CHAR(operation, "setShowPanels:", 0);
    if (!native_print_verify_options(job, appkit, operation, target) || !live_plain_path(job->target, 0) ||
        GetFileAttributesW(job->target) != INVALID_FILE_ATTRIBUTES ||
        GetLastError() != ERROR_FILE_NOT_FOUND) return;
    /* Only the verified AppKit NSPrintSaveJob branch is reachable. */
    job->native_started = 1;
    job->native_success = CHAR0(operation, "runOperation") != 0;
    job->native_returned = 1;
}

static int native_print_ps_line(RbNativePrint *job, const char *line, unsigned *nesting)
{
    long number;
    char *end;
    if (!strncmp(line, "%%BeginDocument:", 16u) || !strncmp(line, "%%BeginFile:", 12u)) {
        ++*nesting;
    } else if (!strcmp(line, "%%EndDocument") || !strcmp(line, "%%EndFile")) {
        if (!*nesting) return 0;
        --*nesting;
    } else if (!*nesting && !strncmp(line, "%%Page:", 7u)) {
        const char *label = line + 7, *ordinal = line + strlen(line), *label_end;
        size_t length;
        if (job->dsc_trailer || job->pages != job->page_trailers || job->pages >= RB_PRINT_MAX_PAGES) return 0;
        while (ordinal > label && (ordinal[-1] == ' ' || ordinal[-1] == '\t')) --ordinal;
        while (ordinal > label && ordinal[-1] != ' ' && ordinal[-1] != '\t') --ordinal;
        while (*label == ' ' || *label == '\t') ++label;
        label_end = ordinal;
        while (label_end > label && (label_end[-1] == ' ' || label_end[-1] == '\t')) --label_end;
        if (label_end <= label) return 0;
        length = (size_t)(label_end - label);
        number = strtol(ordinal, &end, 10);
        if (end == ordinal || (*end && *end != ' ' && *end != '\t') ||
            number < 1 || number > (long)RB_PRINT_MAX_PAGES || length >= RB_PRINT_PAGE_LABEL) return 0;
        memcpy(job->page_labels[job->pages], label, length);
        job->page_labels[job->pages][length] = '\0';
        job->page_ordinals[job->pages++] = (int)number;
    } else if (!*nesting && !strcmp(line, "%%PageTrailer")) {
        if (job->dsc_trailer || job->page_trailers + 1u != job->pages) return 0;
        ++job->page_trailers;
    } else if (!*nesting && !strcmp(line, "%%Trailer")) {
        if (job->dsc_trailer || !job->pages || job->pages != job->page_trailers) return 0;
        job->dsc_trailer = 1;
    } else if (!*nesting && job->dsc_trailer && !strncmp(line, "%%Pages:", 8u)) {
        const char *count = line + 8;
        number = strtol(count, &end, 10);
        if (end == count || number <= 0 || number > (long)RB_PRINT_MAX_PAGES || job->declared) return 0;
        job->declared = (unsigned)number;
    }
    return 1;
}

static int native_print_read_postscript(RbNativePrint *job)
{
    BYTE buffer[16384];
    char line[512];
    DWORD got, size, index;
    unsigned nesting = 0, used = 0;
    int started = 0, overflow = 0, ok = 0;
    HANDLE file;
    if (!live_plain_path(job->target, 1)) return 0;
    file = CreateFileW(job->target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    size = GetFileSize(file, NULL);
    if (size < 11 || size > RB_LIVE_ARCHIVE_MAX || !live_regular_digest(job->target, job->output_sha)) goto done;
    for (;;) {
        if (!ReadFile(file, buffer, (DWORD)sizeof(buffer), &got, NULL)) goto done;
        if (!got) break;
        if (!started) {
            if (got < 11u || memcmp(buffer, "%!PS-Adobe-", 11u)) goto done;
            started = 1;
        }
        for (index = 0; index < got; ++index) {
            BYTE byte = buffer[index];
            if (byte == '\r' || byte == '\n') {
                if (used && !overflow) {
                    line[used] = '\0';
                    if (!native_print_ps_line(job, line, &nesting)) goto done;
                }
                used = 0;
                overflow = 0;
            } else if (used + 1u < sizeof(line)) {
                line[used++] = (char)byte;
            } else {
                overflow = 1;
            }
        }
    }
    if (used && !overflow) {
        line[used] = '\0';
        if (!native_print_ps_line(job, line, &nesting)) goto done;
    }
    ok = started && !nesting && job->dsc_trailer && job->pages == job->declared;
done:
    CloseHandle(file);
    return ok;
}

static void native_print_receipt(RbNativePrint *job)
{
    RbJsonBuf *out = &job->ctx->response;
    const RbNativePrintLayout *layout = &job->layout;
    unsigned i;
    begin_ok_json(out, job->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, job->file ? "file" : "inspect");
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, job->status);
    rb_jbuf_key(out, "family", 1); rb_jbuf_str(out, g_save_all_spec[job->family].name);
    rb_jbuf_key(out, "window_number", 1); rb_jbuf_int(out, job->window_number);
    rb_jbuf_key(out, "source_path", 1); rb_jbuf_str(out, job->source_path);
    rb_jbuf_key(out, "source_sha256", 1); rb_jbuf_str(out, job->source_sha);
    rb_jbuf_key(out, "source_unchanged", 1); rb_jbuf_bool(out, job->source_unchanged);
    rb_jbuf_key(out, "layout", 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "paper_name", 0);
    if (*layout->paper_name) rb_jbuf_str(out, layout->paper_name); else rb_jbuf_null(out);
    rb_jbuf_key(out, "paper_size_pt", 1); rb_jbuf_char(out, '[');
    write_observe_time(out, layout->paper[0]); rb_jbuf_char(out, ','); write_observe_time(out, layout->paper[1]);
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "margins_pt", 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "left", 0); write_observe_time(out, layout->margins[0]);
    rb_jbuf_key(out, "right", 1); write_observe_time(out, layout->margins[1]);
    rb_jbuf_key(out, "bottom", 1); write_observe_time(out, layout->margins[2]);
    rb_jbuf_key(out, "top", 1); write_observe_time(out, layout->margins[3]);
    rb_jbuf_char(out, '}');
    rb_jbuf_key(out, "orientation", 1); rb_jbuf_int(out, layout->orientation);
    rb_jbuf_key(out, "horizontal_pagination", 1); rb_jbuf_int(out, layout->horizontal);
    rb_jbuf_key(out, "vertical_pagination", 1); rb_jbuf_int(out, layout->vertical);
    rb_jbuf_key(out, "scale", 1); write_observe_time(out, layout->scale);
    rb_jbuf_char(out, '}');
    if (job->file) {
        rb_jbuf_key(out, "output_path", 1); rb_jbuf_str(out, job->output);
        rb_jbuf_key(out, "output_sha256", 1);
        if (*job->output_sha) rb_jbuf_str(out, job->output_sha); else rb_jbuf_null(out);
        rb_jbuf_key(out, "native_returned", 1); rb_jbuf_bool(out, job->native_returned);
        rb_jbuf_key(out, "native_success", 1); rb_jbuf_bool(out, job->native_success);
        rb_jbuf_key(out, "postscript_verified", 1); rb_jbuf_bool(out, job->postscript);
        rb_jbuf_key(out, "native_alert", 1);
        if (*job->alert) rb_jbuf_str(out, job->alert); else rb_jbuf_null(out);
        rb_jbuf_key(out, "first_page", 1);
        if (job->first) rb_jbuf_int(out, job->first); else rb_jbuf_null(out);
        rb_jbuf_key(out, "last_page", 1);
        if (job->last) rb_jbuf_int(out, job->last); else rb_jbuf_null(out);
        rb_jbuf_key(out, "applied_scale", 1); write_observe_time(out, job->has_scale ? job->scale : layout->scale);
        rb_jbuf_key(out, "page_count", 1); rb_jbuf_uint(out, job->pages);
        rb_jbuf_key(out, "dsc_declared_count", 1);
        if (job->declared) rb_jbuf_uint(out, job->declared); else rb_jbuf_null(out);
        rb_jbuf_key(out, "dsc_pages", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < job->pages; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_char(out, '{');
            rb_jbuf_key(out, "label", 0); rb_jbuf_str(out, job->page_labels[i]);
            rb_jbuf_key(out, "ordinal", 1); rb_jbuf_int(out, job->page_ordinals[i]);
            rb_jbuf_char(out, '}');
        }
        rb_jbuf_char(out, ']');
    }
    end_ok_json(out);
}

static void native_print_dispatch(void *raw)
{
    RbNativePrint *job = (RbNativePrint *)raw;
    RbExecCtx *ctx = job->ctx;
    int invocation = -1;
    char ansi[RB_MAX_PATH_LEN], error[96], digest[65] = {0};
    RbNativePrintLayout after;
    if (!native_print_locate(job)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_PRINT_SOURCE_UNAVAILABLE",
                         "The clean original worksheet or corridor and print layout could not be bound to the source SHA-256");
        return;
    }
    if (!job->file) {
        job->status = "inspected";
        job->source_unchanged = 1;
        native_print_receipt(job);
        return;
    }
    if (!rb_policy_validate_fresh_save_path(&g_policy, job->output, job->target, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job->target, L".ps") || !live_plain_path(job->target, 0)) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                         "Choose a fresh local .ps target below an existing safe directory");
        return;
    }
    if (!CHAR0(job->controller, "versionAllowsPrinting")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_PRINT_NOT_ALLOWED",
                         "The original version did not grant printing permission");
        return;
    }
    __try {
        invocation = rb_exception_invoke(native_print_run_operation, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_alert_triggered) {
        strncpy_s(job->alert, sizeof(job->alert), g_alert_summary, _TRUNCATE);
        g_alert_triggered = 0; /* preserve the original alert with any file evidence */
    }
    job->postscript = job->native_started && native_print_read_postscript(job);
    memset(&after, 0, sizeof(after));
    job->source_unchanged = get_controller() == job->controller &&
                            close_live_find_window(job->app, job->family, job->window_number) == job->window &&
                            close_live_doc_for_window(job->family, job->window) == job->doc &&
                            !CHAR0(job->doc, "isDirty") && SEND0(job->doc, "documentView") == job->view &&
                            SEND0(job->doc, "printInfo") == job->original_info &&
                            native_print_layout(job->original_info, &after) &&
                            !memcmp(&job->layout, &after, sizeof(after)) &&
                            save_all_existing_digest(job->source, digest) && !strcmp(digest, job->source_sha);
    /* On this AppKit the successful NSPrintSaveJob delivery produces a nil result from
     * NSView's print helper (RVA 0x175388, 0x1757ab), so runOperation returns NO.
     * Require normal completion and the original file's complete page/trailer records. */
    job->status = invocation == 1 && job->native_returned && job->postscript && job->source_unchanged && !*job->alert ?
                    "printed_file" : "print_unverified";
    native_print_receipt(job);
}

static void handle_native_document_print(RbExecCtx *ctx)
{
    const RbJsonValue *first_arg = rb_json_get(ctx->params, "first_page");
    const RbJsonValue *last_arg = rb_json_get(ctx->params, "last_page");
    const RbJsonValue *scale_arg = rb_json_get(ctx->params, "scale");
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *family_arg = rb_json_as_string(rb_json_get(ctx->params, "family"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *output = rb_json_as_string(rb_json_get(ctx->params, "output_path"));
    int file = action && !strcmp(action, "file"), invocation = -1, window_number, first = 0, last = 0;
    RbSaveAllFamily family;
    RbNativePrint *job;
    double scale = 0.0;
    if (!ctx->params || !action || !family_arg || !valid_sha256_text(sha) ||
        !rb_json_as_int(rb_json_get(ctx->params, "window_number"), &window_number) || window_number <= 0) goto invalid;
    if (!strcmp(family_arg, "worksheet")) family = RB_SAVE_ALL_WORKSHEET;
    else if (!strcmp(family_arg, "corridor")) family = RB_SAVE_ALL_CORRIDOR;
    else goto invalid;
    if (file) {
        if (!output || ctx->params->count != (size_t)(5u + !!first_arg + !!last_arg + !!scale_arg) ||
            (!!first_arg != !!last_arg) ||
            (first_arg && (!rb_json_as_int(first_arg, &first) || !rb_json_as_int(last_arg, &last) ||
                           first < 1 || first > last || last > (int)RB_PRINT_MAX_PAGES)) ||
            (scale_arg && (!rb_json_as_double(scale_arg, &scale) || !isfinite(scale) || scale < 0.01 || scale > 10.0))) goto invalid;
    } else if (strcmp(action, "inspect") || ctx->params->count != 4u) goto invalid;
    job = (RbNativePrint *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_PRINT_UNAVAILABLE", "Print job allocation failed");
        return;
    }
    job->ctx = ctx;
    job->file = file;
    job->family = family;
    job->window_number = window_number;
    job->first = first;
    job->last = last;
    job->has_scale = scale_arg != NULL;
    job->scale = (float)scale;
    job->expected_sha = sha;
    job->output = output;
    __try {
        invocation = rb_exception_invoke(native_print_dispatch, job, NULL);
    } __finally {
        if (job->source_guard && job->source_guard != INVALID_HANDLE_VALUE) CloseHandle(job->source_guard);
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (invocation != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_PRINT_RESULT_UNVERIFIED",
                         "Check the original session and target path before retrying");
    }
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Bind an open worksheet or corridor, source SHA-256 and optional explicit .ps file job, page range and scale");
}
