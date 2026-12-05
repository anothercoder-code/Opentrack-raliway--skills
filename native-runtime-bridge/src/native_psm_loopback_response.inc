/* One fixed watchdog conversation after normal startup. The bridge owns both
 * endpoints and closes its listener before dispatching the original handler. */
typedef struct {
    int (WSAAPI *startup)(WORD, LPWSADATA);
    int (WSAAPI *cleanup)(void);
    int (WSAAPI *last_error)(void);
    SOCKET (WSAAPI *open_socket)(int, int, int);
    int (WSAAPI *close_socket)(SOCKET);
    int (WSAAPI *socket_option)(SOCKET, int, int, const char *, int);
    int (WSAAPI *socket_control)(SOCKET, long, u_long *);
    int (WSAAPI *bind_socket)(SOCKET, const struct sockaddr *, int);
    int (WSAAPI *listen_socket)(SOCKET, int);
    int (WSAAPI *select_socket)(int, fd_set *, fd_set *, fd_set *, const struct timeval *);
    int (WSAAPI *connect_socket)(SOCKET, const struct sockaddr *, int);
    SOCKET (WSAAPI *accept_socket)(SOCKET, struct sockaddr *, int *);
    int (WSAAPI *local_name)(SOCKET, struct sockaddr *, int *);
    int (WSAAPI *peer_name)(SOCKET, struct sockaddr *, int *);
    int (WSAAPI *send_bytes)(SOCKET, const char *, int, int);
    int (WSAAPI *recv_bytes)(SOCKET, char *, int, int);
    int (WSAAPI *shutdown_socket)(SOCKET, int);
} PsmLoopbackWinsock;

typedef struct {
    Id generator;
    Id socket;
    BYTE *handle_field;
    BYTE *domain_field;
    BYTE *type_field;
    BYTE *init_count_field;
    const Ivar *function_ivar;
    const Ivar *watchdog_ivar;
    Id initial_function;
} PsmLoopbackNativeCall;

static int psm_loopback_consumed;

static int psm_loopback_bind_winsock(PsmLoopbackWinsock *api)
{
    /* WSOCK32's TCP entry points forward to this already loaded provider. */
    HMODULE ws = GetModuleHandleW(L"WS2_32.dll");
    if (!ws) return 0;
#define PSM_WINSOCK(member, name, type) \
    api->member = (type)GetProcAddress(ws, name); if (!api->member) return 0
    PSM_WINSOCK(startup, "WSAStartup", int (WSAAPI *)(WORD, LPWSADATA));
    PSM_WINSOCK(cleanup, "WSACleanup", int (WSAAPI *)(void));
    PSM_WINSOCK(last_error, "WSAGetLastError", int (WSAAPI *)(void));
    PSM_WINSOCK(open_socket, "socket", SOCKET (WSAAPI *)(int, int, int));
    PSM_WINSOCK(close_socket, "closesocket", int (WSAAPI *)(SOCKET));
    PSM_WINSOCK(socket_option, "setsockopt", int (WSAAPI *)(SOCKET, int, int, const char *, int));
    PSM_WINSOCK(socket_control, "ioctlsocket", int (WSAAPI *)(SOCKET, long, u_long *));
    PSM_WINSOCK(bind_socket, "bind", int (WSAAPI *)(SOCKET, const struct sockaddr *, int));
    PSM_WINSOCK(listen_socket, "listen", int (WSAAPI *)(SOCKET, int));
    PSM_WINSOCK(select_socket, "select", int (WSAAPI *)(int, fd_set *, fd_set *, fd_set *, const struct timeval *));
    PSM_WINSOCK(connect_socket, "connect", int (WSAAPI *)(SOCKET, const struct sockaddr *, int));
    PSM_WINSOCK(accept_socket, "accept", SOCKET (WSAAPI *)(SOCKET, struct sockaddr *, int *));
    PSM_WINSOCK(local_name, "getsockname", int (WSAAPI *)(SOCKET, struct sockaddr *, int *));
    PSM_WINSOCK(peer_name, "getpeername", int (WSAAPI *)(SOCKET, struct sockaddr *, int *));
    PSM_WINSOCK(send_bytes, "send", int (WSAAPI *)(SOCKET, const char *, int, int));
    PSM_WINSOCK(recv_bytes, "recv", int (WSAAPI *)(SOCKET, char *, int, int));
    PSM_WINSOCK(shutdown_socket, "shutdown", int (WSAAPI *)(SOCKET, int));
#undef PSM_WINSOCK
    return 1;
}

