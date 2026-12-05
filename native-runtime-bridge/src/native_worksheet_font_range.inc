/* Compare the native Font action with a direct stock RTF range replacement.
   Include after native_private_font_pasteboard.inc for the sealed text selectors. */
static const char g_native_range_fixture_sha[] =
    "17efc3272de73bb167eb4c2351b881e631f6ce711c5658ae3189370098e9cb33";
static const char g_native_range_text[] = "Font70 control and target";
static const char g_native_range_rtf[] =
    "{\\rtf0\\ansi{\\fonttbl\\f0\\fswiss Helvetica;}{\\colortbl;}\n"
    "\\pard\\qc\n\n\\f0\\fs20\\i\\ul control}\n";

typedef enum {
    RB_FONT_MENU_NONE,
    RB_FONT_MENU_DEFAULT,
    RB_FONT_MENU_TEMPORARY_RICH
} RbFontMenuMode;

typedef struct {
    RbDocSlot *slot;
    int label_id, underline, replace_rtf, changed_responder, changed_selection, restored, verified;
    RbFontMenuMode menu_mode;
    int changed_mode, mode_restored, selection_restored, italic_dispatched, underline_dispatched;
    const char *expected_text, *stage;
    RbFontLabel label;
    Id window, previous_responder;
    RbClipboardTextRange requested, original, selected, effective;
    char before[65], after[65];
    char prefix[65], suffix[65];
} RbFontRangeRun;

static RbClipboardTextRange native_font_range_value(Id editor, const char *selector)
{
    /* OpenStep x86 returns two unsigned 32-bit words in EDX:EAX. */
    ULONGLONG raw = ((ULONGLONG (__cdecl *)(Id, Sel))g_objc_send)(editor, SEL(selector));
    RbClipboardTextRange result;
    result.start = (unsigned)raw;
    result.length = (unsigned)(raw >> 32);
    return result;
}

static void native_font_range_select(Id editor, RbClipboardTextRange range)
{
    ((void (__cdecl *)(Id, Sel, RbClipboardTextRange))g_objc_send)(editor, SEL("setSelectedRange:"), range);
}

static int native_range_equal(RbClipboardTextRange left, RbClipboardTextRange right)
{
    return left.start == right.start && left.length == right.length;
}

static int native_range_rtf_digest(Id editor, RbClipboardTextRange range, char sha[65])
{
    unsigned length;
    Id data = ((Id (__cdecl *)(Id, Sel, RbClipboardTextRange))g_objc_send)(editor, SEL("RTFFromRange:"), range);
    const BYTE *bytes = worksheet_clip_bytes(data, &length);
    return bytes && export_db_sha_bytes(bytes, length, sha);
}

static int native_range_external_text(RbFontRangeRun *job, int verify)
{
    unsigned stop = job->requested.start + job->requested.length;
    RbClipboardTextRange prefix = {0u, job->requested.start};
    RbClipboardTextRange suffix = {stop, UINT0(job->label.string, "length") - stop};
    char prefix_digest[65], suffix_digest[65];
    if (!native_range_rtf_digest(job->label.text, prefix, prefix_digest) ||
        !native_range_rtf_digest(job->label.text, suffix, suffix_digest)) return 0;
    if (verify) return !strcmp(job->prefix, prefix_digest) && !strcmp(job->suffix, suffix_digest);
    return !strcpy_s(job->prefix, sizeof(job->prefix), prefix_digest) &&
           !strcpy_s(job->suffix, sizeof(job->suffix), suffix_digest);
}

static int native_range_replace_rtf(RbFontRangeRun *job, Id document)
{
    Class data_class = g_lookup("NSData");
    Id data;
    if (!data_class || !native_range_external_text(job, 0)) return 0;
    data = ((Id (__cdecl *)(Id, Sel, const void *, unsigned))g_objc_send)(
        data_class, SEL("dataWithBytes:length:"), g_native_range_rtf, (unsigned)sizeof(g_native_range_rtf) - 1u);
    if (!data || !CHAR1(data, "isKindOfClass:", data_class)) return 0;
    ((void (__cdecl *)(Id, Sel, RbClipboardTextRange, Id))g_objc_send)(
        job->label.text, SEL("replaceCharactersInRange:withRTF:"), job->selected, data);
    /* The content method edits storage. Post the original editor's normal change notification. */
    VOID0(job->label.text, "didChangeText");
    return CHAR0(document, "isDirty") && !g_alert_triggered;
}

