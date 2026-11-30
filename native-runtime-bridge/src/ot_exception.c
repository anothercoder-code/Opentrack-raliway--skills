#include "ot_exception.h"
#include <windows.h>
#include <stddef.h>
#include <string.h>

/* Classic OpenStep x86 Windows exception handler layout verified in nextpdo.dll:
 * 00..3f: legacy MSVCRT jmp_buf, 40: previous, 44: code, 48/4c: data1/data2. */
typedef struct {
    unsigned jump[16];
    void *previous;
    unsigned code;
    void *data1;
    void *data2;
} LegacyHandler;

typedef char RbHandlerSizeIs80[(sizeof(LegacyHandler) == 80) ? 1 : -1];
typedef char RbHandlerCodeIs68[(offsetof(LegacyHandler, code) == 68) ? 1 : -1];

typedef void (__cdecl *LegacyHandlerFn)(LegacyHandler *);
typedef int (__cdecl *LegacySetjmpFn)(unsigned *);

static LegacyHandlerFn g_add_handler = NULL;
static LegacyHandlerFn g_remove_handler = NULL;
static LegacySetjmpFn g_legacy_setjmp = NULL;

#ifdef RB_TEST_HARNESS
static RbExceptionMockInvoke g_mock_invoke = NULL;
void rb_exception_set_mock(RbExceptionMockInvoke mock_fn)
{
    g_mock_invoke = mock_fn;
}
#endif

int rb_exception_init(void)
{
    HMODULE runtime;
    HMODULE crt;
    LegacyHandlerFn add_fn;
    LegacyHandlerFn remove_fn;
    LegacySetjmpFn setjmp_fn;

#ifdef RB_TEST_HARNESS
    if (g_mock_invoke) return 1;
#endif
    if (g_add_handler && g_remove_handler && g_legacy_setjmp) return 1;
    runtime = GetModuleHandleW(L"nextpdo.dll");
    crt = GetModuleHandleW(L"msvcrt.dll");
    if (!runtime || !crt) return 0;
    add_fn = (LegacyHandlerFn)GetProcAddress(runtime, "_NXAddHandler");
    remove_fn = (LegacyHandlerFn)GetProcAddress(runtime, "_NXRemoveHandler");
    setjmp_fn = (LegacySetjmpFn)GetProcAddress(crt, "_setjmp");
    if (!add_fn || !remove_fn || !setjmp_fn) return 0;
    g_add_handler = add_fn;
    g_remove_handler = remove_fn;
    g_legacy_setjmp = setjmp_fn;
    return 1;
}

typedef struct {
    LegacyHandler handler;
    volatile int registered;
    RbExceptionAction action;
    void *context;
    RbException *error;
} RbInvocation;

__declspec(noinline) static int invoke_legacy_frame(RbInvocation *call)
{
    g_add_handler(&call->handler);
    call->registered = 1;
    if (!g_legacy_setjmp(call->handler.jump)) {
        call->action(call->context);
        g_remove_handler(&call->handler);
        call->registered = 0;
        return 1;
    }
    call->registered = 0;
    if (call->error) {
        call->error->code = call->handler.code;
        call->error->data1 = call->handler.data1;
        call->error->data2 = call->handler.data2;
        call->error->exception = (call->handler.code == 100000u) ? call->handler.data1 : NULL;
    }
    return 0;
}

int rb_exception_invoke(RbExceptionAction action, void *context, RbException *error)
{
    RbInvocation call;
    int result = -1;

    if (error) memset(error, 0, sizeof(*error));
    if (!action) return -1;
#ifdef RB_TEST_HARNESS
    if (g_mock_invoke) return g_mock_invoke(action, context, error);
#endif
    if (!rb_exception_init()) return -1;
    memset(&call, 0, sizeof(call));
    call.action = action;
    call.context = context;
    call.error = error;
    __try {
        result = invoke_legacy_frame(&call);
    } __finally {
        if (call.registered) {
            g_remove_handler(&call.handler);
            call.registered = 0;
        }
    }
    return result;
}
