/* Observe the two original PULS panels in the dedicated isolated launch. */
typedef struct {
    Id settings, control;
    int settings_visible, control_visible;
} RbPulsPanels;

typedef struct {
    int window_number, hostname_present, server_port, remote_port, use_puls, keep_connection, start_enabled;
    int course_id_present;
    float timeout_s, speed_kmh;
    char title[128], server_status[128];
} RbPulsPanelReadback;

static Id g_puls_owned_panel;

static int puls_panel_kind(Id obj, const char *name)
{
    Class cls = g_lookup(name);
    return obj && cls && CHAR1(obj, "isKindOfClass:", cls);
}

static const Ivar *puls_panel_ivar(const char *name, int offset, const char *types)
{
    Class cls = g_lookup("OTPSMController");
    const Ivar *ivar = cls ? g_get_ivar(cls, name) : NULL;
    return ivar && ivar->offset == offset && ivar->types && !strcmp(ivar->types, types) ? ivar : NULL;
}

static Id puls_panel_outlet(Id partner, const char *name, int offset)
{
    const Ivar *ivar = puls_panel_ivar(name, offset, "@");
    Id obj = NULL;
    if (ivar) memcpy(&obj, (const BYTE *)partner + ivar->offset, sizeof(obj));
    return obj;
}

static Sel puls_panel_action(Id item)
{
    return ((Sel (__cdecl *)(Id, Sel))g_objc_send)(item, SEL("action"));
}

static int puls_panel_guard(Id controller, Id app, Id partner)
{
    Class controller_class = g_lookup("OTController"), partner_class = g_lookup("OTPSMController");
    Class app_class = g_lookup("NSApplication");
    const Ivar *running = app_class ? g_get_ivar(app_class, "_running") : NULL;
    const Ivar *host = puls_panel_ivar("pulsHostName", 300, "@\"NSString\"");
    const Ivar *keep = puls_panel_ivar("psmKeepConnection", 412, "c");
    Id simulation, hostname = NULL;
    unsigned char keep_connection;
    short level;

    if (!g_puls_inspection || !g_fingerprinted || g_observe_root[0] || g_alert_triggered ||
        !observe_exact_class(controller, controller_class) || !observe_exact_class(partner, partner_class) ||
        !puls_panel_kind(app, "NSApplication") || SEND0(app, "delegate") != controller ||
        !running || !running->types || strcmp(running->types, "s") || running->offset != 0x32 || !host || !keep ||
        !protim_method(controller_class, "psmController", "@8@0:4", 0x422598u) ||
        !protim_method(controller_class, "isPULSVersion", "c8@0:4", 0x41e578u) ||
        !protim_method(controller_class, "serverIsRunning", "c8@0:4", 0x41d2f8u) ||
        !protim_method(partner_class, "pulsUsePuls", "c8@0:4", 0x5948f4u)) return 0;
    memcpy(&level, (const BYTE *)app + running->offset, sizeof(level));
    memcpy(&hostname, (const BYTE *)partner + host->offset, sizeof(hostname));
    memcpy(&keep_connection, (const BYTE *)partner + keep->offset, sizeof(keep_connection));
    if (level != 1 || SEND0(controller, "psmController") != partner || !CHAR0(controller, "isLicensed") ||
        !CHAR0(controller, "isPULSVersion") || CHAR0(controller, "scriptInitOrScriptMode") ||
        CHAR0(controller, "serverIsRunning") || CHAR0(partner, "pulsUsePuls") || keep_connection ||
        !puls_panel_kind(hostname, "NSString") || !CHAR1(hostname, "isEqualToString:", make_nsstring_ansi("127.0.0.1"))) return 0;
    simulation = active_simulation();
    return !simulation || (observe_exact_class(simulation, g_lookup("OTSim")) &&
            protim_method(g_lookup("OTSim"), "isRunning", "c8@0:4", 0x5fa5fcu) &&
            !CHAR0(simulation, "isRunning"));
}