static unsigned psm_loopback_request(BYTE request[448])
{
    static const char id[] = "cid:id0";
    static const char type[] = "http://schemas.xmlsoap.org/soap/envelope/";
    const char *soap = psm_memory_fixtures[0].request;
    const unsigned id_len = (unsigned)sizeof(id) - 1;
    const unsigned type_len = (unsigned)sizeof(type) - 1;
    const unsigned soap_len = (unsigned)strlen(soap);
    const unsigned type_at = 12u + ((id_len + 3u) & ~3u);
    const unsigned soap_at = type_at + ((type_len + 3u) & ~3u);
    const unsigned body_len = soap_at + ((soap_len + 3u) & ~3u);
    BYTE *record;
    int header_len = _snprintf_s((char *)request, 448, _TRUNCATE,
        "POST / HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/dime\r\nContent-Length: %u\r\n\r\n", body_len);
    if (header_len < 0 || (unsigned)header_len + body_len >= 448u || soap_len > 255u) return 0;
    record = request + header_len;
    memset(record, 0, body_len);
    record[0] = 0x0e; /* DIME version 1, one record, no chunking. */
    record[1] = 0x20; /* Absolute URI media type. */
    record[5] = (BYTE)id_len;
    record[7] = (BYTE)type_len;
    record[11] = (BYTE)soap_len;
    memcpy(record + 12, id, id_len);
    memcpy(record + type_at, type, type_len);
    memcpy(record + soap_at, soap, soap_len);
    return (unsigned)header_len + body_len;
}

static int psm_loopback_endpoint(const PsmLoopbackWinsock *api, SOCKET socket,
                                 int peer, struct sockaddr_in *address)
{
    int size = (int)sizeof(*address);
    int result = peer ? api->peer_name(socket, (struct sockaddr *)address, &size)
                      : api->local_name(socket, (struct sockaddr *)address, &size);
    return result == 0 && size == (int)sizeof(*address) &&
        address->sin_family == AF_INET && address->sin_addr.s_addr == 0x0100007fu && address->sin_port != 0;
}

static int psm_loopback_prepare_stock(PsmLoopbackNativeCall *call)
{
    static const char *const field_names[] = {"xmlImportString", "receivedData", "responseData", "responseDimeData"};
    Class generator_class = g_lookup("OTServerGenerator");
    Class inet_class = g_lookup("MiscINETSocket");
    Class socket_class = g_lookup("MiscSocket");
    Class data_class = g_lookup("NSMutableData");
    const Ivar *handle = g_get_ivar(socket_class, "sock");
    const Ivar *domain = g_get_ivar(socket_class, "domain");
    const Ivar *type = g_get_ivar(socket_class, "type");
    const Ivar *initializations = g_get_ivar(socket_class, "initCount");
    size_t i;
    int initial_count;
    SOCKET initial_handle;

    call->function_ivar = g_get_ivar(generator_class, "psmParameterFunctionName");
    call->watchdog_ivar = g_get_ivar(generator_class, "psmParameterWatchdog");
    if (!handle || !domain || !type || !initializations || !call->function_ivar || !call->watchdog_ivar) return 0;
    call->generator = SEND1(SEND0(generator_class, "alloc"), "initWithDelegate:", NULL);
    call->socket = SEND0(SEND0(inet_class, "alloc"), "init");
    VOID0(call->generator, "autorelease");
    VOID0(call->socket, "autorelease");
    if (!observe_exact_class(call->generator, generator_class) || !observe_exact_class(call->socket, inet_class)) return 0;
    call->handle_field = (BYTE *)call->socket + handle->offset;
    call->domain_field = (BYTE *)call->socket + domain->offset;
    call->type_field = (BYTE *)call->socket + type->offset;
    call->init_count_field = (BYTE *)call->socket + initializations->offset;
    memcpy(&initial_handle, call->handle_field, sizeof(initial_handle));
    memcpy(&initial_count, call->init_count_field, sizeof(initial_count));
    if (initial_handle != INVALID_SOCKET || initial_count != 1) return 0;
    for (i = 0; i < _countof(field_names); i++) {
        const Ivar *ivar = g_get_ivar(generator_class, field_names[i]);
        Class buffer_class = i ? data_class : g_lookup("NSMutableString");
        Id buffer = SEND_UINT(SEND0(buffer_class, "alloc"), "initWithCapacity:", i ? 2048u : 100u);
        if (!ivar || !buffer) return 0;
        VOID0(buffer, "autorelease");
        memcpy((BYTE *)call->generator + ivar->offset, &buffer, sizeof(buffer));
    }
    VOID0(call->generator, "resetPSMParameter");
    memcpy(&call->initial_function, (BYTE *)call->generator + call->function_ivar->offset, sizeof(call->initial_function));
    return 1;
}

