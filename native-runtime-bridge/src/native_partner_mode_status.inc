#include "native_psm_memory_response.inc"
#include "native_psm_loopback_response.inc"

/* Observe fixed status getters in the authorized stock process. */
static void handle_native_partner_mode_status(RbExecCtx *ctx)
{
    const RbJsonValue *check = rb_json_get(ctx->params, "check_rtse_otd_startup");
    const RbJsonValue *probe = rb_json_get(ctx->params, "probe_psm_memory");
    const RbJsonValue *loopback = rb_json_get(ctx->params, "probe_psm_loopback");
    Id app, partner;
    Class app_class = g_lookup("OTController"), partner_class;
    int has_partner, check_startup = 0, startup_entitled = 0, probe_memory = 0, probe_loopback = 0;
    const char *partner_state;
    RbJsonBuf *out = &ctx->response;

    if (!ctx->params || ctx->params->type != RB_JSON_OBJECT ||
        ctx->params->count != (size_t)((check != NULL) + (probe != NULL) + (loopback != NULL)) ||
        ctx->params->count > 1u ||
        (check && !rb_json_as_bool(check, &check_startup)) ||
        (probe && (!rb_json_as_bool(probe, &probe_memory) || !probe_memory)) ||
        (loopback && (!rb_json_as_bool(loopback, &probe_loopback) || !probe_loopback))) {
        write_error_json(out, ctx->id_val, "INVALID_PARAMS", "Use an empty request or exactly one fixed boolean partner diagnostic");
        return;
    }
    app = get_controller();
    if (!observe_exact_class(app, app_class)) {
        write_error_json(out, ctx->id_val, "NATIVE_PARTNER_MODE_UNAVAILABLE",
                         "The owned original OpenTrack application controller was not found");
        return;
    }
    if (!CHAR0(app, "isLicensed")) {
        write_error_json(out, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "Local partner status requires the licensed original OpenTrack process");
        return;
    }
    if (probe_memory) {
        handle_native_psm_memory_response(ctx, app);
        return;
    }
    if (probe_loopback) {
        handle_native_psm_loopback_response(ctx, app);
        return;
    }
    if (check_startup) {
        const char *name = "checkRTSEandOTDLicenses";
        const BYTE *stock = (const BYTE *)GetModuleHandleW(NULL);
        const Method *predicate = g_get_method(app_class, SEL(name));
        if (!g_fingerprinted || !stock || !predicate || !predicate->types || strcmp(predicate->types, "c8@0:4") ||
            predicate->imp != stock + 0x1fe78u) {
            write_error_json(out, ctx->id_val, "NATIVE_PARTNER_MODE_UNAVAILABLE", "The original startup entitlement predicate was not verified");
            return;
        }
        /* Dispatch the stock check without exporting its user-defaults inputs. */
        startup_entitled = CHAR0(app, name) != 0;
    }

    /* The original getter borrows the application's NIB outlet.
     * It never creates or starts the partner controller. */
    partner = SEND0(app, "psmController");
    partner_class = g_lookup("OTPSMController");
    has_partner = observe_exact_class(partner, partner_class);
    partner_state = has_partner ? "present" : partner ? "unexpected_class" : "absent";
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, "observed");
    rb_jbuf_key(out, "process_id", 1); rb_jbuf_uint(out, (unsigned)GetCurrentProcessId());
    rb_jbuf_key(out, "licensed", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "psm_mode", 1); rb_jbuf_bool(out, CHAR0(app, "psmMode") != 0);
    rb_jbuf_key(out, "opn_mode", 1); rb_jbuf_bool(out, CHAR0(app, "opnMode") != 0);
    rb_jbuf_key(out, "puls_mode", 1); rb_jbuf_bool(out, CHAR0(app, "isPULSVersion") != 0);
    rb_jbuf_key(out, "server_is_running", 1); rb_jbuf_bool(out, CHAR0(app, "serverIsRunning") != 0);
    rb_jbuf_key(out, "partner_controller_state", 1); rb_jbuf_str(out, partner_state);
    rb_jbuf_key(out, "psm_use_opn", 1);
    if (has_partner) rb_jbuf_bool(out, CHAR0(partner, "psmUseOPN") != 0);
    else rb_jbuf_null(out);
    rb_jbuf_key(out, "psm_use_opn_in_simulation", 1);
    if (has_partner) rb_jbuf_bool(out, CHAR0(partner, "psmUseOPNInSimulation") != 0);
    else rb_jbuf_null(out);
    rb_jbuf_key(out, "puls_use_puls", 1);
    if (has_partner) rb_jbuf_bool(out, CHAR0(partner, "pulsUsePuls") != 0);
    else rb_jbuf_null(out);
    rb_jbuf_key(out, "peer_status", 1); rb_jbuf_str(out, "not_observed");
    if (check_startup) {
        rb_jbuf_key(out, "rtse_otd_startup_entitled", 1); rb_jbuf_bool(out, startup_entitled);
    }
    end_ok_json(out);
}
