/* Deliver one reviewed gesture through the owned plot's AppKit queue. */
static int corridor_plot_point(const RbJsonValue *params, const char *name, RbAppKitPoint *point)
{
    const RbJsonValue *values = rb_json_get(params, name);
    double x, y;
    if (!values || values->type != RB_JSON_ARRAY || values->count != 2u ||
        !rb_json_as_double(values->items[0], &x) || !rb_json_as_double(values->items[1], &y) ||
        !isfinite(x) || !isfinite(y) || x < 0.0 || y < 0.0 || x > 20000.0 || y > 20000.0) return 0;
    point->x = (float)x;
    point->y = (float)y;
    return 1;
}

static Id corridor_plot_event(Id plot, int window_number, int type, RbAppKitPoint point)
{
    const char *selector = "mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:";
    Class event_class = g_lookup("NSEvent");
    RbWorksheetCanvasRect native = {0}, local = {point.x, point.y, 0.0f, 0.0f};
    ULONG_PTR result = (ULONG_PTR)&native;
    RbAppKitPoint window_point;
    if (!event_class || (result & 0x80000000u) || !g_get_class_method(event_class, SEL(selector))) return NULL;
    ((void (__cdecl *)(ULONG_PTR, Id, Sel, RbWorksheetCanvasRect, Id))g_objc_send)(
        result | 0x80000000u, plot, SEL("convertRect:toView:"), local, NULL);
    if (!isfinite(native.x) || !isfinite(native.y)) return NULL;
    window_point.x = native.x;
    window_point.y = native.y;
    return ((Id (__cdecl *)(Id, Sel, int, RbAppKitPoint, unsigned, double, int, Id, int, int, float))g_objc_send)(
        event_class, SEL(selector), type, window_point, 0u, (double)GetTickCount64() / 1000.0,
        window_number, NULL, 0, 1, type == 2 ? 0.0f : 1.0f);
}

static void corridor_plot_post(Id application, Id event)
{
    ((void (__cdecl *)(Id, Sel, Id, signed char))g_objc_send)(application, SEL("postEvent:atStart:"), event, 1);
}

static void corridor_plot_gesture(RbExecCtx *ctx, Id document, Id window, const WCHAR *source, const char *sha)
{
    const char *course = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    Id app = SEND0(g_lookup("NSApplication"), "sharedApplication");
    Id doc_view = corridor_display_picture_view(document), plot = NULL, wanted, select, down, drag, up;
    RbAppKitPoint pick, start, end;
    int number;
    char digest[65], course_ansi[RB_MAX_NAME_LEN + 1];
    if (ctx->params->count != 7u || !course || !*course || !utf8_to_ansi_text(course, course_ansi, sizeof(course_ansi)) ||
        !corridor_plot_point(ctx->params, "select_point", &pick) ||
        !corridor_plot_point(ctx->params, "start_point", &start) ||
        !corridor_plot_point(ctx->params, "end_point", &end) ||
        (start.x == end.x) == (start.y == end.y) ||
        fabsf(start.x - end.x) + fabsf(start.y - end.y) > 500.0f) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Bind a course and three finite plot coordinates for one axis drag");
        return;
    }
    if (!app || !doc_view || !g_get_method(g_lookup("OTCorridorDocView"), SEL("plotView")) ||
        !CHAR0(get_controller(), "versionAllowsSaving") || CHAR0(window, "isMiniaturized") ||
        !CHAR0(document, "showPlannedTimetable")) goto unbound;
    plot = SEND0(doc_view, "plotView");
    wanted = make_nsstring_ansi(course_ansi);
    number = INT0(window, "windowNumber");
    if (!wanted || !observe_exact_class(plot, g_lookup("OTCorridorPlotView")) || number <= 0 ||
        SEND0(plot, "window") != window || SEND0(plot, "selectedTrain")) goto unbound;

    select = corridor_plot_event(plot, number, 1, pick);
    down = corridor_plot_event(plot, number, 1, start);
    drag = corridor_plot_event(plot, number, 6, end);
    up = corridor_plot_event(plot, number, 2, end);
    if (!select || !down || !drag || !up || INT0(drag, "type") != 6 || INT0(up, "type") != 2 ||
        INT0(select, "windowNumber") != number || INT0(down, "windowNumber") != number ||
        INT0(drag, "windowNumber") != number || INT0(up, "windowNumber") != number) goto unbound;
    ensure_appkit_active();
    VOID1(plot, "mouseDown:", select);
    if (!CHAR1(SEND0(plot, "selectedTrain"), "isEqualToString:", wanted)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_CORRIDOR_GESTURE_MISSED", "The original click did not select the reviewed course");
        return;
    }

    corridor_plot_post(app, up);
    corridor_plot_post(app, drag);
    VOID1(plot, "mouseDown:", down);
    if (g_alert_triggered || !live_regular_digest(source, digest) || strcmp(digest, sha)) goto unbound;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "course_id", 0); rb_jbuf_str(&ctx->response, course);
    rb_jbuf_key(&ctx->response, "window_number", 1); rb_jbuf_int(&ctx->response, number);
    rb_jbuf_key(&ctx->response, "native_gesture_returned", 1); rb_jbuf_bool(&ctx->response, 1);
    end_ok_json(&ctx->response);
    return;

unbound:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_CORRIDOR_GESTURE_UNBOUND", "Select a fresh owned original planned diagram with matching source");
}