static void psm_loopback_stock_call(void *context)
{
    const PsmLoopbackNativeCall *call = (const PsmLoopbackNativeCall *)context;
    VOID1(call->generator, "psmServerRequestFromSocket:", call->socket);
}

static int psm_loopback_stock_allowed(Id app)
{
    return psm_memory_ordinary_session(app) && !CHAR0(app, "psmDebugMode") &&
        !CHAR0(app, "aeplanMode") && INT0(app, "otdSoapCommunicationMode") == 0;
}

static void psm_loopback_write_hex(RbJsonBuf *out, const BYTE *bytes, unsigned length)
{
    static const char digits[] = "0123456789abcdef";
    unsigned i;
    rb_jbuf_char(out, '"');
    for (i = 0; i < length; i++) {
        rb_jbuf_char(out, digits[bytes[i] >> 4]);
        rb_jbuf_char(out, digits[bytes[i] & 15u]);
    }
    rb_jbuf_char(out, '"');
}

static void handle_native_psm_loopback_response(RbExecCtx *ctx, Id app)
{
    WCHAR enabled[2];
    PsmLoopbackWinsock api;
    PsmLoopbackNativeCall stock = {0};
    WSADATA wsa_data;
    SOCKET listener = INVALID_SOCKET, client = INVALID_SOCKET, accepted = INVALID_SOCKET, wrapped;
    const SOCKET detached = INVALID_SOCKET;
    struct sockaddr_in server_bind = {0}, client_bind = {0};
    struct sockaddr_in server_local = {0}, server_peer = {0}, client_local = {0}, client_peer = {0};
    struct timeval connect_wait = {1, 0};
    fd_set readers;
    u_long nonblocking = 1, blocking = 0, queued;
    const int exclusive = 1, stock_stream = 2, domain = AF_INET, borrowed_count = 0;
    const DWORD io_timeout = 1000;
    ULONGLONG queue_deadline;
    BYTE request[448], response[2048];
    unsigned request_len, sent = 0, received = 0;
    int result = 0, invoked, stock_reset, parsed_watchdog = 0, cleanup_ok = 1;
    const char *failure = "Could not establish the fixed PSM loopback connection";
    Id parsed_function;
    char function[64];
    RbJsonBuf *out = &ctx->response;

    if (!g_fingerprinted || !g_policy.ready || !rb_policy_is_valid_nonce_format(g_policy.session_nonce) ||
        g_observe_root[0] || g_expected_defaults_domain[0] || g_otd_loopback_only ||
        GetEnvironmentVariableW(L"OTRB_PSM_LOOPBACK_DIAGNOSTIC", enabled, _countof(enabled)) != 1 ||
        enabled[0] != L'1' || !psm_loopback_stock_allowed(app)) {
        write_error_json(out, ctx->id_val, "NATIVE_PSM_LOOPBACK_UNAVAILABLE",
                         "The fixed TCP diagnostic requires an owned ordinary session in DIME mode without partner services or PSM debug");
        return;
    }
    if (psm_loopback_consumed) {
        write_error_json(out, ctx->id_val, "NATIVE_PSM_LOOPBACK_ALREADY_USED",
                         "The fixed TCP diagnostic may run once per owned process");
        return;
    }
    request_len = psm_loopback_request(request);
    if (!request_len || !psm_loopback_prepare_stock(&stock) || !psm_loopback_bind_winsock(&api)) {
        write_error_json(out, ctx->id_val, "NATIVE_PSM_LOOPBACK_UNAVAILABLE",
                         "The fixed request, original temporary objects or stock Winsock APIs were unavailable");
        return;
    }
    psm_loopback_consumed = 1;
    if (api.startup(MAKEWORD(2, 2), &wsa_data)) {
        write_error_json(out, ctx->id_val, "NATIVE_PSM_LOOPBACK_FAILED", "Could not acquire the Winsock reference");
        return;
    }

    __try {
        server_bind.sin_family = AF_INET;
        server_bind.sin_addr.s_addr = 0x0100007fu;
        client_bind = server_bind;
        listener = api.open_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        client = api.open_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET || client == INVALID_SOCKET ||
            api.socket_option(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusive, sizeof(exclusive)) ||
            api.bind_socket(listener, (const struct sockaddr *)&server_bind, sizeof(server_bind)) ||
            !psm_loopback_endpoint(&api, listener, 0, &server_bind) || api.listen_socket(listener, 1) ||
            api.bind_socket(client, (const struct sockaddr *)&client_bind, sizeof(client_bind)) ||
            api.socket_control(client, (long)FIONBIO, &nonblocking)) __leave;
        result = api.connect_socket(client, (const struct sockaddr *)&server_bind, sizeof(server_bind));
        if (result != 0 && api.last_error() != WSAEWOULDBLOCK) __leave;
        readers.fd_count = 1;
        readers.fd_array[0] = listener;
        if (api.select_socket(0, &readers, NULL, NULL, &connect_wait) != 1) __leave;
        accepted = api.accept_socket(listener, NULL, NULL);
        if (accepted == INVALID_SOCKET ||
            !psm_loopback_endpoint(&api, accepted, 0, &server_local) ||
            !psm_loopback_endpoint(&api, accepted, 1, &server_peer) ||
            !psm_loopback_endpoint(&api, client, 0, &client_local) ||
            !psm_loopback_endpoint(&api, client, 1, &client_peer) ||
            client_peer.sin_port != server_local.sin_port || client_local.sin_port != server_peer.sin_port ||
            server_local.sin_port != server_bind.sin_port || client_local.sin_port == server_local.sin_port ||
            api.close_socket(listener)) __leave;
        listener = INVALID_SOCKET;

        failure = "Could not queue the complete fixed PSM request on the verified connection";
        if (api.socket_control(client, (long)FIONBIO, &blocking) ||
            api.socket_option(client, SOL_SOCKET, SO_SNDTIMEO, (const char *)&io_timeout, sizeof(io_timeout)) ||
            api.socket_option(client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&io_timeout, sizeof(io_timeout)) ||
            api.socket_option(accepted, SOL_SOCKET, SO_SNDTIMEO, (const char *)&io_timeout, sizeof(io_timeout))) __leave;
        while (sent < request_len) {
            result = api.send_bytes(client, (const char *)request + sent, (int)(request_len - sent), 0);
            if (result <= 0) __leave;
            sent += (unsigned)result;
        }
        if (api.shutdown_socket(client, SD_SEND)) __leave;
        queue_deadline = GetTickCount64() + io_timeout;
        for (;;) {
            if (api.socket_control(accepted, (long)FIONREAD, &queued) || queued > request_len) __leave;
            if (queued == request_len) break;
            if (GetTickCount64() >= queue_deadline) __leave;
            Sleep(1);
        }

        failure = "The original PSM socket handler did not complete the fixed request";
        /* Match the accept path's stream layout. initCount=0 turns the first
         * native close into a wrapper reset, without its CRT _close(socket). */
        memcpy(stock.init_count_field, &borrowed_count, sizeof(borrowed_count));
        memcpy(stock.domain_field, &domain, sizeof(domain));
        memcpy(stock.type_field, &stock_stream, sizeof(stock_stream));
        memcpy(stock.handle_field, &accepted, sizeof(accepted));
        invoked = rb_exception_invoke(psm_loopback_stock_call, &stock, NULL);
        memcpy(&wrapped, stock.handle_field, sizeof(wrapped));
        stock_reset = wrapped == INVALID_SOCKET;
        if (invoked != 1 || !stock_reset) __leave;

        failure = "Could not read the bounded original PSM response from the verified connection";
        while (received < (unsigned)sizeof(response)) {
            result = api.recv_bytes(client, (char *)response + received, (int)(sizeof(response) - received), 0);
            if (result <= 0) break;
            received += (unsigned)result;
        }
        if (received == (unsigned)sizeof(response) || result != 0 || received == 0) __leave;
        failure = NULL;
    } __finally {
        memcpy(stock.handle_field, &detached, sizeof(detached));
        if (accepted != INVALID_SOCKET && api.close_socket(accepted)) cleanup_ok = 0;
        if (client != INVALID_SOCKET && api.close_socket(client)) cleanup_ok = 0;
        if (listener != INVALID_SOCKET && api.close_socket(listener)) cleanup_ok = 0;
        if (api.cleanup()) cleanup_ok = 0;
    }

    memcpy(&parsed_function, (BYTE *)stock.generator + stock.function_ivar->offset, sizeof(parsed_function));
    if (parsed_function != stock.initial_function) VOID0(parsed_function, "autorelease");
    memcpy(&parsed_watchdog, (BYTE *)stock.generator + stock.watchdog_ivar->offset, sizeof(parsed_watchdog));
    read_nsstring_utf8(parsed_function, function, sizeof(function));
    if (!cleanup_ok || failure || parsed_watchdog != 41 || strcmp(function, "getLifeRequest") ||
        !psm_loopback_stock_allowed(app)) {
        write_error_json(out, ctx->id_val, "NATIVE_PSM_LOOPBACK_FAILED",
                         !cleanup_ok ? "The bridge could not confirm its Winsock cleanup" :
                         failure ? failure : "The original parser result or partner state did not match the fixed diagnostic");
        return;
    }

    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, "received_stock_response");
    rb_jbuf_key(out, "process_id", 1); rb_jbuf_uint(out, (unsigned)GetCurrentProcessId());
    rb_jbuf_key(out, "client_address", 1); rb_jbuf_str(out, "127.0.0.1");
    rb_jbuf_key(out, "client_port", 1); rb_jbuf_uint(out, _byteswap_ushort(client_local.sin_port));
    rb_jbuf_key(out, "server_address", 1); rb_jbuf_str(out, "127.0.0.1");
    rb_jbuf_key(out, "server_port", 1); rb_jbuf_uint(out, _byteswap_ushort(server_local.sin_port));
    rb_jbuf_key(out, "endpoints_verified", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "listener_closed_before_dispatch", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "stock_handler_returned", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "stock_wrapper_reset", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "sockets_reclaimed", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "server_is_running", 1); rb_jbuf_bool(out, 0);
    rb_jbuf_key(out, "request", 1); rb_jbuf_str(out, function);
    rb_jbuf_key(out, "watchdog", 1); rb_jbuf_uint(out, (unsigned)parsed_watchdog);
    rb_jbuf_key(out, "request_length", 1); rb_jbuf_uint(out, request_len);
    rb_jbuf_key(out, "response_length", 1); rb_jbuf_uint(out, received);
    rb_jbuf_key(out, "request_hex", 1); psm_loopback_write_hex(out, request, request_len);
    rb_jbuf_key(out, "response_hex", 1); psm_loopback_write_hex(out, response, received);
    end_ok_json(out);
}