static Sel native_range_menu_action(Id item)
{
    return ((Sel (__cdecl *)(Id, Sel))g_objc_send)(item, SEL("action"));
}

static int native_range_is_menu(Id menu)
{
    Class menu_panel = g_lookup("NSMenuPanel"), nib_menu = g_lookup("NSMenu");
    /* OpenStep loads the NSMenu archive class with NSMenuPanel's methods. */
    return menu && ((menu_panel && CHAR1(menu, "isKindOfClass:", menu_panel)) ||
                    (nib_menu && CHAR1(menu, "isKindOfClass:", nib_menu)));
}

static Id native_range_font_submenu(Id menu, const char *title)
{
    Id item, submenu;
    if (!native_range_is_menu(menu)) return NULL;
    item = SEND1(menu, "itemWithTitle:", make_nsstring_ansi(title));
    if (!item || native_range_menu_action(item) != SEL("submenuAction:")) return NULL;
    submenu = SEND0(item, "target");
    return native_range_is_menu(submenu) ? submenu : NULL;
}

static int native_range_menu_responder(Id app, RbFontRangeRun *job)
{
    return SEND0(app, "keyWindow") == job->window && SEND0(job->window, "firstResponder") == job->label.text &&
           (CHAR0(job->label.text, "isRichText") != 0) == (job->menu_mode == RB_FONT_MENU_TEMPORARY_RICH) &&
           native_range_equal(native_font_range_value(job->label.text, "selectedRange"), job->selected) &&
           native_range_equal(native_font_range_value(job->label.text, "rangeForUserCharacterAttributeChange"),
                              job->effective) && !g_alert_triggered;
}

static int native_range_dispatch_menu_item(Id app, Id item, Sel action)
{
    Id target = SEND0(item, "target");
    return ((signed char (__cdecl *)(Id, Sel, Sel, Id, Id))g_objc_send)(
        app, SEL("sendAction:to:from:"), action, target, item) != 0;
}

static int native_range_font_menu(RbFontRangeRun *job, HMODULE appkit, Id app, Id document)
{
    Class text_class = g_lookup("OTText"), manager_class = g_lookup("NSFontManager");
    Id format_menu, font_menu, italic, underline, manager;
    Sel italic_action = SEL("addFontTrait:"), underline_action = SEL("underline:"), font_action = SEL("changeFont:");
    char before[65], after[65];

    job->stage = "font_menu_selectors";
    if (!native_font_method(appkit, SEND0(app, "class"), "sendAction:to:from:", 0, 0x8e080u, "c20@0:4:8@12@16") ||
        !native_font_method(appkit, SEND0(app, "class"), "targetForAction:", 0, 0x8dbecu, "@12@0:4:8") ||
        !native_font_method(appkit, manager_class, "addFontTrait:", 0, 0xf0d54u, "v12@0:4@8") ||
        !native_font_method(appkit, text_class, "changeFont:", 0, 0x4839cu, "v12@0:4@8")) return 0;

    job->stage = "original_font_menu_items";
    format_menu = native_range_font_submenu(SEND0(app, "mainMenu"), "Format");
    font_menu = native_range_font_submenu(format_menu, "Font");
    if (!font_menu) return 0;
    italic = SEND1(font_menu, "itemWithTitle:", make_nsstring_ansi("Italic"));
    underline = SEND1(font_menu, "itemWithTitle:", make_nsstring_ansi("Underline"));
    manager = SEND0(manager_class, "sharedFontManager");
    if (!italic || !underline || !manager || native_range_menu_action(italic) != italic_action ||
        native_range_menu_action(underline) != underline_action || SEND0(italic, "target") != manager ||
        SEND0(underline, "target") || native_range_menu_action(manager) != font_action || !(INT0(italic, "tag") & 1))
        return 0;

    job->stage = "dispatch_original_italic";
    /* Dispatch the two exact menu items. Updating the whole menu would also validate Paste Font. */
    if (!native_range_menu_responder(app, job) || SEND1(app, "targetForAction:", font_action) != job->label.text ||
        !native_range_rtf_digest(job->label.text, job->selected, before)) return 0;
    job->italic_dispatched = native_range_dispatch_menu_item(app, italic, italic_action);
    if (!job->italic_dispatched || !native_range_menu_responder(app, job) ||
        !native_range_rtf_digest(job->label.text, job->selected, after) || !strcmp(before, after)) return 0;

    job->stage = "dispatch_original_underline";
    if (SEND1(app, "targetForAction:", underline_action) != job->label.text) return 0;
    job->underline_dispatched = native_range_dispatch_menu_item(app, underline, underline_action);
    return job->underline_dispatched && native_range_menu_responder(app, job) && CHAR0(document, "isDirty") &&
           native_range_rtf_digest(job->label.text, job->selected, before) && strcmp(before, after);
}