static int puls_panel_windows(Id partner, RbPulsPanels *panels)
{
    if (!puls_panel_ivar("pulsControllerPanel", 12, "@") || !puls_panel_ivar("pulsControlPanel", 596, "@")) return 0;
    panels->settings = puls_panel_outlet(partner, "pulsControllerPanel", 12);
    panels->control = puls_panel_outlet(partner, "pulsControlPanel", 596);
    if ((panels->settings && !puls_panel_kind(panels->settings, "NSWindow")) ||
        (panels->control && !puls_panel_kind(panels->control, "NSWindow")) ||
        (panels->settings && panels->settings == panels->control)) return 0;
    panels->settings_visible = panels->settings && CHAR0(panels->settings, "isVisible");
    panels->control_visible = panels->control && CHAR0(panels->control, "isVisible");
    return !(panels->settings_visible && panels->control_visible);
}

static Id puls_panel_control(Id partner, Id panel, const char *name, int offset, const char *class_name)
{
    Id control = puls_panel_outlet(partner, name, offset);
    return puls_panel_kind(control, class_name) && SEND0(control, "window") == panel ? control : NULL;
}

static int puls_panel_read(Id partner, Id panel, int settings, RbPulsPanelReadback *data)
{
    data->window_number = INT0(panel, "windowNumber");
    read_nsstring_utf8(SEND0(panel, "title"), data->title, sizeof(data->title));
    if (data->window_number <= 0 || !data->title[0]) return 0;
    if (settings) {
        Id host = puls_panel_control(partner, panel, "pulsHostNameCell", 72, "NSTextField");
        Id remote_port = puls_panel_control(partner, panel, "pulsPortCell", 68, "NSTextField");
        Id server_port = puls_panel_control(partner, panel, "pulsServerPortCell", 28, "NSTextField");
        Id timeout = puls_panel_control(partner, panel, "pulsTimeoutCell", 52, "NSTextField");
        Id status = puls_panel_control(partner, panel, "pulsServerStatusTextCell", 180, "NSTextField");
        Id start = puls_panel_control(partner, panel, "pulsServerStatusButton", 188, "NSButton");
        Id use_puls = puls_panel_control(partner, panel, "pulsUsePulsSwitch", 212, "NSButton");
        Id keep = puls_panel_control(partner, panel, "pulsKeepConnectionSwitch", 232, "NSButton");
        Id host_text;
        if (!host || !remote_port || !server_port || !timeout || !status || !start || !use_puls || !keep ||
            SEND0(start, "target") != partner || puls_panel_action(start) != SEL("pulsServerStatusStartPressed:") ||
            SEND0(use_puls, "target") != partner || puls_panel_action(use_puls) != SEL("pulsUsePulsSwitchChanged:") ||
            SEND0(keep, "target") != partner || puls_panel_action(keep) != SEL("pulsKeepConnectionSwitchChanged:")) return 0;
        host_text = SEND0(host, "stringValue");
        data->hostname_present = puls_panel_kind(host_text, "NSString") && UINT0(host_text, "length") != 0;
        data->server_port = INT0(server_port, "intValue");
        data->remote_port = INT0(remote_port, "intValue");
        data->timeout_s = FLOAT0(timeout, "floatValue");
        data->use_puls = INT0(use_puls, "state") != 0;
        data->keep_connection = INT0(keep, "state") != 0;
        data->start_enabled = CHAR0(start, "isEnabled") != 0;
        read_nsstring_utf8(SEND0(status, "stringValue"), data->server_status, sizeof(data->server_status));
        return data->hostname_present && CHAR1(host_text, "isEqualToString:", make_nsstring_ansi("127.0.0.1")) &&
            !data->use_puls && !data->keep_connection && isfinite(data->timeout_s);
    } else {
        Id course = puls_panel_control(partner, panel, "pulsControlCourseIDCell", 600, "NSTextField");
        Id speed = puls_panel_control(partner, panel, "pulsControlSpeedCell", 604, "NSTextField");
        Id course_text;
        if (!course || !speed) return 0;
        course_text = SEND0(course, "stringValue");
        data->course_id_present = puls_panel_kind(course_text, "NSString") && UINT0(course_text, "length") != 0;
        data->speed_kmh = FLOAT0(speed, "floatValue");
        return isfinite(data->speed_kmh);
    }
}

