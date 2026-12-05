/* The stock HTTP server parses SOAP and builds the response before framing,
 * sending or dispatching it. Use only its in-memory stages on private objects. */
#define PSM_MEMORY_SOAP_HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\"?>" \
    "<SOAP-ENV:Envelope xmlns:SOAP-ENV=\"http://schemas.xmlsoap.org/soap/envelope/\">" \
    "<SOAP-ENV:Header/><SOAP-ENV:Body>"
#define PSM_MEMORY_SOAP_TAIL "</SOAP-ENV:Body></SOAP-ENV:Envelope>"
#define PSM_MEMORY_LIFE(value) PSM_MEMORY_SOAP_HEAD \
    "<getLifeRequest><Watchdog value=\"" value "\"/></getLifeRequest>" PSM_MEMORY_SOAP_TAIL

typedef struct {
    const char *function;
    const char *request;
    int watchdog;
} PsmMemoryFixture;

static const PsmMemoryFixture psm_memory_fixtures[] = {
    {"getLifeRequest", PSM_MEMORY_LIFE("41"), 41},
    {"getLifeRequest", PSM_MEMORY_LIFE("137"), 137},
    {"getOpenTrackVersionRequest",
     PSM_MEMORY_SOAP_HEAD "<getOpenTrackVersionRequest/>" PSM_MEMORY_SOAP_TAIL, 0},
};

#undef PSM_MEMORY_LIFE
#undef PSM_MEMORY_SOAP_TAIL
#undef PSM_MEMORY_SOAP_HEAD

static int psm_memory_ordinary_session(Id app)
{
    Id partner = SEND0(app, "psmController");
    return observe_exact_class(partner, g_lookup("OTPSMController")) &&
        !CHAR0(app, "psmMode") && !CHAR0(app, "opnMode") &&
        !CHAR0(app, "isPULSVersion") && !CHAR0(app, "isOTDVersion") &&
        !CHAR0(app, "isRTSEVersion") && !CHAR0(app, "serverIsRunning") &&
        !CHAR0(partner, "psmUseOPN") && !CHAR0(partner, "pulsUsePuls");
}

static int psm_memory_render(const PsmMemoryFixture *fixture, char output[1024])
{
    Class generator_class = g_lookup("OTServerGenerator");
    Class parser_class = g_lookup("OTXmlParser");
    const Ivar *buffer_ivar = g_get_ivar(generator_class, "xmlImportString");
    const Ivar *function_ivar = g_get_ivar(generator_class, "psmParameterFunctionName");
    const Ivar *watchdog_ivar = g_get_ivar(generator_class, "psmParameterWatchdog");
    Id data, generator, parser, buffer, initial_function, parsed_function;
    int parsed_watchdog;
    char function[64];

    if (!buffer_ivar || !function_ivar || !watchdog_ivar) return 0;
    data = ((Id (__cdecl *)(Id, Sel, const void *, unsigned))g_objc_send)(
        g_lookup("NSData"), SEL("dataWithBytes:length:"), fixture->request, (unsigned)strlen(fixture->request));
    if (!data) return 0;
    generator = SEND1(SEND0(generator_class, "alloc"), "initWithDelegate:", NULL);
    parser = SEND1(SEND0(parser_class, "alloc"), "initWithData:", data);
    buffer = SEND_UINT(SEND0(g_lookup("NSMutableString"), "alloc"), "initWithCapacity:", 100u);
    VOID0(generator, "autorelease");
    VOID0(parser, "autorelease");
    VOID0(buffer, "autorelease");
    if (!observe_exact_class(generator, generator_class) || !observe_exact_class(parser, parser_class) || !buffer) return 0;
    memcpy((BYTE *)generator + buffer_ivar->offset, &buffer, sizeof(buffer));
    VOID0(generator, "resetPSMParameter");
    memcpy(&initial_function, (BYTE *)generator + function_ivar->offset, sizeof(initial_function));
    VOID_CHAR(parser, "setStandalone:", 1);
    VOID_CHAR(parser, "setDebug:", 0);
    VOID1(parser, "setImportController:", generator);
    VOID0(parser, "parseXML");
    VOID1(parser, "setImportController:", NULL);

    memcpy(&parsed_function, (BYTE *)generator + function_ivar->offset, sizeof(parsed_function));
    memcpy(&parsed_watchdog, (BYTE *)generator + watchdog_ivar->offset, sizeof(parsed_watchdog));
    if (parsed_function != initial_function) VOID0(parsed_function, "autorelease");
    read_nsstring_utf8(parsed_function, function, sizeof(function));
    if (strcmp(function, fixture->function) || parsed_watchdog != fixture->watchdog) return 0;
    read_nsstring_utf8(SEND0(generator, "analyzeFunctionAndCreateResponseString"), output, 1024);
    return output[0] != '\0';
}

static void handle_native_psm_memory_response(RbExecCtx *ctx, Id app)
{
    WCHAR enabled[2];
    char responses[_countof(psm_memory_fixtures)][1024];
    size_t i;
    RbJsonBuf *out = &ctx->response;

    if (!g_fingerprinted || !g_policy.ready || !rb_policy_is_valid_nonce_format(g_policy.session_nonce) ||
        g_observe_root[0] || g_expected_defaults_domain[0] || g_otd_loopback_only ||
        GetEnvironmentVariableW(L"OTRB_PSM_MEMORY_DIAGNOSTIC", enabled, _countof(enabled)) != 1 ||
        enabled[0] != L'1' || !psm_memory_ordinary_session(app)) {
        write_error_json(out, ctx->id_val, "NATIVE_PSM_MEMORY_UNAVAILABLE",
                         "The fixed memory diagnostic requires an owned ordinary session with all partner modes disabled");
        return;
    }

    for (i = 0; i < _countof(psm_memory_fixtures); i++) {
        if (!psm_memory_render(&psm_memory_fixtures[i], responses[i])) {
            write_error_json(out, ctx->id_val, "NATIVE_PSM_MEMORY_MISMATCH",
                             "The original parser or response builder did not accept a fixed fixture");
            return;
        }
    }
    if (!psm_memory_ordinary_session(app)) {
        write_error_json(out, ctx->id_val, "NATIVE_PSM_MEMORY_UNAVAILABLE",
                         "Original partner state changed while rendering the fixed responses");
        return;
    }

    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, "rendered_in_memory");
    rb_jbuf_key(out, "process_id", 1); rb_jbuf_uint(out, (unsigned)GetCurrentProcessId());
    rb_jbuf_key(out, "responses", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < _countof(psm_memory_fixtures); i++) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "request", 0); rb_jbuf_str(out, psm_memory_fixtures[i].function);
        rb_jbuf_key(out, "watchdog", 1);
        if (psm_memory_fixtures[i].watchdog) rb_jbuf_uint(out, (unsigned)psm_memory_fixtures[i].watchdog);
        else rb_jbuf_null(out);
        rb_jbuf_key(out, "soap_response", 1); rb_jbuf_str(out, responses[i]);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}
