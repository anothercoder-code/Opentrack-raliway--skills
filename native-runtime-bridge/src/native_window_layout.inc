/* Fixed window actions from the original OpenTrack Windows menu. */
#define RB_WINDOW_LAYOUT_MAX 256u

typedef struct {
    Id window, document;
    RbWorksheetCanvasRect frame;
    const char *family;
    int number, previous_number, visible, minimized, dirty;
} RbWindowLayoutRow;

static int window_layout_snapshot(Id app, RbWindowLayoutRow rows[RB_WINDOW_LAYOUT_MAX],
                                  unsigned *used, int *key)
{
    Id windows = SEND0(app, "windows"), key_window = SEND0(app, "keyWindow");
    unsigned n = UINT0(windows, "count"), i;
    if (!windows || n > RB_WINDOW_LAYOUT_MAX) return 0;
    *used = n;
    *key = key_window ? INT0(key_window, "windowNumber") : 0;
    for (i = 0; i < n; ++i) {
        RbWindowLayoutRow *row = &rows[i];
        Id delegate;
        ULONG_PTR out = (ULONG_PTR)&row->frame;
        row->window = AT(windows, i);
        if (!row->window || (out & 0x80000000u)) return 0;
        delegate = SEND0(row->window, "delegate");
        row->number = INT0(row->window, "windowNumber");
        row->previous_number = 0;
        row->visible = CHAR0(row->window, "isVisible") != 0;
        row->minimized = CHAR0(row->window, "isMiniaturized") != 0;
        row->dirty = -1;
        if (observe_exact_class(delegate, g_lookup("OTDocView"))) {
            row->family = "worksheet";
            row->document = SEND0(delegate, "document");
        } else if (observe_exact_class(delegate, g_lookup("OTEngineDocView"))) {
            row->family = "depot";
            row->document = SEND0(delegate, "document");
        } else if (observe_exact_class(delegate, g_lookup("OTCorridorDocument"))) {
            row->family = "corridor";
            row->document = delegate;
        } else if (observe_exact_class(delegate, g_lookup("OTSimDocument"))) {
            row->family = "simulation_results";
            row->document = delegate;
        } else {
            row->family = "panel_or_other";
            row->document = NULL;
        }
        if (row->document) row->dirty = CHAR0(row->window, "isDocumentEdited") != 0;
        ((void (__cdecl *)(ULONG_PTR, Id, Sel))g_objc_send)(out | 0x80000000u, row->window, SEL("frame"));
        if (!isfinite(row->frame.x) || !isfinite(row->frame.y) ||
            !isfinite(row->frame.width) || !isfinite(row->frame.height)) return 0;
    }
    return 1;
}

static const RbWindowLayoutRow *window_layout_find(const RbWindowLayoutRow *rows, unsigned n, int number)
{
    const RbWindowLayoutRow *result = NULL;
    unsigned i;
    if (number <= 0) return NULL;
    for (i = 0; i < n; ++i) {
        if (rows[i].number != number) continue;
        if (result) return NULL;
        result = &rows[i];
    }
    return result;
}

static RbWindowLayoutRow *window_layout_find_same(RbWindowLayoutRow *rows, unsigned n, Id window)
{
    unsigned i;
    for (i = 0; i < n; ++i) if (rows[i].window == window) return &rows[i];
    return NULL;
}