static void native_font_range_run(void *raw)
{
    RbFontRangeRun *job = raw;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll");
    Class text_class = g_lookup("OTText");
    Id app = get_controller(), nsapp = NULL, canvas, document = (Id)job->slot->doc_ptr;
    RbClipboardTextRange expected;
    unsigned flags = 0, length;
    job->stage = "worksheet_view";
    if (!g_fingerprinted || !g_bound || !observe_exact_class(app, g_lookup("OTController")) ||
        !CHAR0(app, "versionAllowsSaving") || CHAR0(document, "isDirty")) return;
    canvas = SEND0(document, "documentView");
    job->window = SEND0(document, "docWindow");
    if (!observe_exact_class(canvas, g_lookup("OTDocView")) || !job->window ||
        SEND0(canvas, "document") != document || SEND0(canvas, "window") != job->window) return;
    job->stage = "native_font_selectors";
    if (!native_font_method(appkit, text_class, "rangeForUserCharacterAttributeChange", 0, 0x57308u, "{?=II}8@0:4") ||
        !native_font_method(appkit, text_class, "selectedRange", 0, 0x57f34u, "{?=II}8@0:4") ||
        !native_font_method(appkit, text_class, "setSelectedRange:", 0, 0x57f94u, "v16@0:4{?=II}8") ||
        !native_font_method(appkit, text_class, "underline:", 0, 0x488b8u, "v12@0:4@8")) return;
    if (job->replace_rtf &&
        (!native_font_method(appkit, text_class, "replaceCharactersInRange:withRTF:", 0, 0x46ad8u,
                             "v20@0:4{?=II}8@16") ||
         !native_font_method(appkit, text_class, "didChangeText", 0, 0x570c0u, "v8@0:4"))) return;
    job->stage = "plain_original_label";
    if (!native_font_label(document, canvas, job->label_id, job->expected_text, &job->label, 1, &flags) ||
        !native_font_label_digest(&job->label, job->before)) return;
    length = UINT0(job->label.string, "length");
    if (job->requested.start >= length || job->requested.length >= length - job->requested.start) return;

    if (job->menu_mode) {
        job->stage = "font_menu_key_window";
        nsapp = SEND0(g_lookup("NSApplication"), "sharedApplication");
        if (!nsapp) return;
        if (SEND0(nsapp, "keyWindow") != job->window) {
            ensure_appkit_active();
            VOID1(job->window, "makeKeyAndOrderFront:", NULL);
        }
        if (SEND0(nsapp, "keyWindow") != job->window || SEND0(app, "currentDocView") != canvas) return;
        job->stage = "font_editor_flags";
        if (!native_font_method(appkit, text_class, "setRichText:", 0, 0x578a0u, "v9@0:4c8") ||
            !native_font_method(appkit, text_class, "importsGraphics", 0, 0x57940u, "c8@0:4") ||
            CHAR0(job->label.text, "importsGraphics")) return;
        job->mode_restored = 1;
    }

    job->stage = "native_text_responder";
    job->previous_responder = SEND0(job->window, "firstResponder");
    job->changed_responder = 1;
    if (!CHAR1(job->window, "makeFirstResponder:", job->label.text) ||
        SEND0(job->window, "firstResponder") != job->label.text) return;
    job->original = native_font_range_value(job->label.text, "selectedRange");
    if (job->original.start > length || job->original.length > length - job->original.start) return;
    expected.start = 0;
    expected.length = length;
    if (job->menu_mode == RB_FONT_MENU_TEMPORARY_RICH) {
        job->stage = "temporary_rich_text";
        if (!native_range_external_text(job, 0)) return;
        job->changed_mode = 1;
        job->mode_restored = 0;
        VOID_CHAR(job->label.text, "setRichText:", 1);
        if (!CHAR0(job->label.text, "isRichText") || CHAR0(job->label.text, "importsGraphics")) return;
        expected = job->requested;
    }
    job->stage = "native_selected_and_effective_ranges";
    job->changed_selection = 1;
    native_font_range_select(job->label.text, job->requested);
    job->selected = native_font_range_value(job->label.text, "selectedRange");
    job->effective = native_font_range_value(job->label.text, "rangeForUserCharacterAttributeChange");
    if (!native_range_equal(job->selected, job->requested) || !native_range_equal(job->effective, expected) ||
        g_alert_triggered) return;
    if (job->underline) {
        job->stage = "original_underline_action";
        VOID1(job->label.text, "underline:", NULL);
    } else if (job->replace_rtf) {
        job->stage = "original_rtf_content_method";
        if (!native_range_replace_rtf(job, document)) return;
    } else if (job->menu_mode && !native_range_font_menu(job, appkit, nsapp, document)) {
        return;
    }
    job->verified = !g_alert_triggered;
}