static const char *puls_panel_dispatch(Id app, Id controller, int settings)
{
    Id principal = SEND0(app, "mainMenu"), info, menu, item, target;
    const char *title = settings ? "PULS Settings" : "PULS Control";
    const char *selector = settings ? "pulsController:" : "pulsControl:";
    Sel action = SEL(selector);
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll");
    if (!appkit || !native_range_is_menu(principal) ||
        !native_font_method(appkit, SEND0(app, "class"), "sendAction:to:from:", 0, 0x8e080u, "c20@0:4:8@12@16") ||
        !native_font_method(appkit, SEND0(app, "class"), "targetForAction:", 0, 0x8dbecu, "@12@0:4:8") ||
        !protim_method(g_lookup("OTController"), selector, "v12@0:4@8", settings ? 0x41d20cu : 0x435e2cu) ||
        !protim_method(g_lookup("OTPSMController"), selector, "v12@0:4@8", settings ? 0x582844u : 0x594448u))
        return "The original PULS menu action contract did not verify";
    info = SEND1(principal, "itemWithTitle:", make_nsstring_ansi("Info"));
    if (!puls_panel_kind(info, "NSMenuItem") || puls_panel_action(info) != SEL("submenuAction:"))
        return "The original Info submenu item did not verify";
    menu = SEND0(info, "target");
    if (!native_range_is_menu(menu)) return "The original Info submenu did not verify";
    item = SEND1(menu, "itemWithTitle:", make_nsstring_ansi(title));
    if (!puls_panel_kind(item, "NSMenuItem") || puls_panel_action(item) != action)
        return "The original PULS item or selector did not verify";
    if (!CHAR0(item, "isEnabled")) return "The original PULS item was disabled";
    target = SEND0(item, "target");
    if (target ? target != controller : SEND1(app, "targetForAction:", action) != controller)
        return "The original PULS menu target did not verify";
    return native_range_dispatch_menu_item(app, item, action) ? NULL : "The original PULS menu dispatch returned false";
}