static void window_layout_write(RbJsonBuf *out, const RbWindowLayoutRow *rows, unsigned count)
{
    unsigned i;
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        const RbWindowLayoutRow *row = &rows[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "window_number", 0); rb_jbuf_int(out, row->number);
        if (row->previous_number > 0) {
            rb_jbuf_key(out, "previous_window_number", 1); rb_jbuf_int(out, row->previous_number);
        }
        rb_jbuf_key(out, "family", 1); rb_jbuf_str(out, row->family);
        rb_jbuf_key(out, "visible", 1); rb_jbuf_bool(out, row->visible);
        rb_jbuf_key(out, "minimized", 1); rb_jbuf_bool(out, row->minimized);
        rb_jbuf_key(out, "dirty", 1);
        if (row->dirty < 0) rb_jbuf_null(out); else rb_jbuf_bool(out, row->dirty);
        rb_jbuf_key(out, "frame", 1); rb_jbuf_char(out, '[');
        rb_jbuf_double(out, row->frame.x); rb_jbuf_char(out, ',');
        rb_jbuf_double(out, row->frame.y); rb_jbuf_char(out, ',');
        rb_jbuf_double(out, row->frame.width); rb_jbuf_char(out, ',');
        rb_jbuf_double(out, row->frame.height); rb_jbuf_char(out, ']');
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void handle_native_window_layout(RbExecCtx *ctx)
{
    static const struct { const char *name, *selector; int bind_key; } stock[] = {
        {"center_current", "catchWindow:", 1}, {"center_documents", "catchAllWindows:", 0},
        {"center_panels", "catchAllPanels:", 0}, {"minimize_current", "miniaturizeWindow:", 1},
        {"minimize_worksheets", "miniaturizeAllInfrastructureWindows:", 0},
        {"minimize_diagrams", "miniaturizeAllTrainDiagramWindows:", 0},
        {"minimize_documents", "miniaturizeAllWindows:", 0}
    };
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *selected = rb_json_get(ctx->params, "window_numbers");
    const RbJsonValue *request_key = rb_json_get(ctx->params, "expected_key_window_number");
    RbWindowLayoutRow before[RB_WINDOW_LAYOUT_MAX], after[RB_WINDOW_LAYOUT_MAX];
    Id app = SEND0(g_lookup("NSApplication"), "sharedApplication"), controller = get_controller();
    const RbWindowLayoutRow *targets[RB_WINDOW_LAYOUT_MAX];
    const char *selector = NULL;
    unsigned i, j, n, after_n, target_count = 0;
    int expected_key = 0, before_key, after_key, bind_key = 0, bring, minimize, arrange, inspect;
    if (!ctx->params || !action || ctx->params->count != (unsigned)(1 + !!selected + !!request_key))
        goto invalid;
    inspect = !strcmp(action, "inspect");
    bring = !strcmp(action, "bring_to_front");
    minimize = !strcmp(action, "minimize_selected");
    arrange = !strcmp(action, "arrange_in_front");
    if (!inspect && !bring && !minimize && !arrange) {
        for (i = 0; i < _countof(stock); ++i) {
            if (!strcmp(stock[i].name, action)) {
                selector = stock[i].selector;
                bind_key = stock[i].bind_key;
                break;
            }
        }
        if (!selector) goto invalid;
    }
    if (bind_key != (request_key != NULL) ||
        (request_key && (!rb_json_as_int(request_key, &expected_key) || expected_key <= 0)) ||
        ((bring || minimize) != (selected != NULL)) ||
        (selected && (selected->type != RB_JSON_ARRAY || !selected->count || selected->count > RB_WINDOW_LAYOUT_MAX ||
                      (bring && selected->count != 1u)))) goto invalid;
    if (!app || !controller || !window_layout_snapshot(app, before, &n, &before_key)) goto mismatch;
    if (bind_key && before_key != expected_key) goto mismatch;
    if (selected) {
        for (i = 0; i < selected->count; ++i) {
            int number;
            if (!rb_json_as_int(selected->items[i], &number) ||
                !(targets[i] = window_layout_find(before, n, number)) ||
                (minimize && (!targets[i]->document || !strcmp(targets[i]->family, "simulation_results")))) goto mismatch;
            for (j = 0; j < i; ++j) if (targets[i] == targets[j]) goto invalid;
        }
        target_count = selected->count;
    }
    if (selector) {
        VOID1(controller, selector, NULL);
    } else if (arrange) {
        if (!CHAR1(app, "respondsToSelector:", SEL("arrangeInFront:"))) goto mismatch;
        VOID1(app, "arrangeInFront:", NULL);
    } else if (bring) {
        Id window = targets[0]->window;
        if (targets[0]->minimized) VOID1(window, "deminiaturize:", NULL);
        VOID1(window, "makeKeyAndOrderFront:", NULL);
    } else if (minimize) {
        for (i = 0; i < target_count; ++i) {
            if (!targets[i]->minimized) VOID1(controller, "miniaturizeTheWindow:", targets[i]->window);
        }
    }

    if (!window_layout_snapshot(app, after, &after_n, &after_key)) goto mismatch;
    for (i = 0; i < n; ++i) {
        RbWindowLayoutRow *reopened;
        if (before[i].number <= 0) continue;
        reopened = window_layout_find_same(after, after_n, before[i].window);
        if (reopened && reopened->number != before[i].number) reopened->previous_number = before[i].number;
        if (!before[i].document) continue;
        if (!reopened || reopened->document != before[i].document ||
            reopened->dirty != before[i].dirty) goto mismatch;
        if ((!strcmp(action, "minimize_worksheets") && !strcmp(before[i].family, "worksheet")) ||
            (!strcmp(action, "minimize_diagrams") && !strcmp(before[i].family, "corridor")) ||
            (!strcmp(action, "minimize_documents") && strcmp(before[i].family, "simulation_results"))) {
            if (!reopened->minimized) goto mismatch;
        }
    }
    if (!strcmp(action, "minimize_current")) {
        const RbWindowLayoutRow *target = window_layout_find(before, n, before_key);
        const RbWindowLayoutRow *updated = target ? window_layout_find_same(after, after_n, target->window) : NULL;
        if (!updated || !updated->minimized) goto mismatch;
    }
    if (bring) {
        const RbWindowLayoutRow *updated = window_layout_find_same(after, after_n, targets[0]->window);
        if (!updated || after_key <= 0 || after_key != updated->number || updated->minimized) goto mismatch;
    }
    if (minimize) {
        for (i = 0; i < target_count; ++i) {
            const RbWindowLayoutRow *updated = window_layout_find_same(after, after_n, targets[i]->window);
            if (!updated || !updated->minimized) goto mismatch;
        }
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "key_window_number_before", 1); rb_jbuf_int(&ctx->response, before_key);
    rb_jbuf_key(&ctx->response, "key_window_number_after", 1); rb_jbuf_int(&ctx->response, after_key);
    rb_jbuf_key(&ctx->response, "before", 1); window_layout_write(&ctx->response, before, n);
    rb_jbuf_key(&ctx->response, "after", 1); window_layout_write(&ctx->response, after, after_n);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Specify one fixed original window operation and any required window numbers");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_WINDOW_LAYOUT_UNVERIFIED",
                     "The native window set, selected focus, or expected document identity could not be verified");
}