static void native_font_range_restore_mode(void *raw)
{
    RbFontRangeRun *job = raw;
    VOID_CHAR(job->label.text, "setRichText:", 0);
    job->mode_restored = !CHAR0(job->label.text, "isRichText") && !CHAR0(job->label.text, "importsGraphics");
}

static void native_font_range_finish(void *raw)
{
    RbFontRangeRun *job = raw;
    Id restored;
    if (job->changed_selection) {
        native_font_range_select(job->label.text, job->original);
        if (job->menu_mode)
            job->selection_restored = native_range_equal(native_font_range_value(job->label.text, "selectedRange"),
                                                         job->original);
    }
    if (job->changed_responder && CHAR1(job->window, "makeFirstResponder:", job->previous_responder)) {
        restored = SEND0(job->window, "firstResponder");
        job->restored = restored == job->previous_responder || (!job->previous_responder && restored == job->window);
    }
    if (!job->verified || !job->restored) return;
    job->stage = "native_label_readback";
    job->verified = 0;
    if (job->menu_mode && (!job->mode_restored || !job->selection_restored ||
                          CHAR0(job->label.text, "importsGraphics"))) return;
    if (job->replace_rtf || job->menu_mode == RB_FONT_MENU_TEMPORARY_RICH) {
        job->stage = "original_rtf_outside_range_readback";
        if (!native_range_external_text(job, 1)) return;
    }
    job->verified = CHAR1(SEND0(job->label.model, "string"), "isEqualToString:", job->label.string) &&
        !CHAR0(job->label.text, "isRichText") && !g_alert_triggered && native_font_label_digest(&job->label, job->after) &&
        ((!strcmp(job->before, job->after)) == !(job->underline || job->replace_rtf || job->menu_mode));
    if (job->verified) job->stage = "complete";
}

static int native_range_fixture_path(const WCHAR *path)
{
    const WCHAR *directory = wcsstr(path, L"\\evidence\\native-font-range-70-");
    const WCHAR *leaf = wcsrchr(path, L'\\');
    return directory && leaf && !_wcsicmp(leaf + 1, L"PrivateFontFixture.opentrack") &&
           wcschr(directory + _countof(L"\\evidence\\native-font-range-70-") - 1u, L'\\') == leaf &&
           live_plain_path(path, 1);
}