static void handle_native_puls_panels(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    Id controller, partner, app, panel;
    RbPulsPanels panels = {0};
    RbPulsPanelReadback data = {0};
    int opening, settings, closing, dispatched = 0;
    const char *failure = "The original PULS panel outlets or visibility did not verify";
    RbJsonBuf *out = &ctx->response;

    if (!ctx->params || ctx->params->type != RB_JSON_OBJECT || ctx->params->count != 1u || !action ||
        (strcmp(action, "settings") && strcmp(action, "control") && strcmp(action, "inspect") && strcmp(action, "close"))) {
        write_error_json(out, ctx->id_val, "INVALID_PARAMS", "Use one PULS panel action: settings, control, inspect or close");
        return;
    }
    settings = !strcmp(action, "settings");
    opening = settings || !strcmp(action, "control");
    closing = !strcmp(action, "close");
    controller = get_controller();
    app = SEND0(g_lookup("NSApplication"), "sharedApplication");
    partner = observe_exact_class(controller, g_lookup("OTController")) &&
        protim_method(g_lookup("OTController"), "psmController", "@8@0:4", 0x422598u) ?
        SEND0(controller, "psmController") : NULL;
    if (!puls_panel_guard(controller, app, partner)) {
        write_error_json(out, ctx->id_val, "NATIVE_PULS_PANEL_GUARD",
                         "PULS panel inspection requires the licensed isolated PULS editor, loopback and disabled partner and simulation");
        return;
    }
    if (!puls_panel_windows(partner, &panels)) goto panel_error;
    panel = panels.settings_visible ? panels.settings : panels.control_visible ? panels.control : NULL;
    if (g_puls_owned_panel != panel) g_puls_owned_panel = NULL;
    if (opening) {
        if (panel) goto panel_state;
        failure = puls_panel_dispatch(app, controller, settings);
        if (failure) goto panel_error;
        dispatched = 1;
        failure = "The selected original PULS panel did not become visible";
        if (!puls_panel_windows(partner, &panels)) goto panel_error;
        panel = settings ? panels.settings : panels.control;
        if (panel && (settings ? panels.settings_visible : panels.control_visible)) g_puls_owned_panel = panel;
        if (!g_puls_owned_panel) goto panel_error;
        failure = "The isolated PULS state changed after opening the panel";
        if (!puls_panel_guard(controller, app, partner)) goto panel_error;
    } else if (closing && panel) {
        if (g_puls_owned_panel != panel) goto panel_state;
        failure = "Closing the owned PULS panel did not verify";
        VOID1(panel, "orderOut:", NULL);
        if (!puls_panel_windows(partner, &panels) || panels.settings_visible || panels.control_visible ||
            !puls_panel_guard(controller, app, partner)) goto panel_error;
        g_puls_owned_panel = NULL;
        panel = NULL;
    }
    failure = "The original PULS panel controls did not verify";
    if (panel && !puls_panel_read(partner, panel, panels.settings_visible, &data)) goto panel_error;

    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, opening ? "opened" : closing ? "closed" : "observed");
    rb_jbuf_key(out, "action", 1); rb_jbuf_str(out, action);
    rb_jbuf_key(out, "process_id", 1); rb_jbuf_uint(out, (unsigned)GetCurrentProcessId());
    rb_jbuf_key(out, "licensed", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "puls_mode", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "puls_use_puls", 1); rb_jbuf_bool(out, 0);
    rb_jbuf_key(out, "simulation_is_running", 1); rb_jbuf_bool(out, 0);
    rb_jbuf_key(out, "server_is_running", 1); rb_jbuf_bool(out, 0);
    rb_jbuf_key(out, "settings_visible", 1); rb_jbuf_bool(out, panels.settings_visible);
    rb_jbuf_key(out, "control_visible", 1); rb_jbuf_bool(out, panels.control_visible);
    rb_jbuf_key(out, "active_panel", 1); rb_jbuf_str(out, panels.settings_visible ? "settings" : panels.control_visible ? "control" : "none");
    rb_jbuf_key(out, "owned_panel", 1); rb_jbuf_bool(out, panel && panel == g_puls_owned_panel);
    rb_jbuf_key(out, "menu_dispatch_verified", 1); rb_jbuf_bool(out, dispatched);
    rb_jbuf_key(out, "window_number", 1);
    if (panel) rb_jbuf_int(out, data.window_number); else rb_jbuf_null(out);
    rb_jbuf_key(out, "panel_title", 1);
    if (panel) rb_jbuf_str(out, data.title); else rb_jbuf_null(out);
    rb_jbuf_key(out, "controls", 1);
    if (panels.settings_visible) {
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "hostname_present", 0); rb_jbuf_bool(out, data.hostname_present);
        rb_jbuf_key(out, "remote_port", 1); rb_jbuf_int(out, data.remote_port);
        rb_jbuf_key(out, "server_port", 1); rb_jbuf_int(out, data.server_port);
        rb_jbuf_key(out, "timeout_s", 1); rb_jbuf_double(out, data.timeout_s);
        rb_jbuf_key(out, "use_puls_checked", 1); rb_jbuf_bool(out, data.use_puls);
        rb_jbuf_key(out, "keep_connection_checked", 1); rb_jbuf_bool(out, data.keep_connection);
        rb_jbuf_key(out, "server_start_enabled", 1); rb_jbuf_bool(out, data.start_enabled);
        rb_jbuf_key(out, "server_status", 1); rb_jbuf_str(out, data.server_status);
        rb_jbuf_char(out, '}');
    } else if (panels.control_visible) {
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "course_id_present", 0); rb_jbuf_bool(out, data.course_id_present);
        rb_jbuf_key(out, "speed_kmh", 1); rb_jbuf_double(out, data.speed_kmh);
        rb_jbuf_char(out, '}');
    } else rb_jbuf_null(out);
    end_ok_json(out);
    return;

panel_state:
    write_error_json(out, ctx->id_val, "NATIVE_PULS_PANEL_STATE", "Only one original PULS panel may be open, and close requires the owned panel");
    return;
panel_error:
    if (opening && g_puls_owned_panel && puls_panel_guard(controller, app, partner)) {
        VOID1(g_puls_owned_panel, "orderOut:", NULL);
        g_puls_owned_panel = NULL;
    }
    write_error_json(out, ctx->id_val, "NATIVE_PULS_PANEL_UNVERIFIED", failure);
}