static void handle_native_worksheet_font_range(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *expected_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    char digest[65], code[64], message[192];
    int location, length, invoked, mode_finished = 1, finished, fixture_only;
    RbFontRangeRun job = {0};
    RbJsonBuf *out = &ctx->response;
    job.replace_rtf = action && !strcmp(action, "replace_rtf_range");
    job.underline = action && !strcmp(action, "underline");
    if (action && !strcmp(action, "font_menu_default")) job.menu_mode = RB_FONT_MENU_DEFAULT;
    if (action && !strcmp(action, "font_menu_rich_range")) job.menu_mode = RB_FONT_MENU_TEMPORARY_RICH;
    fixture_only = job.replace_rtf || job.menu_mode;
    if (g_observe_root[0] || !ctx->params || !action ||
        (!fixture_only && !job.underline && strcmp(action, "inspect")) ||
        ctx->params->count != 7u || !valid_sha256_text(expected_sha) ||
        !rb_json_as_int(rb_json_get(ctx->params, "label_id"), &job.label_id) || job.label_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "location"), &location) || location < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "length"), &length) || length < 1 ||
        !(job.expected_text = rb_json_as_string(rb_json_get(ctx->params, "label_text")))) {
        write_error_json(out, ctx->id_val, "INVALID_PARAMS", "Bind one free worksheet label and its proper character selection");
        return;
    }
    if (fixture_only &&
        (strcmp(expected_sha, g_native_range_fixture_sha) || job.label_id != 770 ||
         strcmp(job.expected_text, g_native_range_text) || location != 7 || length != 7)) {
        write_error_json(out, ctx->id_val, "INVALID_PARAMS", "Use the reviewed label and exact control fragment");
        return;
    }
    job.slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!job.slot) { write_error_json(out, ctx->id_val, code, message); return; }
    if ((fixture_only && !native_range_fixture_path(job.slot->source_path)) ||
        !live_regular_digest(job.slot->source_path, digest) || strcmp(digest, expected_sha)) {
        write_error_json(out, ctx->id_val, "FONT_WORKSHEET_SOURCE_CHANGED", "Expected the exact staged worksheet SHA-256");
        return;
    }
    job.requested.start = (unsigned)location;
    job.requested.length = (unsigned)length;
    invoked = rb_exception_invoke(native_font_range_run, &job, NULL);
    if (job.changed_mode) mode_finished = rb_exception_invoke(native_font_range_restore_mode, &job, NULL);
    finished = rb_exception_invoke(native_font_range_finish, &job, NULL);
    if (invoked != 1 || mode_finished != 1 || finished != 1 || !job.verified || !job.restored ||
        !live_regular_digest(job.slot->source_path, digest) || strcmp(digest, expected_sha)) {
        _snprintf_s(message, sizeof(message), _TRUNCATE, "stage=%s selected=%u,%u effective=%u,%u restored=%d",
                    job.stage, job.selected.start, job.selected.length, job.effective.start, job.effective.length, job.restored);
        write_error_json(out, ctx->id_val, "NATIVE_FONT_RANGE_UNVERIFIED", message);
        return;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "editor_rich_text", 0); rb_jbuf_bool(out, job.menu_mode == RB_FONT_MENU_TEMPORARY_RICH);
    rb_jbuf_key(out, "selected_location", 1); rb_jbuf_uint(out, job.selected.start);
    rb_jbuf_key(out, "selected_length", 1); rb_jbuf_uint(out, job.selected.length);
    rb_jbuf_key(out, "effective_location", 1); rb_jbuf_uint(out, job.effective.start);
    rb_jbuf_key(out, "effective_length", 1); rb_jbuf_uint(out, job.effective.length);
    rb_jbuf_key(out, "source_sha256", 1); rb_jbuf_str(out, expected_sha);
    rb_jbuf_key(out, "rtf_before_sha256", 1); rb_jbuf_str(out, job.before);
    rb_jbuf_key(out, "rtf_after_sha256", 1); rb_jbuf_str(out, job.after);
    rb_jbuf_key(out, "responder_restored", 1); rb_jbuf_bool(out, job.restored);
    rb_jbuf_key(out, "underline_invoked", 1); rb_jbuf_bool(out, job.underline || job.underline_dispatched);
    if (job.menu_mode) {
        rb_jbuf_key(out, "menu_dispatch", 1); rb_jbuf_str(out, "sendAction:to:from:");
        rb_jbuf_key(out, "italic_menu_action", 1); rb_jbuf_str(out, "addFontTrait:");
        rb_jbuf_key(out, "underline_menu_action", 1); rb_jbuf_str(out, "underline:");
        rb_jbuf_key(out, "editor_mode_restored", 1); rb_jbuf_bool(out, job.mode_restored);
        rb_jbuf_key(out, "selection_restored", 1); rb_jbuf_bool(out, job.selection_restored);
    }
    if (job.replace_rtf) {
        rb_jbuf_key(out, "replacement_method", 1); rb_jbuf_str(out, "replaceCharactersInRange:withRTF:");
        rb_jbuf_key(out, "applied_location", 1); rb_jbuf_uint(out, job.selected.start);
        rb_jbuf_key(out, "applied_length", 1); rb_jbuf_uint(out, job.selected.length);
    }
    if (job.replace_rtf || job.menu_mode == RB_FONT_MENU_TEMPORARY_RICH) {
        rb_jbuf_key(out, "outside_rtf_unchanged", 1); rb_jbuf_bool(out, 1);
        rb_jbuf_key(out, "prefix_rtf_sha256", 1); rb_jbuf_str(out, job.prefix);
        rb_jbuf_key(out, "suffix_rtf_sha256", 1); rb_jbuf_str(out, job.suffix);
    }
    end_ok_json(out);
}
